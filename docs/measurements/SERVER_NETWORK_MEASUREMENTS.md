# Client-server: network measurements

The server design on its own, measured on 2026-11-15 on master (`9a1ccbc43`): one real internet path and simulated links, no native ICE games. Client-server against native ICE, both played in the same games on the same simulated networks and measured the same way, is [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) (2026-12-06), which replaces the native ICE figures this document used to quote. The test player changes these runs needed are in `ae8637b10`, `8a2b8bb73` and `9a1ccbc43`, and the replay seat mode's compression fix in `5b039f406`. The commands to repeat every run are at the end.

The document has five parts, and they must not be mixed up:

- **Part 1, real games over the real internet.** Nothing is simulated: the server ran on a rented server in a data centre, the players connected over a home internet connection, and every delay, jitter and loss figure is what that path did.
- **Part 2, simulated links.** Server and players on one Linux machine at home, with delay, jitter and loss added on purpose by the test player, to see what worse connections than ours would do.
- **Part 3, the server's side of a link on the bench** (2026-12-07): the server's channel counters (losses counted, resends, timeouts) over 10-minute simulated runs, and what its settings change.
- **Part 4, bandwidth per game size** (2026-12-08): three recorded games, 2, 8 and 16 players, played whole through the server on one Linux machine with no network, measuring what each player and the server send.
- **Part 5, server time per game size** (2026-11-09): recorded games of 2, 4, 8, 12 and 16 players, measuring how long the server works on each beat.

## Summary

**Real games over the internet** (ping 58.7 ms, home connection to a data centre server):

- **Throughput grows with the game.** Per player:
  - a 30-minute 4v4 AI game: 31.5 KB/s mean and 55.5 KB/s in its busiest 10 seconds (9 KB/s in the first five minutes, 42-45 KB/s in the last);
  - a whole recorded 1v1: 28.7 KB/s mean, 113 KB/s in its busiest 10 seconds;
  - a whole recorded 8-player game: 82.6 KB/s mean, 223 KB/s in its busiest 10 seconds (1.8 Mbit/s).

  What a player sends is under 1 KB/s.
- **The server's upload is what scales:** 661 KB/s on average for the 8-player game, 1,560 KB/s (12.5 Mbit/s) in its busiest 10 seconds.
- **Order latency: about RTT + 170 ms.** In the AI game the first view showing an order came after 234 ms (median), 271 ms (90 %) and 345 ms (99 %), over 2,176 orders; the same game with no network gave 165 ms. Native ICE takes about 545 ms ([NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) measures both designs in the same games).
- **Jitter and loss on this path were small.** In the AI game 21 of 339,686 server datagrams never arrived (0.006 %), all in a few short bursts, and none arrived out of order. Views came 47 ms late at the median and 140 ms at the 99th percentile, against 42 and 148 ms for the same game with no network: the internet added about 5 ms at the median. Every view of every run decoded and no player had to rejoin.

**Simulated links** (one machine, delay and loss added by the test player):

- Order latency follows RTT one for one: 158 ms with no delay, 240 ms at RTT 60, 339 ms at 150, 475 ms at 300 (medians). [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) measured native ICE per order in the same lab, game and orders: 543-549 ms at the median at every round trip up to 150 ms, against 166-323 ms for the server, and adds how steady each design stays.
- At 5 % loss each way the median order still showed in 297 ms (270 ms with no loss); the 99th percentile of late views went from 96 to 219 ms. Every view decoded.

**Problems found:** a server listening on all addresses on a machine with two addresses answered from the wrong one and no player could join. The replay test mode sent uncompressed streams (fixed in `5b039f406`). A 2-CPU server can't run a late 8-player game at full speed (61 s behind over 40 minutes). Twice, one player's connection had an RTT of 140-287 ms for three to five minutes while the others on the same connection stayed near 60 ms (cause unknown; a third run had none).

**Bandwidth per game size** (Part 4: whole recorded games through the server, master of 2026-12-07, which plays units' animations on the player's side): per player 17.4 KB/s on average in a 1v1, 79.6 in an 8-player game and 56.0 in a 16-player game. The busiest 10 seconds of any player were 44, 204 and 142 KB/s. A player needs about 0.4 Mbit/s down for a 1v1 and about 1.7 Mbit/s for 8 or 16 players; the server about 0.7 Mbit/s up for a 1v1 and 11-12 Mbit/s for 8 or 16 players. Playing animations on the player's side cut a whole 1v1's bytes by 45 % and the bigger games' by 5-6 %.

**Server time per game size** (Part 5): in the first 10 minutes a beat cost the server 13-16 ms of CPU time with 2 and 4 players, 45 ms with 8, 49 ms with 12 and 65 ms with 16, summed over its threads. Played whole on 4 cores as fast as they would go, an 8-player game took 38 ms of real time per beat on average and a 16-player game 49 ms, of the 100 ms a beat has at normal speed.

