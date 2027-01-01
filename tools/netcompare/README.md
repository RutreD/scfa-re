# netcompare: the server and lockstep in the same lab

The tools behind [docs/measurements/NETWORK_COMPARISON.md](../../docs/measurements/NETWORK_COMPARISON.md): one game played as a dedicated-server game and as a lockstep game over the native links, on the same simulated networks, with the same orders, measured the same way.

| File | What it does |
|---|---|
| `lab.py` | Builds the networks in Linux network namespaces, runs one design, collects the logs into a run folder. Runs as root in a container started with `--privileged`. |
| `profiles.py` | The layouts (how far each place is from the internet's core), the conditions of a home connection and the timed events. |
| `matches.py` | Writes the match files: Seton's Clutch with 2, 4 or 8 measured players, AIs in the other spots. |
| `schedule.py` | Writes a player's order schedule from the per-player figures of 270 FAF games. |
| `report.py` | One `summary.json` per run folder, with the same figures for both designs, and a Markdown table of them. |
| `charts.py` | The SVG charts of the comparison from summarized run folders. |
| `adapter_client.py` | The adapter designs: the FAF client's part for one player, over FAF's ICE adapter's JSON-RPC port, and the FAF server's part (passing ICE candidates between adapters) through the signal folder. |
| `sniff.py` | With `lab.py --sniff`: every UDP datagram on one interface (the server's, player 1's), with kernel timestamps and the game channel's sequence number. |
| `Dockerfile` | The lab's image: the Linux build image plus iproute2, iptables, conntrack, coturn, iperf3, and for the adapter designs the Java of the row `IMAGE netlab-java`, its JavaFX and ping. |

## The network

```
player i:  nc-p<i> --LAN-- nc-r<i> (simulated home router: NAT, firewall) --home connection-- \
           nc-d<i> (another device on the same line) ---/                                       nc-core (the internet)
server:    nc-srv  --------------------------- data-centre link ------------------------------ /
STUN/TURN: nc-turn --------------------------------------------------------------------------- /
```

A condition (`profiles.py`) is set on the home connection, both ways (netem for delay, jitter and loss, tbf for a bandwidth and the router's buffer, fq_codel for a router that shares its queue fairly). A line with fq_codel gets one more namespace, `nc-m<i>`, a bridge standing for the modem: the router shapes its own line (tbf with fq_codel) and the line's delay, jitter and loss sit in the modem, because on Linux 6.1 fq_codel below netem stops the line once fq_codel drops a datagram (netem's backlog count wraps below zero). The server's link has only the layout's delay. Addresses are documentation addresses (198.51.100.0/24) standing in for public ones.

## The designs

- `server`: `server --match <file>` in `nc-srv`, and one `scfa_server_probe --orders <schedule>` per measured player in its own home.
- `lockstep`: one `headless --live-match <file> --live-uid <id> --pace 100` per measured player. It builds the launch from the match file as every player of a lobby does, links every other player over the native links (libjuice ICE through the home routers, with STUN and TURN), and plays from beat 1 at the game's own pace. The links carry the game channel, as native mode does by default.
- `lockstep-shipped`: the same links carrying the shipped transport with the shipped send values (`net_GameChannel=0`, `net_NativeNetRedundancy=0`, `net_FlushBeats=0`, `net_FastRetransmit=0`, `net_MaxSendRate=2048`, `net_MaxBacklog=2048`, `net_DuplicateGapMs=0`): what FAF's Java ICE adapter carries today, as it forwards the game's datagrams unchanged.
- `adapter-shipped`: FAF's own Java ICE adapter (`--adapter-jar`, the released jar, unchanged) in every player's home, started as the FAF client starts it, and `headless --live-match <file> --live-gpgnet 127.0.0.1:7237` behind it with the shipped send values. The game speaks GPGNet to its adapter as the shipped game does (GameState Idle, the adapter's CreateLobby names the game port, GameState Lobby, then HostGame, JoinGame and ConnectToPeer give each peer's local address on the adapter) and sends its datagrams as plain UDP to the adapter, which carries them over its own ICE links (ice4j, STUN and TURN on the lab's coturn). `adapter_client.py` plays the FAF client's part for each player (setLobbyInitMode, setIceServers, hostGame, joinGame, connectToPeer) and the FAF server's (the adapters' onIceMsg passed on as iceMsg); the game starts once its adapter reports every peer connected, as a lobby waits for every peer.
- `adapter`: the same with our engine's default send values. The game channel and the native links' redundancy need our native links, so behind the Java adapter they stay off whatever the settings say; what differs from `adapter-shipped` is the shipped transport's send values (`net_FlushBeats`, `net_FastRetransmit`, `net_MaxSendRate`, `net_MaxBacklog`).

## Building and running

```bash
# Linux build with the live lockstep player (headless links src/netlink only with this switch).
# By hand: no command builds these programs without the game.
cmake --preset linux-clang-x64-release -DSCFA_HEADLESS_LIVE=ON
cmake --build --preset linux-clang-x64-release --target server headless scfa_server_probe
docker build -t scfa-netlab:22.04 tools/netcompare          # FROM scfa-linux:22.04 (tools/linux/Dockerfile)
python3 tools/netcompare/matches.py runs                    # runs/match-2p.lua, match-4p.lua, match-8p.lua

# One run: the 4v4, both designs' third, round trip 100 ms with jitter on every home connection.
docker run --rm --privileged --cpuset-cpus 8-19 -v "$PWD:/w" -w /w scfa-netlab:22.04 \
  python3 tools/netcompare/lab.py --design lockstep --match runs/match-4p.lua --seconds 600 \
    --layout equal25 --profile jitter --scope all \
    --bin build/linux-clang-x64-release --data <FAF game data> --out runs/A-r100-ls --cpus 8-19

python3 tools/netcompare/report.py summarize runs/*/
python3 tools/netcompare/report.py table runs/A-*/
python3 tools/netcompare/charts.py runs docs/images/net-comparison
```

`--data` is a folder with FAF's game data and `faf/bin/init_replay.lua`, as headless and the server take it. The adapter designs need `--adapter-jar <faf-ice-adapter-*.jar>` (3.3.x needs Java 25 and JavaFX on its class path, both in the image) and the image built from this folder's Dockerfile; `--relay` gives the adapters `--force-relay`. `--juice-log info` (or `debug`) writes libjuice's own log into each lockstep player's output (`SCFA_JUICE_LOG`), to see why ICE gave up on a link. Each process is pinned to its own CPUs inside `--cpus`; a lockstep player gets two, the server two, a test player one.

## Players who don't simulate

A lockstep run can have players whose game doesn't simulate (issue #719). Add a `MatchCarried` table to the match file, each such player's `OwnerID` with the `OwnerID` of the simulating player that carries it:

```lua
MatchCarried = { [1003] = 1001, [1004] = 1002 }
```

Without `--live-host-listen` no process plays a carried player. Start one `headless --live-match` per simulating player; it gives the orders of the players it carries from `--live-carried-orders <schedule>`, in its own lockstep stream under each carried player's army. Two more switches test a simulating player that leaves: `--live-quit-beat <n>` ends that process at once at a beat, as a crash does, and `--live-eject-seconds <s>` makes the others eject a player whose link has been down that long or who has held the game up that long, as a player's vote does in the game. The first simulating player still in the game then gives the orders of the players the one that left was carrying. `--live-carried-leave <uid> <beat>`, given to the player that carries `uid`, makes that carried player leave the game at a beat: its army is reported as abandoned and nobody can give its orders afterwards. Each player's last lines say how many orders it gave for each carried player and how far that player's units moved meanwhile.

With `--live-host-listen <ip:port>` a simulating player serves the carried players there as a game server serves its players (issue #720): each carried player is a `scfa_server_probe --server <that address> --uid <its OwnerID> --token <its MatchTokens entry>`, which gets its army's view and sends its orders, and the simulating player puts those orders into its own lockstep stream under the carried player's army. Every simulating player started this way serves every carried player that connects to it, whichever host the match names, so a carried player whose host stops answering can go on with another: `scfa_server_probe --fallback-server <ip:port> [--fallback-after <s>]` moves to that address when its host has been silent that long (3 s by default), and gets a whole view there.

`carried.sh <run folder> <p2pfast|p2p|carried> [stop beat]` plays one eight-player game of the comparison in [docs/measurements/CARRIED_PLAYERS_MEASUREMENTS.md](../../docs/measurements/CARRIED_PLAYERS_MEASUREMENTS.md) (issue #724): plain lockstep, lockstep with one slow PC (`--live-beat-work-ms`), or that PC carried; `carried_report.py <run folder>` prints its table.

## What each run folder holds

| File | Written by | What |
|---|---|---|
| `run.json` | lab | every setting of the run, the exit codes |
| `orders-<uid>.txt` | lab (`schedule.py`) | the player's schedule; both designs get the same file for the same seed |
| `order-<uid>.csv` | both designs | per order: when it was given, the beat on screen then, the beat it ran in, when it was shown |
| `beat-<uid>.csv` | both designs | per beat: when it was shown (server: when its view arrived, when the link had it whole, when the client's display model showed it, and the server's clock in its frame) |
| `sniff-srv.csv`, `sniff-p1.csv` | server design, `--sniff` | every UDP datagram at the server and at player 1: time, direction, the other end, size, sequence number |
| `link-<uid>.csv` | lockstep, adapter | each native link's state, path, RTT and counts, and the player's bytes sent, every second; behind the adapter the game's own round trip per peer and the game datagrams it has sent to the adapter |
| `probe-<uid>.out`, `server.out` | server design | the test players' rate lines (bytes, RTT, loss) and the server's own log |
| `player-<uid>.out` | lockstep, adapter | how each link came up, the beats played, desync reports; behind the adapter also the GPGNet exchange and the game datagrams sent to the adapter |
| `adapter-<uid>.out`, `adapter-<uid>/` | adapter | the adapter's own log (its stdout, and the file it writes under `LOG_DIR`) |
| `client-<uid>.out`, `adapter-status-<uid>.jsonl` | adapter | the client part's log (RPC calls, notifications, when every link was up) and the adapter's status every 5 s (selected candidates per peer) |
| `adapter-net-<i>-mid.txt`, `-end.txt` | adapter | in player `i`'s home after 60 s of play and at the end: `ss -uanp` (who holds which UDP socket), the namespace's counters (game to adapter on loopback, the adapter's ICE ports to the internet, the game port to the internet, which stays 0) and the router's UDP mappings |
| `summary.json` | `report.py` | the figures |
