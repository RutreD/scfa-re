#!/bin/bash
# run.sh <folder with scfa_meeting_test, services and control-service> [case...]: a game hosted "On my PC" and a player
# joining it, each behind a simulated router (issue #802), with the real control service between them. Every case has
# network namespaces of its own, so all run at once; about 40 s. Prints one line per case, "MEETING PASS" or
# "MEETING FAIL" last. Needs root in a container of its own (NET_ADMIN and SYS_ADMIN), iproute2 and iptables.
# docs/servers/CLIENT_SERVER.md "Meeting through two routers" explains the cases.
set -u
BIN=$(cd "$1" && pwd) || exit 2
shift
OUT=$(mktemp -d)
STUN4=192.0.2.2:3478,192.0.2.3:3478

# name | host's network | joiner's network | meeting | expected
#   open     the PC has the outside address itself      forward  the router forwards port 27300 to the PC
#   cone     one outside address for every destination  keeps    the same, and it keeps the PC's port number
#   random   another outside port for each destination  carrier  a home router and the provider's behind it
#   same     behind the host's own router               ...6     with an IPv6 address too, let in only for answers
CASES=(
  "forwarded      forward   cone      1 listed"
  "no-meeting     cone      cone      0 UNREACHED"
  "two-routers    cone      cone      1 met"
  "same-port      keeps     cone      1 listed"
  "carrier        carrier   cone      1 met"
  "both-carrier   carrier   carrier   1 met"
  "host-random    random    open      1 met"
  "joiner-random  cone      random    1 UNREACHED"
  "both-random    random    random    1 UNREACHED"
  "same-router    cone      same      1 met"
  "ipv6           carrier6  random6   1 met"
)

in_ns() { ip netns exec "$@"; }

# A container's /proc/sys is read-only; a fresh one, seen by this command alone, sets the namespace's own values.
forwards() {
  # shellcheck disable=SC2016 # for the inner shell
  in_ns "$1" sh -c 'mount -t proc proc /proc && echo 1 > /proc/sys/net/ipv4/ip_forward &&
    { [ ! -e /proc/sys/net/ipv6 ] || echo 1 > /proc/sys/net/ipv6/conf/all/forwarding; }'
}

# link <ns a> <if a> <address a> <ns b> <if b> <address b>
link() {
  ip link add name "$2" netns "$1" type veth peer name "$5" netns "$4"
  in_ns "$1" ip addr add "$3" dev "$2"
  in_ns "$1" ip link set dev "$2" up
  in_ns "$4" ip addr add "$6" dev "$5"
  in_ns "$4" ip link set dev "$5" up
}

# router <ns> <outside if> <1: port 27300 is another one outside> [masquerade option]: lets datagrams in only as answers, as home routers do.
router() {
  local ns=$1 out=$2 moved=$3; shift 3
  forwards "$ns"
  # The port the outside sees the game's server at.
  [ "$moved" == 1 ] &&
    in_ns "$ns" iptables -t nat -A POSTROUTING -o "$out" -p udp --sport 27300 -j MASQUERADE --to-ports 41000
  in_ns "$ns" iptables -t nat -A POSTROUTING -o "$out" -j MASQUERADE "$@"
  local chain
  for chain in INPUT FORWARD; do
    in_ns "$ns" iptables -A "$chain" -i "$out" -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT
    in_ns "$ns" iptables -A "$chain" -i "$out" -m conntrack --ctstate DNAT -j ACCEPT
    in_ns "$ns" iptables -A "$chain" -i "$out" -j DROP
  done
}