**The server's side of a connection** (Part 3: 10-minute runs over simulated connections): the server resends about one packet for each one lost (at 10 % loss it counted 12.2-12.7 % of its packets lost and resent 1.9-2.0 KB a second). When packets are lost several in a row, its wait before resending doubles each time, so the slowest 1 % of its updates arrived 357-411 ms late instead of 154-161 ms at the same loss. Where packets arrive out of order, it first mistakes late packets for lost ones, then learns to wait longer, as its rules intend. A player with a slow upload who sends one large order can stall the server's updates to that player for seconds (problem 6).

## Terms

| Term | Meaning here |
|---|---|
| Beat | One simulation step. Normal speed is 10 beats a second, so a beat is 100 ms. |
| View | What the server sends one player each beat: only what that player's team may see. |
| Test player | `scfa_server_probe`. It joins the server like a game client, decodes every view, checks it against the server's checksums, and can give orders. It draws nothing, so latency figures leave out a real client's frame time and view buffer. |
| RTT | Round-trip time to the server and back. "Ping" is the same measured with ICMP. "Connection RTT" is measured by the game's own connection on its datagrams. |
| Order latency | Per order: how many beats until the server ran it; time until the server's answer arrived; time until the first view showing the order on the unit arrived. |
| Download / upload | Datagram payload per second as the player's connection counted it (without 28 bytes of IP and UDP headers per datagram). "Before compression" is the same views decoded. |
| Views late (jitter) | Each view's arrival time minus its beat's time (beat number × 100 ms), measured against the earliest such offset the player saw. It is how much a client must buffer to show beats evenly. It includes both network jitter and unevenness in the server's own beat timing; the no-network baseline run shows the server's part alone. |
| Download loss | Server datagrams that never arrived: sequence numbers the player's connection skipped and never filled. |
| Upload loss | The share of the player's own datagrams its connection counted lost (orders, acks of views, keepalives). This count keeps a loss even when a late ack later shows the datagram arrived, so it reads high. |

## Setup

| | Real internet runs (Part 1) | Simulated runs (Part 2) |
|---|---|---|
| Server | rented server in a data centre: 2 virtual CPUs, 3 GB, capped at 1.9 CPUs and 2 GB | a Linux machine at home, pinned to 2 CPUs to match |
| Players | test players on the home machine, all behind the one home connection and NAT | test players on the same machine |
| Path | home ISP to the server's data centre: 6 hops, ICMP ping 58.7 ms median | loopback (no network); delay, jitter and loss added by each test player |
| Measured alongside | ICMP ping every 0.2 s from the home machine to the server; `mtr` route trace | - |

**The games:**

| Run | Game | Players measured | Length |
|---|---|---|---|
| AI game | 4v4 on Seton's Clutch: four test players (two a team) each teamed with AIs, four AIs fighting. Teams share their vision, so each test player receives everything its AI allies see and fight. Victory set to sandbox so the game runs its full length. Each test player orders a unit every 3 s while it has one. Played over the internet and, as the baseline, on the home machine with no network. | 4 | 30 minutes (18,000 beats) |
| Whole 1v1 | recorded FAF 1v1 26930624, replayed through the server with the real players' commands; played twice | 2 | 8,191 beats (14 minutes) |
| Whole 8-player game | recorded FAF 8-player game 26928802, replayed the same way | 8 | 23,202 beats (39 minutes) |
| 10-minute 4v4 | 4v4 on Seton's Clutch as above but normal victory, orders every 3 s; over the internet, and for every simulated link | 4 | 10 minutes |
| Recorded 12-player game | FAF game 26935800, before the compression fix (only in the earlier loss matrix) | 12 | first 10 minutes |

**Did the 2-CPU server keep up?** Yes in every internet run but the 8-player game. The AI game ran 30:00 of game time in 30:02 and its slowest beat took 50 ms of the 100 available. The 10-minute 4v4 ran 10:00 in 10:02 (slowest beat 25 ms). The two 1v1 runs had 6 and 3 of 8,191 beats late. So their latency figures are network plus normal server work, not an overloaded server.

**What Part 2 simulated, exactly:** each test player runs a relay in its own process between itself and the server. Every datagram, in both directions, is dropped at random with the set probability (each datagram independently), or else held for the set delay plus a random extra between 0 and the jitter value (uniform), then passed on. Datagrams can overtake each other. No bandwidth limit was set. A setting of "30 ms each way, 3 ms jitter" gives an RTT of about 63 ms.

# Part 1: real games over the internet

Nothing in this part is simulated.

## Throughput

| Game | Players | Download per player, mean (KB/s) | Busiest 10 s, 95th pct. / max over players (KB/s) | Before compression, mean (KB/s) | Upload per player, mean (KB/s) | Server upload, mean / busiest 10 s (KB/s) |
|---|---|---|---|---|---|---|
| 4v4 AI game, 30 min, internet | 4 | 31.5 | 49.7 / 55.5 | 44.1 | 0.71 | 125 / 214 |
| 4v4, 10 min, internet | 4 | 15.9 | 27.8 / 29.1 | 23.7 | 0.74 | 62 / 109 |
| whole recorded 1v1, internet | 2 | 28.7 | 107.4 / 113.1 | 44.9 | 0.52 | 57 / 139 |
| whole recorded 1v1 again, internet | 2 | 28.7 | 107.5 / 113.0 | 44.9 | 0.53 | 57 / 139 |
| whole recorded 8-player game, internet | 8 | 82.6 | 200.1 / 222.5 | 104.0 | 0.78 | 661 / 1560 |
| *for comparison: the same AI game, no network* | 4 | 30.0 | 45.3 / 56.7 | 41.9 | 0.66 | 120 / 223 |

