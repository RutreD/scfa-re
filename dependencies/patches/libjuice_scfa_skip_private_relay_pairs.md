# libjuice patch: no relay pairs from a public relay to a private address

Baseline: the release archive of libjuice with `libjuice_scfa_turn_release.patch` and `libjuice_scfa_consent_requests.patch` applied. `cmake/ScfaDependencies.cmake` applies the three at configure time, in that order.

## Patch scope

| File | Change | Load-bearing? |
|---|---|---|
| `src/addr.c`, `src/addr.h` | `addr_is_private`: the ranges a relay on the internet can't reach: unspecified, loopback, link-local, RFC 1918 (10/8, 172.16/12, 192.168/16), shared address space (100.64/10, RFC 6598), 0/8, 192.0.0/24, benchmarking (198.18/15), multicast and reserved (224/4, 240/4), unique local (fc00::/7), site-local (fec0::/10), IPv6 multicast (ff00::/8), and the IPv4-mapped forms. The documentation ranges count as public: tests use them for public addresses. `addr_relay_can_reach(relayed, remote)`: same family, and not a public relayed address with a private remote one | **Yes** |
| `src/agent.c` | `agent_add_local_relayed_candidate` and `agent_add_candidate_pairs_for_remote` pair a relayed local candidate with a remote one only when `addr_relay_can_reach` allows it, where they compared the families alone | **Yes** |

Pairs without a relayed local candidate (host and server-reflexive, which libjuice sends from its own socket) are untouched, so two players on one LAN still connect directly.

## Why

libjuice pairs every local relayed candidate with every remote candidate of the same family, the peer's LAN host candidates included. For such a pair it sends a TURN CreatePermission and then data (Send indications) toward the peer's private address through the relay. A TURN server on the internet can't deliver that, and coturn on a host with no route to the address fails the send with ENETUNREACH and deletes the client's whole allocation. Every later request on it gets 438 or 400, and the link can't connect through TURN at all, though both players have a working relay.

Reported by FAForever/juice-ice-adapter (an adapter on the same libjuice), `tests/e2e/LIBJUICE_TURN_REPORT.md`: coturn's log shows `udp send: Network is unreachable` and the allocation closed; with the same filter, the Java ice-adapter's NAT traversal and TURN integration suites passed 21 of 21, from 13 of 21. Their patch is the same rule; this one keeps it in one function the engine's tests can call.

Reproduced in the engine's network lab (`tools/netcompare/lab.py`: coturn 4.5.2 on 198.51.100.2 with no route to the players' LANs, two players behind symmetric NAT, a 90 s lockstep game, coturn run with `-v` for its session log). With libjuice on the first two patches, each player sent a CreatePermission toward the other's LAN address; one second in, coturn logged `udp send: Network is unreachable` and closed both players' sessions (`closed (2nd stage) ... reason: general`), libjuice's later TURN requests got stale-nonce answers (438), and both links connected only on their second ICE attempt, 21 s later. With this patch: no permission toward a LAN address, nothing unreachable, no session closed, both links connected on the first attempt within a second; both games then ran through the relay to the end.

Not checked against FAF's own TURN servers, whose routing and configuration decide whether such a send fails the same way there. On any relay on the internet such a pair can't carry anything, so dropping it costs no connection.

A relay on a private address (a TURN server on the LAN, or on loopback as in tests) still pairs with every remote candidate.

## Tests

`tests/netlink/RelayPairingTests.cpp` (in `scfa_netlink_tests`, which the "Network links" workflow builds and runs on Windows x64; no workflow builds it for x86 or Linux) checks `addr_is_private` at both edges of each range and `addr_relay_can_reach` for public and private relays, both families, and IPv4-mapped addresses. Through `tests/netlink/RelayPairingProbe.c` it also runs libjuice's own pairing on an agent that never gathers: one relayed candidate, added before and after a remote description with a LAN host, a loopback host and a public server-reflexive candidate. A public relay pairs with the server-reflexive candidate alone; a relay on loopback pairs with all three. A peer-reflexive address that arrives with a check from the peer (libjuice's third way to a new remote candidate) goes through the same rule.

## Upstream

libjuice 1.7.7 pairs relayed candidates by family alone. Not reported upstream yet.