# side <case> <h|j> <kind> <outside network a.b.c> <inside network a.b.c> <IPv6 id>: one player's PC and router(s).
side() {
  local c=$1 s=$2 kind=$3 wide=$4 lan=$5 id=$6
  local pc=$c-$s net=$c-net gate=$c-$s-r
  local isp=100.64.0 # the provider's own network, behind its shared address
  ip netns add "$pc"
  in_ns "$pc" ip link set dev lo up
  if [ "$kind" == open ]; then
    link "$net" "$s" "$wide.1/24" "$pc" eth "$wide.10/24"
    in_ns "$pc" ip route add default via "$wide.1"
    return
  fi
  ip netns add "$gate"
  link "$gate" in "$lan.1/24" "$pc" eth "$lan.10/24"
  in_ns "$pc" ip route add default via "$lan.1"
  case $kind in
    carrier*)
      ip netns add "$gate-isp"
      link "$net" "$s" "$wide.1/24" "$gate-isp" out "$wide.10/24"
      in_ns "$gate-isp" ip route add default via "$wide.1"
      link "$gate-isp" in "$isp.1/24" "$gate" out "$isp.10/24"
      in_ns "$gate" ip route add default via "$isp.1"
      router "$gate-isp" out 1
      router "$gate" out 0
      ;;
    *)
      link "$net" "$s" "$wide.1/24" "$gate" out "$wide.10/24"
      in_ns "$gate" ip route add default via "$wide.1"
      case $kind in
        random*) router "$gate" out 0 --random-fully ;;
        cone) router "$gate" out 1 ;;
        *) router "$gate" out 0 ;;
      esac
      ;;
  esac
  if [ "$kind" == forward ]; then
    in_ns "$gate" iptables -t nat -A PREROUTING -i out -p udp --dport 27300 -j DNAT --to-destination "$lan.10"
  fi
  if [[ $kind == *6 ]]; then
    # An IPv6 address of its own for the PC, behind a router that lets in answers only.
    ip link add name "$s-six" netns "$net" type veth peer name six netns "$gate"
    in_ns "$net" ip addr add "2001:db8:$id::1/64" dev "$s-six" nodad
    in_ns "$net" ip link set dev "$s-six" up
    in_ns "$gate" ip addr add "2001:db8:$id::2/64" dev six nodad
    in_ns "$gate" ip link set dev six up
    in_ns "$gate" ip addr add "2001:db8:$id:1::1/64" dev in nodad
    in_ns "$pc" ip addr add "2001:db8:$id:1::10/64" dev eth nodad
    in_ns "$pc" ip -6 route add default via "2001:db8:$id:1::1"
    in_ns "$gate" ip -6 route add default via "2001:db8:$id::1"
    in_ns "$net" ip -6 route add "2001:db8:$id:1::/64" via "2001:db8:$id::2"
    in_ns "$gate" ip6tables -A FORWARD -i six -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT
    in_ns "$gate" ip6tables -A FORWARD -i six -j DROP
  fi
}