The first 40 s (joining and the first whole view of the map) are left out of these figures. "Server upload" sums only the measured players: in the AI game the AIs need no views, so a 4v4 with eight remote players would need about twice as much. The internet and no-network AI games needed the same bandwidth (31.5 and 30.0 KB/s): the path did not change what was sent, only how it arrived.

![Per-player download, 30-minute 4v4 AI game over the internet](../images/server-network/throughput_inet-ai.svg)

![Per-player download, whole recorded 1v1 over the internet](../images/server-network/throughput_inet-1v1.svg)

![Per-player download, whole recorded 8-player game over the internet](../images/server-network/throughput_inet-8p.svg)

![Server upload to all players](../images/server-network/server_upload.svg)

**What drives it.** Traffic grows as units pile up: in the recorded 8-player game the median player received 11 KB/s in the first five minutes and about 150 KB/s in the last ten. Animated bones (poses) were about 70 % of a late 1v1's bytes when measured on 2026-11-11. Players in the same game can need very different bandwidth, because each receives only what their team sees. In the 1v1 one player's download rose from 8 KB/s in the first minute to 97 KB/s in the last, while the other's stayed at 24 KB/s or less. Compression saves less in big games: 36 % of the bytes over the whole 1v1, 20.5 % over the whole 8-player game (19 % in its last ten minutes).

**Connection a player needs.** From the busiest 10 seconds: about 1 Mbit/s down for a 1v1 and about 2 Mbit/s down for an 8-player game, under 0.1 Mbit/s up. The server needs about 12.5 Mbit/s up for the busiest stretch of an 8-player game.

## Jitter, loss and RTT

| Run | Players | Views late, median / 90 % / 99 % / worst (ms) | Connection RTT, median / 99 % / worst (ms) | Download: server datagrams lost, of received (worst 1 s) | Download: datagrams out of order | Upload: share counted lost, mean / worst second (%) | ICMP ping median / 99 % / worst (ms), lost | Views, failed to decode | Rejoins |
|---|---|---|---|---|---|---|---|---|---|
| 30-min 4v4 AI game, internet | 4 | 47 / 75 / 140 / 542 | 60.2 / 110.1 / 165.5 | 21 of 339,686 (0.006 %; worst 1 s 8.3 %) | 0 (0.000 %) | 0.11 / 12.5 | 58.7 / 61.2 / 93.9, 1 of 9316 lost | 72004, 0 | 0 |
| 10-min 4v4, internet | 4 | 20 / 40 / 91 / 351 | 62.0 / 82.0 / 140.1 | not recorded | not recorded | 0.19 / 12.1 | 58.7 / 60.2 / 66.3, 0 of 3688 lost | 24008, 0 | 0 |
| whole recorded 1v1, internet | 2 | 51 / 121 / 495 / 1186 | 64.1 / 265.6 / 286.8 | not recorded | not recorded | 0.67 / 11.7 | 58.8 / 61.2 / 73.7, 0 of 4416 lost | 16400, 0 | 0 |
| whole recorded 1v1 again, internet | 2 | 57 / 73 / 82 / 119 | 69.3 / 70.5 / 71.6 | 0 of 65,094 (0.000 %) | 0 (0.000 %) | 0.07 / 12.1 | 58.8 / 61.3 / 66.0, 0 of 4418 lost | 16400, 0 | 0 |
| whole recorded 8-player game, internet | 8 | see below | 62.2 / 137.2 / 247.4 | not recorded | not recorded | 0.17 / 12.5 | 58.7 / 60.9 / 74.1, 0 of 12201 lost | 185616, 0 | 0 |
| *for comparison: the same AI game, no network* | 4 | 42 / 64 / 148 / 255 | 9.3 / 11.5 / 12.9 | not recorded | not recorded | 0.03 / 11.3 | no network | 72004, 0 | 0 |

"Views late" takes, per run, the median of the players' medians and the worst player's 90 %, 99 % and worst. Download loss and reordering were recorded only by the test player built during these runs, so only the AI game and the second 1v1 have them. The 1v1 was played twice to see whether the first run's RTT episode repeats; the game and its traffic were identical (28.7 KB/s per player both times). In the 8-player game the server fell a minute behind real time (see Problems found), so its "views late" (median 64 ms, worst 62 s) measures the server, not the network; its RTT and ICMP columns are the network figures.

![How late views arrive](../images/server-network/jitter.svg)

![Round-trip time through the 30-minute AI game](../images/server-network/rtt_internet_ai.svg)

![Download loss through the 30-minute AI game](../images/server-network/loss_internet_ai.svg)

**Reading these together.**

- **Jitter.** On this path the network added little: the AI game's views came 47 ms late at the median over the internet and 42 ms with no network at all, and the 99th percentiles were 140 and 148 ms. Most of the lateness is the server's own beat timing on 2 CPUs (a beat took up to 50-60 ms late in the game). The internet showed in the worst case (542 against 255 ms), during the short episodes below.
- **Loss.** The game's own traffic lost 21 of 339,686 server datagrams in the AI game, in two bursts (around minutes 1.5 and 10.5) and a few single seconds; a player lost datagrams in only 1 to 6 of its roughly 1,750 seconds. ICMP lost 1 of 9,316 pings. Nothing arrived out of order. The server machine's own send queue dropped nothing during the runs.
- **Upload loss reads high.** The upload column counts a datagram lost before a late ack can prove it arrived. With no network at all it still showed 11.3 % in its worst second, and in the second 1v1 12.1 % while not one download datagram was lost, so its worst-second figures are this counting, not real loss.
- **RTT episodes affect one flow, not the path.** At minute 10 of the AI game one player's game RTT jumped to about 140 ms and took about three minutes to settle, while another player's RTT and the ICMP ping stayed at 57-60 ms. The first whole 1v1 had a similar five-minute episode on one of its two flows; the same game played again an hour later had none (RTT 66 and 70 ms every minute, no loss, views at most 119 ms late). All flows came from the same machine through the same home connection, and even in quiet periods two flows differed by a steady 4 ms, so the provider seems to carry different flows differently. The cause of the episodes was not found.

## Order latency in the AI game

| Run | Orders seen | Server ran it, beats later (median) | Server's answer, median / 90 % / 99 % (ms) | First view showing it, median / 90 % / 99 % / worst (ms) |
|---|---|---|---|---|
| AI game, internet | 2176 of 2189 | 2 | 126 / 162 / 222 | 234 / 271 / 345 / 455 |
| *AI game, no network* | 1876 of 1882 | 1 | 57 / 108 / 138 | 165 / 220 / 289 / 385 |

The internet added 69 ms to the median, a little more than one game-channel RTT (60 ms). Each test player sends an order every 3 s while it has a unit left; when the AIs killed a test player's last unit its orders stopped, which is why the totals differ between runs. Every order the server answered was applied.

# Part 2: simulated links

Everything in this part ran on one machine over loopback. The delay, jitter and loss are artificial, added by the test players as described under Setup.

## Latency against RTT

![Order latency by link](../images/server-network/latency_by_link.svg)

| Link | Connection RTT, median (ms) | Server ran it, beats later (median) | Server's answer, median / 90 % (ms) | First view showing it, median / 90 % / 99 % / worst (ms) | Orders seen |
|---|---|---|---|---|---|
| no delay | 10 | 1 | 52 / 107 | 158 / 214 / 312 / 321 | 192 of 196 |
| simulated 30 ms each way, 3 ms jitter | 65 | 2 | 133 / 171 | 240 / 275 / 366 / 373 | 192 of 196 |
| simulated 75 ms each way, 8 ms jitter | 160 | 3 | 232 / 265 | 339 / 371 / 439 / 449 | 192 of 196 |
| simulated 150 ms each way, 15 ms jitter | 316 | 4 | 378 / 424 | 475 / 539 / 611 / 619 | 192 of 196 |
| for comparison, real internet (Part 1, 10-min 4v4) | 61 | 2 | 128 / 166 | 233 / 268 / 303 / 358 | 768 of 780 |

Where the time goes, from the no-delay row: the server runs an order at the start of the next beat, so an order waits 0-100 ms (median answer 52 ms with a 10 ms RTT). The view of that beat is built when the beat ends and sent then (first view 158 ms). The RTT adds on top one for one: the first-view median minus the RTT is 148-179 ms in every row. The simulated 60 ms RTT and the real 59 ms path gave nearly the same result (240 and 233 ms).

The orders not seen were sent at or after beat 6,000, when the game had already stopped. Every order the server answered was applied (1,536 answers in these runs, none refused or dropped).

## Lockstep against the server at RTT 50, 100 and 150 ms

The first comparison here put this section's server runs (2026-11-15, a 4v4 with test players) next to lockstep figures from another day and another game (2026-11-10, a 1v1 of two clients through a relay that delayed each direction). That figure started when a beat was issued, not when an order was given. [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) replaces it: both designs in the same lab, with the same match, the same orders and the same networks, each measured from the order given to the beat holding it on that player's screen. There the server's median order took 166 ms with no delay and 225, 266 and 323 ms at RTT 50, 100 and 150 ms with jitter, against 543-548 ms for native ICE at every one. The comparison adds how steady the picture stays and whose game a bad connection spoils.

## Loss

![Order latency and late views under packet loss](../images/server-network/latency_by_loss.svg)

Simulated 50 ms each way (RTT about 105 ms) with 5 ms jitter, plus random loss of each datagram in both directions.