run_case() {
  local home=192.168.1 # the host's own network
  local c=$1 host=$2 joiner=$3 meeting=$4 expected=$5
  local dir=$OUT/$c stun=$STUN4 at=$1-j
  mkdir -p "$dir/hosted"
  ip netns add "$c-net"
  ip netns add "$c-svc"
  forwards "$c-net"
  in_ns "$c-svc" ip link set dev lo up
  link "$c-net" svc 192.0.2.1/24 "$c-svc" eth 192.0.2.2/24
  in_ns "$c-svc" ip addr add 192.0.2.3/24 dev eth
  in_ns "$c-svc" ip route add default via 192.0.2.1
  local addresses="192.0.2.2:3478 192.0.2.3:3478"
  if [[ $host == *6 ]]; then
    in_ns "$c-net" ip addr add 2001:db8:f::1/64 dev svc nodad
    in_ns "$c-svc" ip addr add 2001:db8:f::2/64 dev eth nodad
    in_ns "$c-svc" ip -6 route add default via 2001:db8:f::1
    addresses="$addresses [2001:db8:f::2]:3478"
    stun="$stun,[2001:db8:f::2]:3478"
  fi
  side "$c" h "$host" 198.51.100 "$home" a
  if [ "$joiner" == same ]; then
    # Another PC behind the host's own router, which sends nothing back in that came from inside.
    ip netns add "$c-j"
    in_ns "$c-j" ip link set dev lo up
    in_ns "$c-h-r" ip link add name lan type bridge
    in_ns "$c-h-r" ip addr del "$home.1/24" dev in
    in_ns "$c-h-r" ip link set dev in master lan
    in_ns "$c-h-r" ip addr add "$home.1/24" dev lan
    in_ns "$c-h-r" ip link set dev lan up
    ip link add name in2 netns "$c-h-r" type veth peer name eth netns "$c-j"
    in_ns "$c-h-r" ip link set dev in2 master lan
    in_ns "$c-h-r" ip link set dev in2 up
    in_ns "$c-j" ip addr add "$home.11/24" dev eth
    in_ns "$c-j" ip link set dev eth up
    in_ns "$c-j" ip route add default via "$home.1"
  else
    side "$c" j "$joiner" 203.0.113 192.168.2 b
  fi
  local started=()
  # shellcheck disable=SC2086 # several addresses
  ip netns exec "$c-svc" "$BIN/services" "$dir" 192.0.2.2 $addresses > "$dir/services.log" 2>&1 &
  started+=($!)
  local tries=0
  until [ -s "$dir/control.yaml" ] || ((++tries > 50)); do sleep 0.1; done
  sleep 0.3
  ip netns exec "$c-svc" "$BIN/control-service" --config "$dir/control.yaml" > "$dir/control.log" 2>&1 &
  started+=($!)
  sleep 1
  ip netns exec "$c-h" "$BIN/scfa_meeting_test" host http://192.0.2.2:27190 "$dir/Ann.token" "$BIN/scfa_meeting_test" \
    "$dir/hosted" "$stun" "$meeting" > "$dir/host.log" 2>&1 &
  started+=($!)
  # The host lists its game once it has asked the STUN servers and waited for no router's answer.
  tries=0
  until grep -q "listed at" "$dir/host.log" || ((++tries > 150)); do sleep 0.1; done
  local said
  in_ns "$at" timeout 40 "$BIN/scfa_meeting_test" join http://192.0.2.2:27190 "$dir/Bo.token" "$stun" "$meeting" 15 \
    > "$dir/join.log" 2>&1
  said=$(tail -1 "$dir/join.log")
  local word=${said#CONNECTED }
  word=${word%% *}
  if [ "$word" == "$expected" ]; then
    printf 'ok    %-14s %s\n' "$c" "$said"
  else
    printf 'FAIL  %-14s %s (expected %s)\n' "$c" "$said" "$expected"
    tail -12 "$dir/host.log" > "$dir/host.end"
    sed 's/^/        host: /' "$dir/host.end"
    tail -4 "$dir/control.log" > "$dir/control.end"
    sed 's/^/        control: /' "$dir/control.end"
  fi > "$dir/result"
  kill "${started[@]}" 2> /dev/null
}

names=("$@")
wanted() {
  [ ${#names[@]} == 0 ] && return 0
  local n
  for n in "${names[@]}"; do [ "$n" == "$1" ] && return 0; done
  return 1
}
pids=()
for line in "${CASES[@]}"; do
  read -r c host joiner meeting expected <<< "$line"
  wanted "$c" || continue
  run_case "$c" "$host" "$joiner" "$meeting" "$expected" &
  pids+=($!)
done
[ ${#pids[@]} -gt 0 ] || {
  echo "no such case"
  echo "MEETING FAIL"; exit 2
}
wait "${pids[@]}"
cat "$OUT"/*/result > "$OUT/results"
cat "$OUT/results"
good=$(grep -c '^ok ' "$OUT/results")
if [ "$good" == ${#pids[@]} ]; then
  echo "MEETING PASS"
else
  echo "MEETING FAIL"
  exit 1
fi