| Simulated loss each way | Upload loss the connection counted, mean (%) | First view showing an order, median / 90 % / 99 % (ms) | Views late, median / 99 % / worst (ms) | Views decoded |
|---|---|---|---|---|
| 0 % | 0.0 | 270 / 322 / 404 | 23 / 96 / 164 | 6002, 0 failed |
| 1 % | 1.6 | 278 / 328 / 439 | 25 / 167 / 274 | 6000, 0 failed |
| 3 % | 3.9 | 270 / 382 / 470 | 34 / 201 / 377 | 6002, 0 failed |
| 5 % | 7.0 | 297 / 383 / 491 | 29 / 219 / 481 | 6002, 0 failed |

A lost datagram is resent and later views wait behind it, so loss stretches the tail while the median barely moves. The earlier matrix (2026-11-10, a 12-player game, before compression) went further: at 300 ms and 5 % loss views came up to 2.3 s late, a 2 s cut in the link was bounded by the cut (2.1-2.4 s worst), and no player disconnected.

# Part 3: the server's side of a link, on the bench

Added 2026-12-07. The network bench of [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md) runs the server's real `NetChannel` against a player's, on simulated links, and prints each channel's counters at the end of a run. These are 10-minute runs, views of 1,000 bytes on average (early in a game), two seeds each. "Counted lost" is the share of the server's datagrams it counted lost and sent again: losses on the link, resends lost again, and datagrams that were only late ("spurious", their acknowledgement came after all).

| Link | Loss each way | Server datagrams a second | Counted lost | Spurious (10 min) | Resent (KB/s) | Resend timeout (ms) | Round trip, smoothed (ms) | Count threshold / time threshold (eighths of a round trip) | Views late, 99 % (ms) |
|---|---|---|---|---|---|---|---|---|---|
| 20 ms each way, ±5 | 10 %, one at a time | 19.9-20.1 | 12.2-12.7 % | 43-67 | 1.90-2.03 | 80-87 | 42 | 3 / 9 | 154-161 |
| 20 ms each way, ±5 | 10 %, in runs of 3 | 19.5-19.7 | 10.9-12.2 % | 12-34 | 1.57-1.83 | 78 | 41-42 | 3 / 9 | 357-411 |
| 20 ms each way, ±5 | 6 %, in runs of 3 | 18.8 | 6.8-7.3 % | 0-5 | 0.92-1.00 | 82-86 | 40-42 | 3 / 9 | 267-277 |
| wifi (15 ms ±25) | 2 %, in runs of 3 | 17.9-18.0 | 2.3-2.6 % | 0-2 | 0.30-0.35 | 104-122 | 26-39 | 3 / 9 | 160-166 |
| wifi, datagrams may pass each other | 2 %, in runs of 3 | 18.2-18.3 | 2.1-2.4 % | 128-137 | 0.52-0.57 | 97-137 | 20-36 | 5-7 / 16 | 152-169 |
| worst (75 ms ±50) | 5 %, one at a time | 18.0 | 4.0-4.4 % | 25-33 | 0.57-0.61 | 303-331 | 144-154 | 3 / 9 | 394-402 |

- **The server resends what is lost, about once per loss.** Counted lost tracks the link's loss, a little above it at 10 % where a resend is sometimes lost again. The bytes resent are 3 to 18 % of the about 11 KB/s the server sends a player early in a game.
- **Runs of losses cost the time, not the count.** At 10 % loss the 99th percentile of views late goes from 154-161 ms (losses one at a time) to 357-411 ms (in runs of 3). A run outlasts the resend timeout, the resend falls into the same run, and the timeout doubles each time until something new is acknowledged ([NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#problems-found), problem 2). The server now copies each resend after a timeout once, 20 ms later (`--timeout-copy-ms`): in the lab it froze 381 against 540 ms a minute at 8 % loss in runs of 4 and 9 against 122 on the worst network.
- **Reordering is learned.** On a link where datagrams pass each other, the server first counts late datagrams lost (128-137 spurious losses in 10 minutes), then raises its thresholds to 5-7 later datagrams and 16 eighths of a round trip, as its rules say, and stops.
- **The resend timeout is the round trip plus a margin**: 78-137 ms at a 40 ms round trip, 303-331 ms at 150 ms, above the 50 ms floor in every run, which is why the floor's setting (`minrto`) changed nothing in the sweeps.

The server's own settings, swept on the bench ([NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#console-variable-sweeps)): its congestion window (then `--congestion-control`, Reno's; on by default with a queue target since 21 December, [SWITCHES.md](../reference/SWITCHES.md)), the acknowledgement delay and the least resend timeout moved a player's freezes on the bad network between 117 and 568 ms a minute in 3-minute cells, where a few freezes decide the figure. None moved the delay after a click by more than 50 ms. The view's size did (30,000-byte views: 351 against 234 ms on the typical network), by the time a large view takes and the deeper buffer it settles on.

**A player's slow uplink stalls the server's stream to that player.** On a 256 kbit/s uplink, one 44,891-byte order made the player's channel resend it 3 to 13 times over in 7 of 8 late-game runs. The player's acknowledgements of the views waited behind it, and the server's views to that player arrived up to 3.3 to 13.8 s late ([NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#problems-found), problem 1). The server's congestion window does not help; the resends come from the player's side.

A congestion window on the player's own channel (the bench's `clientcc=1`) removes it. In the same 8 runs no view came more than 1.4 s late, orders reached the screen after 260 to 344 ms (median of the minute), and the player resent at most 109 KB. The game client has it since 8 December (`net_ServerLinkCongestion`, on by default).

Rerun with the window on and off (3 runs of the late game): frozen 290 against 6,297 ms a minute, the latest view 1.1 against 10.6 s late. Early in a game one run in three still resent 334 KB and held orders up to 12 s while the views stayed smooth. At ordinary loss (3 % steady, `bad`, `wifi`, 11 runs each) the order's median moved by 5 to 11 ms either way.

In the lab, on a 256 kbit/s uplink with heavy orders over 10 minutes (two games each), the window froze 15 and 17 ms a minute against 115 and 16 without, with orders' 99th percentile at 1,255 and 1,244 against 1,427 and 1,631 ms.

**The model** ([NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#client-server)) draws the server's datagrams to a player through these same rules and plays the views through the client's display code; its predictions against these runs and the lab's games are there and in [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md).

# Part 4: bandwidth per game size

Three recorded FAF games played whole, at normal speed, through the server's seats and network on one Linux machine with no network between them (loopback): the 1v1 26930624 (8,191 beats), the 8-player game 26928802 (23,202 beats) and the 16-player game 26913258 (28,226 beats). Each seat had a test player that decoded every view and printed its download every 10 seconds. The replay's players' commands drive the game, so every player's view is what that player's team would see. Measured on 2026-12-08 on master as of `19e508a86`, where players receive each unit's animation clips and timing and play them themselves instead of receiving every animated bone. The same runs before that change are given for comparison. The first 40 s (joining and the first whole view of the map) are left out.

Each game ran twice: with no limit on animation data, and with each player's animation data limited to 16 KB/s (server option `--pose-budget-kbps 16`, units on the player's screen first). Every run played its replay with no checksum mismatch, every view of every player decoded, and the 8- and 16-player games reached their recorded end. The 1v1 recording stops before the game's end.

| Game | Animation limit | Download per player, mean (KB/s) | Before compression, mean (KB/s) | Busiest 10 s of any player (KB/s) | Upload per player (KB/s) | Server upload, mean / busiest 10 s (KB/s) | Server upload, busiest 10 s (Mbit/s) |
|---|---|---|---|---|---|---|---|
| 1v1 | none | 17.4 | 29.2 | 44.3 | 0.60 | 35 / 82 | 0.7 |
| 1v1 | 16 KB/s | 17.4 | 29.2 | 44.2 | 0.59 | 35 / 82 | 0.7 |
| 8 players | none | 79.6 | 103.7 | 204.2 | 0.67 | 569 / 1,346 | 10.8 |
| 8 players | 16 KB/s | 75.9 | 98.4 | 175.7 | 0.67 | 534 / 1,239 | 9.9 |
| 16 players | none | 56.0 | 78.5 | 141.7 | 0.62 | 654 / 1,439 | 11.5 |
| 16 players | 16 KB/s | 52.7 | 73.7 | 144.0 | 0.60 | 567 / 1,470 | 11.8 |

"Server upload" sums every player's download in each 10-second window. The 16-player game needed less per player than the 8-player one, and about the same server total.

**Before players played animations themselves** (the same games and runs, a day earlier):

| Game | Animation limit | Download per player, mean (KB/s) | Busiest 10 s of any player (KB/s) | Server upload, busiest 10 s (Mbit/s) | Bytes per player over the game, before → after |
|---|---|---|---|---|---|
| 1v1 | none | 31.4 | 120.2 | 1.2 | 25.5 → 14.1 MB (-45 %) |
| 1v1 | 16 KB/s | 19.8 | 42.2 | 0.6 | 16.0 → 14.1 MB (-12 %) |
| 8 players | none | 87.0 | 245.8 | 13.4 | 205.7 → 193.7 MB (-6 %) |
| 8 players | 16 KB/s | 77.4 | 185.6 | 11.2 | 194.3 → 189.1 MB (-3 %) |
| 16 players | none | 50.1 | 190.6 | 14.4 | 182.2 → 172.4 MB (-5 %) |
| 16 players | 16 KB/s | 46.9 | 146.0 | 9.5 | 173.7 → 169.5 MB (-2 %) |

Compare the bytes over the game rather than the means: the earlier 16-player run fell behind real time (3,723 s for its 28,226 beats, against 3,152 s now), which spread its bytes over more seconds. In a 1v1, where animated units are most of what changes, playing animations on the player's side halves the traffic, and the 16 KB/s limit no longer changes it. In the 8- and 16-player games the change is 2-6 %, so animations are a small share of their bytes.

**The same recordings on 2026-12-30** (master as of `f7b04a806`, no limit on animation data, one Linux machine that other jobs kept busy). The figures are bytes a beat times ten, so a game that runs late doesn't look smaller; like the ones above they count every datagram and leave out the first 40 s. The older runs are per second of real time.

| Game | Beats counted | Download per player, 2026-12-08 (KB/s) | Download per player, 2026-12-30 (KB/s) | Difference | Range over players (KB/s) |
|---|---|---|---|---|---|
| 1v1 | 7,771 | 17.4 | 19.0 | +9 % | 18.2-19.7 |
| 8 players | 20,854 | 79.6 | 89.4 | +12 % | 84.5-97.8 |

The cause of the difference is not traced. The 8-player game's test players stopped at beat 21,264 of 23,202, so its last three minutes are missing here and present in the older figure. That game also ran late (8.9 beats a second), so nothing about time is read from it, nor from its busiest 10 seconds. Both games played their recording with no checksum mismatch, and every view decoded.

**Connection a player needs**, from the busiest 10 seconds of any player: about 0.4 Mbit/s down for a 1v1 and about 1.7 Mbit/s down for an 8- or 16-player game, under 0.1 Mbit/s up. The server needs about 0.7 Mbit/s up for a 1v1 and about 11-12 Mbit/s for 8 or 16 players. The minimums the server host publishes with each lobby (165 KB/s per player up to 2 players and 360 KB/s above, set from the runs of 2026-11-11) are above every figure here.

# Part 5: server time per game size

Recorded FAF games played through the server's seats and network on one Linux machine (Xeon Gold 6144) over loopback, with one test player per seat. All seats are human players. The server had 4 cores and 3 simulation workers, and the test players ran on 4 other cores. Measured on 2026-11-09 on master as of `b8fe24238`.

**The first 10 minutes, at normal speed.** CPU time is what all the server's threads used together, loading the map included, divided by the beats played. It covers the simulation, building every player's view and sending it.

| Players | Replay | Server CPU per beat (ms) | Beats late | Time lost (s) | View data per player, mean / highest (KB/s) | Server upload, uncompressed (KB/s) |
|---|---|---|---|---|---|---|
| 2 | 26930624 | 15.8 | 4 of 5,999 | 0.0 | 28.6 / 39.0 | 63.4 |
| 4 | 26997189 | 13.2 | 64 of 5,997 | 0.2 | 11.8 / 15.9 | 57.8 |
| 8 | 26928802 | 45.4 | 24 of 5,998 | 0.1 | 31.8 / 37.0 | 293.0 |
| 12 | 26935800 | 49.2 | 95 of 5,992 | 0.3 | 27.2 / 31.4 | 410.8 |
| 16 | 26913258 | 65.1 | 89 of 5,992 | 0.3 | 28.9 / 34.6 | 587.3 |

Every view of every player decoded and no replay checksum differed. "Highest" is the player who received the most; with 16 players or fewer the 95th percentile is that same player.

**Don't read the two data columns as the bandwidth a player needs.** These runs sent uncompressed streams (Problems found, 2) and came before players played animations themselves, and the first 10 minutes are lighter than the rest of a game. They compare game sizes with each other. [Part 4](#part-4-bandwidth-per-game-size) has the bandwidth of whole games for 2, 8 and 16 players.

**Whole games, as fast as they go.** The same server set-up with no pacing, and test players that receive the views without decoding them:

| Players | Replay | Beats | Real time (s) | Real time per beat, mean (ms) |
|---|---|---|---|---|
| 8 | 26928802 | 23,202 | 884.8 | 38.1 |
| 16 | 26913258 | 28,226 | 1,376.3 | 48.8 |

Both reached their recorded end with no checksum mismatch. These are means over the whole game, so they don't show its slowest stretch. [How many games fit on a server](PERFORMANCE.md#how-many-games-fit-on-a-server) is measured separately.

# Problems found

1. **Listening on all addresses fails on a server with two addresses.** The rented server has two public addresses on one interface. The game server listened on `0.0.0.0`; its answers left from the machine's default address, not the one the players sent to, and the home NAT dropped them. The server received 1,356 datagrams and no player joined. Binding `--listen` to the public address worked around it. The network code had no way to answer from the address a datagram arrived on. Fixed later the same day, with IPv6 support (issue #160). A server listening on all addresses (`0.0.0.0` or `[::]`) on Linux now answers each player from the address the player sent to. A regression test sends to 127.0.0.3 on a server listening on all addresses and fails without the fix.
2. **The replay test mode sent uncompressed streams.** `headless --seats-listen` built its network without the server's compression level, so it measured about 25 % more bytes than decoded views instead of about a third fewer. Fixed in `5b039f406`; the recorded 12-player run in the earlier loss matrix ran before the fix.
3. **2 CPUs are not enough for a late 8-player game.** The rented server fell behind real time in the recorded 8-player game: 2,555 of 23,202 beats late and 61.1 s lost over 2,381 s. That is why that run's "views late" reaches a minute: the views were on time for a game that ran slow. The capacity test of 2026-11-04 (about 4 games per core on bigger machines) still stands; a 2-CPU machine is small.
4. **One flow's RTT can be much worse than another's on the same path.** In the whole 1v1 one player's RTT reached 287 ms (per-minute medians 183, 252, 175, 126, 110 ms, then 59-77 ms). The other player, on the same machine and NAT, stayed at 62-66 ms, and ICMP ping stayed at 58.8 ms median. The same game played again an hour later had no episode, and the AI game had a shorter one on one flow at minute 10. The game recovered each time without a rejoin. The episode in the AI game cost the affected player little: its 60 orders during those three minutes showed after 248 ms (median, worst 455 ms), against 234 ms for its other 521 orders.
5. **A changed address ends a server player's game.** The game client connects to the server once and has no way back in, so a player whose home address changes (a router restart, a mobile handover) is out for the rest of the game. Native ICE links run ICE again and come back. Measured in [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#events-on-one-connection).
6. **A player's slow uplink can stall the server's views to that player for seconds.** A large order on a 256 kbit/s uplink is resent many times over by the player's own channel, and the player's acknowledgements wait behind it ([Part 3](#part-3-the-servers-side-of-a-link-on-the-bench)). Since 8 December the player's channel keeps a congestion window (`net_ServerLinkCongestion`), which removes it late in a game; early in a game one bench run in three still held orders for seconds.

# What these runs do not cover

- **Real game clients.** The test players decode everything a client decodes but draw nothing; a Windows client's frame time and its view buffer come on top of the latency figures.
- **Players far away or in many places.** The only real path was one home connection to one server 59 ms away. All test players shared that connection and NAT. Longer and worse paths were only simulated.
- **Human players in the AI game.** The test players' own armies stood idle apart from their orders; their teams' AIs did the fighting.
- **The lobby** (FAF sign-in, lobby, launch). The game traffic measured here is the same after launch; the lobby itself was not measured.
- **A real second machine on the LAN, and Windows.** Every non-internet figure is one Linux machine over loopback; the server and test players ran on Linux only.
- **12- and 16-player games over the internet.**
- **Whole games with 4 and 12 human players.** Part 5 has their first 10 minutes only, and one game per size.

# How to rerun

Build `server`, `headless` and `scfa_server_probe` on Linux (preset `linux-clang-x64-release`; `scfa_server_probe` is `EXCLUDE_FROM_ALL`, so name it as a target). On the server machine, `--data` is a folder with the FAF game data, maps and, for replays, the `.scfareplay` files.

**A match with test players** (the AI game and the 10-minute 4v4). The match file is a Lua file with `MatchSeed`, `MatchTokens` (one token per player uid) and `MatchConfig` (`GameOptions` and `PlayerOptions`, as FAF's lobby writes them). The AI game used `ScenarioFile = '/maps/scmp_009/scmp_009_scenario.lua'`, `Victory = 'sandbox'`, `MatchSeed = 5151`, human seats with `OwnerID` 1001-1004 on teams 2, 2, 3, 3 and four `AIPersonality = 'adaptive'` AIs, two on each team.

```sh
server --match match4v4ai.lua --out <dir> --data <data> --listen <the server's public address>:27250 \
  --join-seconds 90 --timeout 38 --stop-beat 18000 --status-minutes 0.25 /simworkers 1 /nobugreport /nosound
```

On each player's machine, one per uid:

```sh
scfa_server_probe --server <address>:27250 --uid 1001 --token <its token> --seconds 1900 \
  --beat-ms 100 --rate-every 1 --order-at 25 --order-every 3
```

These runs used the server's own public address in `--listen`, as `0.0.0.0` failed then (Problems found, 1); with that fixed, `0.0.0.0` or `[::]` work too. For the 10-minute 4v4 use normal victory, `--stop-beat 6000` and `--seconds 700`.

**A recorded game** (the whole 1v1 and 8-player game): the replay's players' commands drive the game, and each test player takes one seat (uid 0, 1, ...) with the token `seat-<uid>` and no orders of its own.

```sh
headless --replay <data>/replays/<id>.scfareplay --seats --seats-listen <address>:27251 \
  --view-pipeline 2 --pace 100 --timeout <minutes> /init <data>/faf/bin/init_replay.lua /nobugreport /nosound /simworkers 1
scfa_server_probe --server <address>:27251 --uid 0 --token seat-0 --seconds <n> --beat-ms 100 --rate-every 1
```

**Bandwidth per game size** (Part 4): the recorded-game command above with `--pace 100`, and `--pose-budget-kbps 16` for the runs with the animation limit; one test player per seat with `--rate-every 10`. The figures are the test players' 10-second rate lines, from 40 s on.

**Server time per game size** (Part 5): the recorded-game command above under `time`, with `--pace 100 --timeout 10 /simworkers 3`, the server and the test players each pinned to 4 cores of their own (`taskset`), and `--seconds 720` for each test player. CPU per beat is user plus system time divided by the beats the run prints. For the whole games leave out `--pace`, use `--timeout 150` and give the test players `--no-decode`; the time is the `play=` figure the run prints.

**Simulated links**: add `--latency-ms <each way>`, `--jitter-ms <n>` and `--loss <percent>` to a test player. Each test player can have its own link in the same game.

The test player prints a rate line every second (`--rate-every 1`: bytes, wire in and out, RTT, loss, datagrams received, missing and reordered), one line per order and a summary of the orders at exit. The figures in this document are percentiles over those lines.
