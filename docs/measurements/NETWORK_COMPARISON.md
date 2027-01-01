# Four ways to connect: the same games, the same networks

The same game played four ways, on the same simulated networks, with the same orders, measured the same way:

- **FAF retail**: the shipped game's network behaviour through FAF's ICE adapter. The adapter (FAF's Java program, unchanged) finds a path between each pair of players and forwards the game's packets; the game plays in lockstep: every player runs the whole game and waits for every other player's orders. The lab's players are Linux builds of our engine. So the retail exe itself did not run: FAF retail here is our engine's rebuilt network code with the shipped send settings, and it keeps one addition of ours, a short check of the order stream in each acknowledgement (`net_CheckOrderStreams`, on by default). It stands for the shipped game as far as that rebuilt code behaves like it.
- **Our engine + FAF's ICE adapter**: our engine in the same kind of game, through the same adapter, with our engine's send settings (a beat leaves as soon as it is written, a lost packet is resent after about a round trip, 65,536 bytes a second). It is meant to play with players on any build. In the lab every player of a game used the same setup, so a mixed game through the adapter was not run here (two-player games with a released build and with the retail exe, not through the adapter, are in [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#two-client-games)).
- **Native ICE**: the players connect straight to each other with our own ICE links (libjuice) and play in lockstep over our own network code (`net_GameChannel`), which needs every player on this engine.
- **Client-server**: every player connects to our dedicated server, which runs the game and sends each player what it sees. A *server player* below is a player in such a game.

Issue #529 asked for this. 172 lab games, run on 2026-12-06 and 07; the lab, the players and the measures are under [Method](#method), the tools in `tools/netcompare`. The model of [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#the-model) predicts every game; how well is under [The model against the lab](#the-model-against-the-lab).

## Answers

**Is client-server better than native ICE?** Mostly yes. Your units react sooner after you click, and a player with a bad connection only spoils the game for themselves. One thing must be fixed first: if your internet drops for 10 seconds or your home IP address changes, client-server puts you out of the game for good, because the game can't reconnect yet. Native ICE freezes everyone for about 11 seconds and then carries on.

**Is native ICE better than FAF retail?** Yes, once there is packet loss. With a clean connection all three lockstep setups feel the same. With 1 % packet loss FAF retail already froze the game for 0.6 s every minute, and for 12.7 s every minute at 5 % loss; native ICE didn't freeze at all up to 5 %. Native ICE needs every player on this engine.

**Does our engine help through FAF's ICE adapter?** Yes, a lot up to a bad connection, and with players on any build: at 1 % loss 14 ms a minute frozen against FAF retail's 604, at 5 % 2.0 s against 12.7 s, on every `bad` connection 6.2 s against 12.2 s. On the `worst` connections it froze 24.2 s a minute against 28.2 s; only native ICE (1.8 s) holds up there.

**Which column is what FAF players have today?** FAF retail: the shipped game through FAF's ICE adapter. That is FAF's choice, not a limit of the other columns. Native ICE needs no change to FAF's lobby server, and the FAF client change that starts it has been open since 16 November 2026 ([FAForever/downlords-faf-client#3599](https://github.com/FAForever/downlords-faf-client/pull/3599); the review's points were answered on 23 November, and no maintainer has reviewed it since).

FAF's developers decline to adopt this engine on principle, and with it they keep the network behaviour of the FAF retail column: freezes from 1 % packet loss, and all four players frozen by one player's `worst` connection. So a comparison against "what FAF players have today" measures that choice, not what is available: native ICE and the rest of this engine's network work are there to use now.

Against FAF retail, client-server's lead under loss is much larger than against native ICE (at 3 % loss FAF retail stood still 5.2 s a minute, client-server's real views 0.8 s and native ICE 0).

**Does lockstep stall less because its network code copes better with loss?** Partly it buys that with delay. Lockstep holds every order for 500 ms (`net_Lag`), so a beat may arrive up to 500 ms late without anyone seeing it; the server client's view buffer holds about 100 ms. Client-server takes the shorter delay and pays with short gaps between views; a larger view buffer would move it towards lockstep's trade. The two were not compared at the same amount of buffering ([Not done](#not-done)). A busy home line shows the trade most. With another device filling a router that has no smart queue management (SQM), the server player's orders took 689 ms at the median, while native ICE's 500 ms absorbed the same queue (554 ms). A router with SQM brought the server player back to 208 ms ([Slow and busy lines](#slow-and-busy-lines)).

## Summary

Each result below is the same game, played with the same orders on the same simulated home connections, once per way of connecting. Three of the four ways are **lockstep**: every player's computer runs the whole game and waits for every other player's orders before it moves on (FAF retail, our engine + FAF's ICE adapter, native ICE). In client-server only the server runs the game.

The network names describe one player's home connection (delay one way, how much it varies, packets lost):

- `typical`: 20 ms, ±10 ms, 0.5 %;
- `wifi`: 15 ms, ±25 ms, 2 % in short runs;
- `bad`: 40 ms, ±30 ms, 3 % in short runs;
- `worst`: 75 ms, ±50 ms, 5 %.

[The network](#the-network) has every condition. Data between two players crosses both their home connections, so it loses about twice as much as one of them. [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md) uses the same names for the whole way between two players, so its `bad` loses about half as much as this page's.

- **Delay after a click** (from giving an order to seeing it happen on screen, typical value):
  - Client-server: 166 ms with no ping, 225-323 ms with 50-150 ms ping. It grows with your ping to the server.
  - Native ICE: about 545 ms at any ping. Every order is held back half a second so that all players' games can run it at the same moment; that half second hides the ping.
  - They are about equal only when every player has a very bad connection (300 ms ping between players and 5 % packet loss).
- **Who suffers from one bad connection:**
  - Client-server: only that player. With one terrible connection in the game, the other three players' games didn't change.
  - Lockstep: everyone, because every player's game waits for the slowest player. In FAF retail one terrible connection froze all four players for 5.6 s every minute, with our engine through the adapter 1.8 s; with native ICE nothing.
- **Freezes:**
  - Native ICE almost never froze: not with unstable ping, packet loss up to 20 % (0.4 s a minute at 20 %), slow or busy home lines, 2 to 8 players, or a 40-minute game.
  - Client-server: the server's updates arrive with short gaps, and the game fills them by guessing the next moments, so the picture keeps moving. A visible freeze of 0.3-0.5 s a minute was left only when packets were lost in bursts, as on bad Wi-Fi. Those figures assume the guesses hide the first 200 ms of every gap, which was not checked on a real screen. Counting only the updates that really came from the server, the picture stood still 0.5-1.4 s a minute with loss spread out and 1.3-1.8 s a minute with loss in runs.
- **When each one breaks down:**
  - Native ICE: with packet loss up to 20 % on every connection it stood still at most 0.4 s a minute and kept 9.9 beats a second. That needs two changes made during these tests: a link stays up while the other player's own checks or game data arrive, not only answers to its own checks. Without the first (libjuice as released), links dropped and reconnected from 12-16 % loss and everyone froze about 6 s each time: 9.8 s a minute at 16 %.
  - FAF retail: freezes start at 1 % packet loss (0.6 s a minute), 5.2 s a minute at 3 %, 12.7 s at 5 %, and half speed on a terrible connection. Our engine through the same adapter: 0.01, 0.3 and 2.0 s a minute, and 6.2 s on every `bad` connection; with each data packet sent a second time after losses (on by default since 2026-12-07), 0.07 s at 5 % and 0.55 s on `bad`.
  - Client-server: a 10-second internet drop or a changed home IP ended that player's game; the client now reconnects by itself (back 0.7 s after a 10 s cut was noticed, 2.7 s after an address change). A home line busy with someone else's download raised that player's delay after a click to 689 ms; a router with smart queue management (SQM, which shares the line fairly) brought it back to 208 ms.
- **Internet use per player:**
  - Client-server: about 1 KB/s up; down, 20-24 KB/s early in a game and about 100 KB/s late in a 4v4.
  - Native ICE: the same up and down, growing with the number of players: 5, 23 and 67 KB/s with 2, 4 and 8 players.
- **Reliability:** every player connected in every game, and no game went out of sync.

## Test A: how long an order takes to reach the screen

The 4v4 (4 measured players, 4 AIs), 10 minutes of play in each design, the same orders (the typical schedule, about 2,000 measured orders a game), on every home connection the condition in the first column. Each native ICE link crosses two home connections, each server path one.

![Order given to shown on screen, round trip 100 ms with jitter](../images/net-comparison/latency_cdf_r100.svg)

![Order to screen by round trip, median](../images/net-comparison/latency_p50_by_rtt.svg)

![Order to screen by round trip, 99th percentile](../images/net-comparison/latency_p99_by_rtt.svg)

![Order to screen by loss on every home connection, 99th percentile](../images/net-comparison/latency_p99_by_loss.svg)

![Time the picture stood still, by condition](../images/net-comparison/stall_test_a.svg)

| Condition | Design | Order to screen, median / 90 % / 99 % / worst (ms) | Client-server: view arrived, median / 99 % (ms) | Stood still (ms a minute; server: real views, in brackets with made-up beats) | Pauses per 10 min | Beats a second |
|---|---|---|---|---|---|---|
| RTT 0, clean | Client-server | 166 / 212 / 227 / 271 | 67 / 137 | 51 (0) | 0.0 | 9.99 |
| RTT 0, clean | Native ICE | 543 / 585 / 596 / 601 | - | 0 | 0.0 | 9.99 |
| RTT 0, clean | FAF retail | 546 / 589 / 596 / 600 | - | 0 | 0.0 | 10.00 |
| RTT 0, clean | Our engine + FAF's ICE adapter | 549 / 589 / 599 / 605 | - | 0 | 0.0 | 10.00 |
| RTT 50, jitter | Client-server | 225 / 271 / 290 / 369 | 126 / 201 | 67 (0) | 0.0 | 9.99 |
| RTT 50, jitter | Native ICE | 548 / 589 / 598 / 604 | - | 0 | 0.0 | 9.99 |
| RTT 50, jitter | FAF retail | 550 / 594 / 595 / 601 | - | 0 | 0.0 | 10.00 |
| RTT 50, jitter | Our engine + FAF's ICE adapter | 545 / 585 / 596 / 603 | - | 0 | 0.0 | 10.00 |
| RTT 100, jitter | Client-server | 266 / 310 / 328 / 421 | 167 / 231 | 97 (0) | 0.0 | 9.98 |
| RTT 100, jitter | Native ICE | 544 / 585 / 596 / 600 | - | 0 | 0.0 | 9.99 |
| RTT 100, jitter | FAF retail | 548 / 585 / 595 / 601 | - | 0 | 0.0 | 10.00 |
| RTT 100, jitter | Our engine + FAF's ICE adapter | 549 / 585 / 595 / 600 | - | 0 | 0.0 | 10.00 |
| RTT 150, jitter | Client-server | 323 / 368 / 407 / 568 | 224 / 311 | 333 (51) | 10.6 | 9.95 |
| RTT 150, jitter | Native ICE | 544 / 585 / 595 / 602 | - | 0 | 0.0 | 10.00 |
| RTT 150, jitter | FAF retail | 549 / 589 / 598 / 606 | - | 0 | 0.0 | 10.00 |
| RTT 150, jitter | Our engine + FAF's ICE adapter | 544 / 590 / 595 / 600 | - | 0 | 0.0 | 10.00 |
| RTT 100, 1 % loss | Client-server | 283 / 387 / 431 / 472 | 174 / 315 | 1,233 (11) | 6.0 | 9.80 |
| RTT 100, 1 % loss | Native ICE | 548 / 590 / 595 / 600 | - | 0 | 0.0 | 10.00 |
| RTT 100, 1 % loss | FAF retail | 550 / 595 / 681 / 853 | - | 604 | 8.4 | 9.89 |
| RTT 100, 1 % loss | Our engine + FAF's ICE adapter | 548 / 585 / 595 / 708 | - | 14 | 0.3 | 9.99 |
| RTT 100, 3 % loss | Client-server | 362 / 422 / 534 / 700 | 177 / 399 | 834 (8) | 5.4 | 9.87 |
| RTT 100, 3 % loss | Native ICE | 549 / 589 / 595 / 601 | - | 0 | 0.0 | 10.00 |
| RTT 100, 3 % loss | FAF retail | 592 / 812 / 1,261 / 1,414 | - | 5,242 | 111.5 | 9.11 |
| RTT 100, 3 % loss | Our engine + FAF's ICE adapter | 549 / 590 / 619 / 761 | - | 286 | 3.3 | 9.94 |
| RTT 100, 5 % loss | Client-server | 392 / 495 / 600 / 909 | 187 / 455 | 500 (6) | 2.9 | 9.92 |
| RTT 100, 5 % loss | Native ICE | 545 / 585 / 595 / 601 | - | 0 | 0.0 | 9.99 |
| RTT 100, 5 % loss | FAF retail | 742 / 1,275 / 2,145 / 3,223 | - | 12,710 | 254.8 | 7.86 |
| RTT 100, 5 % loss | Our engine + FAF's ICE adapter | 561 / 663 / 1,936 / 3,831 | - | 1,980 | 28.1 | 9.65 |

- **Client-server shows an order sooner in every row**: 166 ms at the median with no delay, rising with the round trip to 323 ms at RTT 150, against native ICE's 543-549 ms. Native ICE's figure doesn't move with the round trip: an order goes into the beat `net_Lag` (500 ms) ahead of the one on screen, plus up to one beat's wait, and 500 ms covers every round trip measured here.
- **The server's view buffer adds about 100 ms.** The view holding an order arrived 67-224 ms after it was given (median, RTT 0 to 150). The median order reached the screen 99-101 ms after the median view arrived (164 against 63 ms at RTT 0, 323 against 224 at RTT 150). That is the price of a smooth picture from views that arrive unevenly.
- **Native ICE never stood still**, at any round trip or at up to 5 % loss on every home connection, and kept real time (9.99-10.00 beats a second). Its 500 ms absorbs what the network does, and native ICE repeats each datagram in the next ones, so a lost one costs no resend wait.
- **FAF retail** matches native ICE up to RTT 150 with jitter, then breaks down under loss: at 1 % the picture stood still 604 ms a minute; at 3 % 5.2 s a minute and the game ran at 9.11 beats a second; at 5 % 12.7 s a minute (21 % of play), 255 pauses in 10 minutes and 7.86 beats a second. A lost packet there waits at least 100 ms for its resend, and every beat waits for every player's acknowledgement too ([The model against the lab](#the-model-against-the-lab)).
- **Our engine through the same adapter** keeps most of that away: 14 ms a minute at 1 %, 286 at 3 %, 2.0 s at 5 % (9.65 beats a second), from the same packets sent at once and resent after about a round trip.
- **FAF's ICE adapter itself adds little.** The same packets sent straight over the native links, without the adapter's process, gave 616, 5,011 and 13,060 ms a minute at 1, 3 and 5 % loss, against 604, 5,242 and 12,710 through it.
- **The server's real views pause a little at every condition, and the buffer trades that for latency.** With jitter the gaps between real views added up to 67-333 ms a minute; at RTT 150 10.6 times in 10 minutes for 150 ms or more. Under loss the buffer grows: 1,233 ms a minute at 1 %, 834 at 3 %, 500 at 5 %, while the median order took 283, 362 and 392 ms. **Nearly all of these gaps are short.** The client makes up to two beats past the last real view. With those covering the first 200 ms of each gap, at most 0-51 ms a minute is left in any row (in brackets; see [What is measured](#what-is-measured-and-where)). In client-server a player's stalls should come from that player's own path only; Test B checks it with one bad connection.

### Above net_Lag, in beats, and inside bursts

Native ICE's own cost is the time an order took beyond `net_Lag` (shown minus given minus 500 ms). In beats, an order counts from the beat on screen when it was given to the beat that showed it.

| Condition | Native ICE: above net_Lag, median / 90 % / 99 % / worst (ms) | FAF retail's packets without the adapter's process: above net_Lag | Beats, median / 99 %: client-server; native ICE; FAF retail's packets |
|---|---|---|---|
| RTT 0, clean | 43 / 85 / 96 / 101 | 43 / 89 / 96 / 100 | 1 / 2; 6 / 6; 6 / 6 |
| RTT 50, jitter | 48 / 89 / 98 / 104 | 43 / 85 / 95 / 98 | 2 / 2; 6 / 6; 6 / 6 |
| RTT 100, jitter | 44 / 85 / 96 / 100 | 48 / 85 / 98 / 112 | 2 / 3; 6 / 6; 6 / 6 |
| RTT 150, jitter | 44 / 85 / 95 / 102 | 44 / 84 / 95 / 100 | 3 / 4; 6 / 6; 6 / 6 |
| RTT 100, 1 % loss | 48 / 90 / 95 / 100 | 48 / 90 / 208 / 735 | 2 / 4; 6 / 6; 6 / 7 |
| RTT 100, 3 % loss | 49 / 89 / 95 / 101 | 84 / 289 / 821 / 1887 | 2 / 4; 6 / 6; 6 / 11 |
| RTT 100, 5 % loss | 45 / 85 / 95 / 101 | 285 / 896 / 1756 / 2963 | 2 / 5; 6 / 6; 6 / 18 |

- **With native ICE the network added nothing**: 43-49 ms above `net_Lag` at the median and 101-104 ms at worst in every row, which is the wait for the next beat (0-100 ms) and no more. Every order showed 6 beats after the one on screen (`net_Lag`'s 5 and the open one).
- **With FAF retail's packets loss shows up here first**: at 1 % the 99th percentile was 208 ms above `net_Lag`, at 3 % 821 ms and at 5 % 1,756 ms (18 beats). (These two columns come from the earlier games that sent the shipped packets straight over the native links; through the real adapter the order-to-screen figures in Test A agree with them.)
- **Client-server showed an order 1-3 beats later at the median**, rising with the round trip.

Orders inside bursts, taken here as orders given in a second in which that player gave 10 or more, against the rest:

| Run | Design | Orders in bursts: n, median / 99 % (ms) | Other orders: n, median / 99 % (ms) |
|---|---|---|---|
| A-r100-sv | Client-server | 505, 279 / 321 | 1469, 263 / 327 |
| A-r100-ls | Native ICE | 505, 543 / 597 | 1485, 543 / 595 |
| A-r100-lx | FAF retail's packets, no adapter process | 505, 544 / 590 | 1485, 548 / 599 |
| A-l5-sv | Client-server | 505, 409 / 562 | 1466, 387 / 603 |
| A-l5-ls | Native ICE | 504, 544 / 598 | 1482, 548 / 595 |
| A-l5-lx | FAF retail's packets, no adapter process | 573, 819 / 2174 | 1683, 769 / 2304 |
| B-heavy-sv | Client-server | 3462, 282 / 722 | 1858, 262 / 332 |
| B-heavy-ls | Native ICE | 3502, 544 / 595 | 1867, 548 / 595 |
| B-heavy-lx | FAF retail's packets, no adapter process | 3511, 550 / 597 | 1867, 548 / 596 |

- **A burst costs native ICE nothing**: the beat carries the whole burst, so orders in bursts showed as fast as the others.
- **In client-server a burst waits behind itself.** With the typical orders the burst orders took 279 ms at the median against 263 ms. With the `heavy` orders and their 4,065-message action, the 99th percentile of the burst orders was 722 ms against 332 ms for the rest.

Order counts: about 1,970-1,990 measured orders a run (4 players). FAF retail's packets at 5 % loss gave 2,256: the schedule runs on the clock, and that game took longer to play its 6,000 beats. Every order given in the measured window reached the screen in every run. No native ICE player reported a desync (all 56 player logs of Test A: `desync-reports=0`).

The RTT 0 server row is a repeat: the first run overlapped another job on the same processors for its first two minutes. The repeat matched it within 2 ms at the median (166 against 164 ms) and stood still 51 ms a minute against 187.

## Test B: how steady the game stays, and whose game a bad connection spoils

4 measured players and 4 AIs, 5 minutes of play a run (the sweeps 3 minutes), the typical orders. Each condition was run twice: on **every** home connection, and on **one** (player 1's) with the others clean. The conditions are the bench's profiles from [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md), set on a home connection with half the bench's one-way delay. So two players with the same profile are the bench's delay apart and a player is half that from the server (`equal0` layout: no delay in the core).

| Profile | Delay each way (ms) | Jitter (ms) | Loss each way |
|---|---|---|---|
| lan | 0.5 | 0.5 | 0 |
| good | 10 | 3 | 0.1 % |
| typical | 20 | 10 | 0.5 % |
| wifi | 15 | 25 | 2 %, in runs of 3 |
| bad | 40 | 30 | 3 %, in runs of 2 |
| worst | 75 | 50 | 5 % |

### Every home connection

![Time the picture stood still, conditions on every home connection](../images/net-comparison/stall_all_all.svg)

| Profile | Client-server: order to screen, median / 99 % (ms) | Client-server: stood still (ms a minute; with made-up beats) | Native ICE: median / 99 % | stood still | FAF retail: median / 99 % | stood still, beats a second | Our engine + FAF's ICE adapter: median / 99 % | stood still, beats a second |
|---|---|---|---|---|---|---|---|---|
| lan | 166 / 224 | 11 (0) | 539 / 595 | 0 | 549 / 595 | 0, 10.00 | 539 / 595 | 0, 9.99 |
| good | 176 / 239 | 29 (0) | 555 / 599 | 0 | 550 / 596 | 0, 10.00 | 545 / 595 | 0, 10.00 |
| typical | 202 / 272 | 40 (0) | 548 / 599 | 0 | 538 / 595 | 5, 10.00 | 539 / 595 | 0, 10.00 |
| wifi | 202 / 334 | 683 (79) | 549 / 595 | 0 | 549 / 745 | 482, 9.92 | 545 / 595 | 0, 10.00 |
| bad | 350 / 544 | 466 (31) | 549 / 595 | 0 | 677 / 1,933 | 12,184, 7.94 | 627 / 940 | 6,210, 8.93 |
| worst | 534 / 962 | 518 (40) | 574 / 715 | 1,817 | 1,684 / 4,416 | 28,158, 5.29 | 1,237 / 2,062 | 24,243, 5.93 |

Client-server kept 9.90-10.00 beats a second and native ICE 9.66-10.00.

- **Client-server still shows orders sooner**, up to `worst`, where its median (534 ms) meets native ICE's (574 ms) and its 99th percentile (962 ms) passes it (715 ms).
- **Native ICE stood still only at `worst`**: 1,817 ms a minute and 9.66 beats a second. There a player-to-player path has a 300 ms round trip, 50 ms of jitter on each of its two connections and about 10 % loss each way, and some beats come after the 500 ms lead is spent. Every link stayed up (no ICE restart in the run).
- **The server's real views paused 466-683 ms a minute from `wifi` on**, a little under 1 % of play, with 6.5-12.9 pauses of 150 ms or more in 10 minutes; the client's made-up beats would leave 31-79 ms a minute of it.
- **FAF retail breaks down from `bad` on**: 12.2 s a minute at `bad` and 28.2 s a minute (47 % of play) at `worst`, where the game ran at 5.29 beats a second, about half speed. **Our engine through the adapter** halves it at `bad` (6.2 s) and stays out of Wi-Fi's freezes (0 against 482 ms a minute). But at `worst` it froze 24.2 s a minute too: there a link loses about 10 % each way, and every lost packet still waits for a round trip before its resend, while native ICE's repeats have sent it again already.

### One home connection: that player, and the others

![Time the picture stood still for the player on the bad connection](../images/net-comparison/stall_one_bad.svg)

![Time the picture stood still for the other players](../images/net-comparison/stall_one_others.svg)

| Profile on player 1 | Client-server: player 1, median order (ms) / stood still (with made-up beats) | Client-server: the others, median / stood still | Native ICE: everyone stood still | FAF retail: everyone stood still | Our engine + FAF's ICE adapter: everyone stood still |
|---|---|---|---|---|---|
| wifi | 220 / 724 (25) | 173 / 0 | 0 | 20 | 0 |
| bad | 375 / 309 (43) | 173 / 24 | 0 | 169 | 0 |
| worst | 512 / 588 (50) | 175 / 0 | 0 | 5,564 | 1,798 |

`lan`, `good` and `typical` on one connection gave no stall over 5 ms a minute in any design.

- **In client-server only the player on the bad connection pays**: their orders take longer and their picture stands still, while the other three see 173-175 ms and nothing standing still.
- **In lockstep everyone pays alike, because every player waits for the slowest link.** With native ICE there was nothing to pay up to `worst` on one connection. In FAF retail one `worst` connection made all four players stand still 5.6 s a minute, with our engine through the adapter 1.8 s.

### Where each design starts to stall

Jitter or loss on every home connection, round trip 100 ms (25 ms each way on every connection), 3 minutes a run. Loss comes in two kinds: independent (each datagram lost on its own) and in runs of 4 on average (Gilbert-Elliott, as Wi-Fi and a congested line lose). The jitter and burst sweeps ran client-server and native ICE only; the two adapter setups ran the loss sweep from 8 % (below 8 %, Test A has them).

![Time the picture stood still as jitter grows](../images/net-comparison/sweep_j_stall.svg)

![Order to screen, 99th percentile, as jitter grows](../images/net-comparison/sweep_j_p99.svg)

![Time the picture stood still as loss grows](../images/net-comparison/sweep_l_stall.svg)

![Order to screen, 99th percentile, as loss grows](../images/net-comparison/sweep_l_p99.svg)

![Time the picture stood still as loss in runs grows](../images/net-comparison/sweep_b_stall.svg)

![Order to screen, 99th percentile, as loss in runs grows](../images/net-comparison/sweep_b_p99.svg)

- **Jitter never stalled native ICE** up to 120 ms on every connection (0 ms a minute, 99th percentile 595-596 ms). The server's buffer gives way gradually: 28 ms a minute at 20 ms jitter, about 100 at 40-60, 213 at 80 and 406 at 120 (at most 5 ms a minute with made-up beats), with its 99th percentile rising from 318 to 610 ms.
- **Loss barely stalls native ICE.** Up to 12 % each way on every connection it stood still 0 ms a minute, 74 at 16 % and 419 at 20 %, at 9.92-9.99 beats a second, with the slowest orders at 596-648 ms (99th percentile). The first runs of this sweep showed 4.7 to 30.3 s a minute from 8 % on. Two things caused that: the lab itself (its routers lost ARP on the lossy lines and then held one player's datagrams for seconds, see [The network](#the-network); the rows from 8 % on were run again without it), and libjuice dropping links that still worked, which our engine now prevents ([Problems found](#problems-found), 2). With libjuice's own rule (`net_NativeNetConsent 0`), three games at 16 % froze 5.5 to 12.2 s a minute, about 6 s for each dropped link.
- **Through FAF's ICE adapter, loss slows the whole game rather than dropping links.**

  | Loss each way, every connection | FAF retail: stood still (ms a minute), beats a second, median order | Our engine + FAF's ICE adapter, without copies | With copies (the default) |
  |---|---|---|---|
  | 8 % | 22,410, 6.24, 1.4 s | 5,703, 9.02, 0.60 s | 572, 9.89, 0.55 s |
  | 12 % | 30,537, 4.90, 2.3 s | 13,560, 7.70, 0.76 s | 3,865, 9.33, 0.57 s |
  | 16 % | 36,415, 3.92, 3.3 s | 19,332, 6.75, 0.93 s | 10,492, 8.22, 0.77 s |
  | 20 % | 42,501, 2.91, 6.1 s | 24,061, 5.97, 1.2 s | 17,138, 7.11, 0.92 s |

  Our engine's sends freeze 43 to 75 % less than FAF retail at each step, and with a second copy of each data packet after losses 60 to 97 % less, and keep the game nearer real time. The figures are from the rerun without the lab's ARP holds. The first runs gave FAF retail within 1 % and our engine through the adapter without copies 1 % higher to 15 % lower (15 % at 16 % loss, where no repeat game measures the spread between games), while native ICE's fell by 80 to 100 %, so the fault was native ICE's.

  The adapter's own status (every 5 s) showed 0 to 12 drops of a peer connection a game in the first runs (0 to 252 of a game's samples with one down), and the game kept running through them. The time goes to packets waiting for their resends. A 5-second sample can miss a short drop: in the game with the 10 s cut it showed none for our engine. In both runs the first try of FAF retail at 20 % never reached its first beat; a second try played, and its figures are the ones above.

  In the second run one player gave up waiting for a message from its adapter while every link was up. In the first all four games loaded and every adapter link stayed up, but no beat came in 13 minutes, which is what a late CONNECT that ends a game connection during the load does (fixed below, after that run). Its logs have no connection lines to prove it.
- **The server held up under loss** with 463-1,443 ms a minute of gaps between real views from 2 to 20 % (5-56 ms a minute left with made-up beats) and kept 9.78-9.93 beats a second. Its buffer grows with loss, so the picture stands still less at 5 % than at 2 % while orders take longer (median 288 ms at 2 %, 592 ms at 20 %). The lab's ARP holds barely touched it. The rows from 8 % on, run again without them, moved by -6 to +43 % (one game each). Two more games at 16 % gave 527 and 711 ms a minute against 736 and the first run's 513, so that spread is one game against another.
- **Loss in runs turns it round.** Native ICE stood still 0 ms a minute up to 5 %, 3 at 8 % and 85 at 12 %, with no link lost. The server's real views paused 1.3-1.8 s a minute at every rate from 2 % on, from 5 % on two to four times as much as with the same loss spread out, and these gaps are long. With made-up beats 320-530 ms a minute is left, and its slowest orders took 0.5-1.2 s (99th percentile). A run of lost datagrams holds up every view behind it until the resend.

### Slow and busy lines

On player 1's connection only. `dsl`: 6 Mbit/s down, 768 kbit/s up, 300-400 ms of router buffer. `slow2m`: 2 Mbit/s down, 512 kbit/s up. `mobile`: 8 / 2 Mbit/s, 35 ms each way, 15 ms jitter, 0.5 % loss, 500 ms of buffer. `busyline`: 20 / 2 Mbit/s with 300 ms of buffer, and another device in the same home downloading and uploading as fast as the line allows. **With SQM** the router shares the line fairly between flows and keeps its queue short (fq_codel), as routers with smart queue management do; the other device still got 18.6 Mbit/s down and 1.43 Mbit/s up.

| Line | Client-server: player 1, median / 99 % (ms), stood still (with made-up beats) | Native ICE: player 1, median / 99 %, stood still |
|---|---|---|
| dsl | 188 / 247, 0 | 545 / 595, 0 |
| slow2m | 186 / 436, 0 | 534 / 595, 0 |
| mobile | 271 / 390, 527 (0) | 549 / 596, 0 |
| busyline | 689 / 856, 151 (22) | 554 / 595, 19 |
| busyline, router with SQM | 208 / 250, 22 (0) | 544 / 595, 0 |

- **Neither design needs much line for one player.** A 512 kbit/s upload carried both on player 1's connection (the bandwidth chart below shows what each sends; with 8 players a native ICE player sends 67 KB/s, more than such a line carries).
- **A busy line hurts the server player more.** The other device fills the router's buffer, and the views wait in it: the server player's median order took 689 ms, against 166 ms for the other players. Native ICE's 500 ms lead absorbed the same queue (554 ms, standing still 19 ms a minute). **A router with SQM removes it:** the server player's median went back to 208 ms.

### Events on one connection

Player 1's connection, typical otherwise.

| Event | Client-server: player 1 | Client-server: the others | Native ICE (everyone) | FAF retail's packets without the adapter's process (everyone) |
|---|---|---|---|---|
| 3 minutes of 100 ms more delay and 40 ms jitter | median 523 ms, stood still 638 ms a minute (61 with made-up beats) | 164 ms, 0 | 534-540 ms, 0 | 543-560 ms, 936-956 ms a minute |
| The connection cut for 3 s at 1:00, then for 10 s at 2:30 | 3 s: views up to 3.1 s late, then on; **10 s: lost for good** (the link gives up after 10 s of silence and the client doesn't come back) | 174 ms, 0 | everyone stood still 2.7-2.8 s, then 11.7 s; the game went on | the same: 2.9-3.4 s, then 11.7 s. Through FAF's real ICE adapter, FAF retail and our engine alike: everyone stood still 11.5-11.8 s at the 10 s cut, and the game went on (3.1 and 2.9 s a minute over the 5 minutes) |
| The home's public address changes (router restart, mobile handover) | **lost for good**: the game client has no reconnect | 176 ms, 14 ms a minute | ICE reconnected; everyone stood still about 11 s | the same, about 11 s |

- **An RTT episode stays with its player on the server** (523 ms median for that player for the 3 minutes) and **disappears into native ICE's 500 ms lead**.
- **A cut of 10 s or a changed address ends a server player's game.** The client's link counts the server as gone after 10 s without a datagram (`NetChannel` `timeoutUs`), and the game client connects to the server once and has no way back in (`ServerConnect`). The server keeps the seat for 60 s ("Seat 1001 lost the connection: 60 s to come back") and then takes it out ("didn't come back in time"). A 3 s cut cost the server player 3 s and nobody else anything. The native ICE links noticed the silence, ran ICE again and came back on the new address, at the cost of an 11 s freeze for all four players. Client-server needs a reconnect in the client before it can match that.

### Connecting

| | Client-server | Native ICE (both columns) |
|---|---|---|
| Games where every player connected | every one (205 test players, each joined once) | every one (72 games, 898 link ends) |
| Time to connect | each test player's handshake: median 0.3 s, 90 % 0.5 s, 99 % 1.3 s, worst 8.9 s | each link: median 1.03 s, 90 % 1.77 s, 99 % 6.82 s, worst 21.4 s |
| Links through the TURN relay | none needed: players connect out to the server | 94 of 886 link ends behind the ordinary home routers (11 %), every one of the 12 behind symmetric NAT |
| Second attempts | none | 9 of 898 link ends needed a second ICE attempt |

The run that never connected a server player (the first SQM run) was the lab's fault and is left out ([Method](#the-network)). Links that dropped mid-game are in [Problems found](#problems-found), 2.

### Distances, player counts, heavy orders and strict NAT

Jitter on every home connection (5 ms), 10 minutes a run (symmetric NAT 3 minutes). `equal25` is Test A's RTT 100 layout. `nearfar`: the players 40 ms apart (round trip), the server 120 ms from each. `spread`: the players 10, 25, 45 and 80 ms from the core each way, so 70-250 ms apart, and the server 5 ms from the core. `heavy`: every player gives the 99th-percentile orders of the schedule table, with one action of 4,065 messages. Symmetric NAT: every home router gives each destination its own port, so no direct link can form.

| Run | Client-server: median / 99 % order (ms), stood still (ms a minute; with made-up beats) | Native ICE: median / 99 %, stood still |
|---|---|---|
| RTT 100 with jitter, 4 players (Test A) | 266 / 328, 97 (0) | 544 / 596, 0 |
| 2 players | 264 / 329, 196 (0) | 554 / 595, 0 |
| 8 players (no AIs: a quiet game) | 262 / 317, 0 | 544 / 595, 0 |
| `nearfar` | 290 / 353, 67 (0) | 544 / 595, 0 |
| `spread` | 255 / 392, 39 (0) | 549 / 595, 0 |
| `heavy` orders | 273 / 711, 38 (0) | 545 / 595, 0 |
| symmetric NAT | 263 / 320, 9 (0) | 549 / 596, 0 |

- **Distance moves the server's figure and not native ICE's.** Players close together and far from the server (`nearfar`) still got their orders sooner on the server (290 against 544 ms). A round trip of 120 ms plus the server's beat and buffer stays under native ICE's 500 ms lead.
- **A flood of orders slows the server's slowest orders:** with the 4,065-message action the server's 99th percentile went from 328 to 711 ms; native ICE's stayed at 595, and at 596 with the adapter's traffic, which also stood still 0 ms a minute.
- **Strict NAT costs neither design anything here.** With symmetric NAT every native ICE link went through the TURN relay (each of the 12 link ends reported a path through the relay, `player-*.out`), and the game stood still 0 ms a minute. The server's players connect out to it, so NAT never matters to them.
- No native ICE link dropped and no player reported a desync in any of these runs (`desync-reports=0`).

### A 40-minute game

The 4v4 for 40 minutes with the busy orders (the 90th-percentile player), `typical` on every home connection.

| Design | Order to screen, median / 99 % / worst (ms) | Stood still (ms a minute) | Beats a second | Each player received / sent (KB/s, mean) |
|---|---|---|---|---|
| Client-server | 234 / 350 / 514 | 592 (5 with made-up beats) | 9.90 | 56.6 / 1.8 |
| Native ICE | 549 / 596 / 636 | 2 | 10.00 | about 17.2 / 17.2 |

The server played 40:00 of game time in 40:01 of real time (`server.out`). But **the gaps between its players' real views grew with the game**: 0.1-0.4 s in the first 5 minutes, 2.2-3.0 s in minutes 10-15 and 5.1-6.7 s in minutes 35-40 for each player. Over the same time a player's download grew from 10 KB/s on the wire in the first 5 minutes to 65 KB/s in minutes 15-20 and 101 KB/s in minutes 35-40 (the test player's rate lines). The 5-minute `typical` run (9.99 beats a second, 40 ms a minute) saw only the start of this. The gaps stayed short: with the client's made-up beats 5 ms a minute is left over the 40 minutes, so a player would mostly see predicted motion, not a still picture. Native ICE stood still 0.1-0.7 s in its first 5 minutes and almost nothing after, at any size of game.

### What each player sends and receives

![What a player sends and receives](../images/net-comparison/bandwidth.svg)

Round trip 100 ms with jitter, 10 minutes. A server player receives the views of the game and sends its orders, about 1 KB/s whatever the game. A native ICE player sends every beat to every other player and receives as much, so its traffic grows with the number of players: 5 KB/s with 2, 23 with 4 and 67 with 8, native ICE's repeats included. The server player's download grows with the game instead (20-24 KB/s in these 10-minute games, 101 KB/s in the last 5 minutes of the 40-minute game).

## What a player would notice

The tables above give each figure on its own: delay after a click, time stood still, pauses. The setups trade them against each other (client-server: a shorter delay and short gaps; lockstep: half a second of delay and no gaps until loss), so no one figure says which a player would prefer. Research on perceived quality combines such figures into one score. ITU-T G.1072 ([Opinion model predicting gaming quality of experience for cloud gaming services](https://www.itu.int/rec/T-REC-G.1072), 2020) is one such model, for cloud gaming. Its inputs are a video stream's settings (H.264 bitrate, resolution, frame rate) with network delay and loss. So its formulas don't fit a game whose picture stops when a beat is late; its approach does: impairments from what the player sees, combined into one score from 1 to 5.

What the score here takes from that research:

- **Stalls are counted, not only added up.** Several short stalls hurt more than one long stall of the same total, and quality falls roughly exponentially as impairments add up (the IQX hypothesis: Fiedler, Hoßfeld and Tran-Gia, "A generic quantitative relationship between quality of experience and quality of service", IEEE Network, 2010). Each stall of 150 ms or more costs a fixed part, and every second stood still a part for its length.
- **The worst minute weighs as much as all the others together.** People judge an experience by its worst moment and its end (the peak-end rule: Kahneman, Fredrickson, Schreiber and Redelmeier, "When more pain is preferred to less: adding a better end", Psychological Science, 1993).
- **A changing delay is shown apart from a steady one.** Each minute's median order delay is set against the mean of the three minutes before it; the largest change in a game is in the last column. The delay itself stays out of the score: players adapt to a steady delay, and how much it costs in this game is for a calibration with players to settle.

$$Q_m = 1 + 4\,e^{-(0.1\,n_m + 0.2\,t_m)}, \qquad Q = \tfrac{1}{2}\Bigl(\overline{Q_m} + \min_m Q_m\Bigr)$$

$n_m$ is the number of stalls of 150 ms or more in minute $m$, $t_m$ the seconds stood still in it (every gap past a beat's 100 ms, as in the tables above). A minute without a stall scores 5; ten stalls, or five seconds stood still, alone bring a minute to 2.5. **The weights 0.1 and 0.2 were not fitted to any player's rating**: the score ranks the setups by the ideas above, it is not an opinion score. Client-server's figures in brackets count only what is left after the client's two made-up beats (200 ms) cover the start of each gap, their best case ([Problems found](#problems-found), 5); the figures before the brackets count the real views. `tools/netcompare/quality.py` scores each player per wall-clock minute from 20 s on; "lowest player" is the worst of the four.

| Condition | Setup | Score, mean / lowest player | Stalls a minute | Worst minute stood still (s) | Order to screen, median (ms) | Minutes from / to (ms) | Largest change (ms) |
|---|---|---|---|---|---|---|---|
| RTT 100 ms, jitter | FAF retail | 5.00 / 5.00 | 0.0 | 0.0 | 548 | 501-578 | 60 |
| RTT 100 ms, jitter | Our engine + FAF's ICE adapter | 5.00 / 5.00 | 0.0 | 0.0 | 544 | 514-580 | 41 |
| RTT 100 ms, jitter | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 545 | 523-580 | 40 |
| RTT 100 ms, jitter | Client-server | 4.84 / 4.83 (5.00 / 5.00) | 0.0 (0.0) | 0.3 (0.0) | 268 | 236-314 | 43 |
| 1 % loss | FAF retail | 3.94 / 3.81 | 0.9 | 1.1 | 547 | 514-584 | 55 |
| 1 % loss | Our engine + FAF's ICE adapter | 4.90 / 4.72 | 0.0 | 0.2 | 545 | 513-584 | 35 |
| 1 % loss | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 549 | 506-585 | 59 |
| 1 % loss | Client-server | 3.58 / 3.32 (4.97 / 4.95) | 0.6 (0.0) | 2.5 (0.1) | 276 | 241-431 | 125 |
| 3 % loss | FAF retail | 1.38 / 1.36 | 11.1 | 6.4 | 594 | 529-753 | 132 |
| 3 % loss | Our engine + FAF's ICE adapter | 4.49 / 4.44 | 0.3 | 0.5 | 549 | 517-587 | 56 |
| 3 % loss | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 548 | 509-594 | 58 |
| 3 % loss | Client-server | 3.82 / 3.74 (4.99 / 4.97) | 0.5 (0.0) | 2.2 (0.1) | 361 | 256-426 | 103 |
| 5 % loss | FAF retail | 1.02 / 1.02 | 25.6 | 15.0 | 711 | 570-1208 | 501 |
| 5 % loss | Our engine + FAF's ICE adapter | 2.56 / 2.50 | 2.8 | 5.0 | 559 | 523-770 | 198 |
| 5 % loss | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 544 | 508-584 | 44 |
| 5 % loss | Client-server | 4.27 / 4.21 (4.98 / 4.97) | 0.3 (0.0) | 1.2 (0.1) | 391 | 358-516 | 125 |
| 8 % loss | FAF retail | 1.00 / 1.00 | 33.2 | 24.4 | 1134 | 753-2567 | 1466 |
| 8 % loss | Our engine + FAF's ICE adapter | 1.31 / 1.27 | 13.2 | 6.4 | 633 | 570-672 | 62 |
| 8 % loss | Native ICE | 2.23 / 2.21 | 1.0 | 12.4 | 570 | 514-2811 | 2245 |
| 8 % loss | Client-server | 4.56 / 4.28 (5.00 / 5.00) | 0.2 (0.0) | 0.6 (0.0) | 378 | 345-436 | 55 |
| 12 % loss | FAF retail | 1.00 / 1.00 | 33.9 | 32.7 | 2558 | 1771-3398 | 1136 |
| 12 % loss | Our engine + FAF's ICE adapter | 1.01 / 1.01 | 35.0 | 13.9 | 746 | 513-1214 | 492 |
| 12 % loss | Native ICE | 1.58 / 1.57 | 3.2 | 12.7 | 567 | 513-1020 | 459 |
| 12 % loss | Client-server | 3.78 / 3.54 (4.79 / 4.60) | 1.6 (0.2) | 1.2 (0.2) | 435 | 403-504 | 81 |
| 8 % loss in runs | Native ICE | 4.98 / 4.94 | 0.0 | 0.1 | 544 | 514-559 | 36 |
| 8 % loss in runs | Client-server | 2.69 / 2.30 (4.50 / 3.96) | 4.6 (0.5) | 2.9 (0.8) | 444 | 374-492 | 97 |
| `wifi` | FAF retail | 3.68 / 3.58 | 1.8 | 1.1 | 550 | 514-585 | 46 |
| `wifi` | Our engine + FAF's ICE adapter | 5.00 / 5.00 | 0.0 | 0.0 | 549 | 527-570 | 32 |
| `wifi` | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 554 | 526-583 | 33 |
| `wifi` | Client-server | 3.93 / 3.65 (4.69 / 4.54) | 1.3 (0.2) | 1.0 (0.4) | 199 | 180-272 | 76 |
| `bad` | FAF retail | 1.02 / 1.02 | 27.1 | 13.1 | 710 | 560-934 | 245 |
| `bad` | Our engine + FAF's ICE adapter | 1.26 / 1.24 | 13.3 | 7.1 | 616 | 540-706 | 95 |
| `bad` | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 546 | 528-569 | 27 |
| `bad` | Client-server | 4.14 / 3.90 (4.95 / 4.93) | 0.7 (0.0) | 1.2 (0.1) | 350 | 297-373 | 40 |
| `worst` | FAF retail | 1.00 / 1.00 | 44.3 | 30.0 | 1614 | 1231-2017 | 539 |
| `worst` | Our engine + FAF's ICE adapter | 1.00 / 1.00 | 59.8 | 25.5 | 1226 | 856-1678 | 557 |
| `worst` | Native ICE | 3.40 / 3.31 | 1.2 | 2.1 | 565 | 532-645 | 85 |
| `worst` | Client-server | 4.19 / 3.87 (4.98 / 4.97) | 0.8 (0.0) | 0.9 (0.1) | 527 | 439-641 | 126 |
| `worst` on one connection | FAF retail | 1.27 / 1.25 | 14.0 | 6.6 | 587 | 499-890 | 306 |
| `worst` on one connection | Our engine + FAF's ICE adapter | 2.80 / 2.65 | 3.1 | 2.3 | 566 | 523-598 | 59 |
| `worst` on one connection | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 554 | 529-595 | 39 |
| `worst` on one connection | Client-server | 4.73 / 3.93 (4.99 / 4.96) | 0.3 (0.0) | 0.9 (0.1) | 179 | 153-587 | 75 |
| RTT episode (3 minutes) | Native ICE | 5.00 / 5.00 | 0.0 | 0.0 | 543 | 531-570 | 24 |
| RTT episode (3 minutes) | Client-server | 4.62 / 3.47 (4.98 / 4.90) | 0.5 (0.0) | 1.4 (0.2) | 167 | 138-542 | 283 |
| busy line, router with SQM | Client-server | 4.98 / 4.95 (5.00 / 5.00) | 0.0 (0.0) | 0.1 (0.0) | 182 | 136-222 | 44 |
| busy line | Native ICE | 4.96 / 4.96 | 0.0 | 0.1 | 540 | 524-574 | 37 |
| busy line | Client-server | 4.84 / 4.36 (4.99 / 4.97) | 0.1 (0.0) | 0.5 (0.1) | 178 | 154-722 | 58 |
| 40-minute game, `typical` | Native ICE | 4.98 / 4.96 | 0.0 | 0.1 | 549 | 513-584 | 41 |
| 40-minute game, `typical` | Client-server | 3.97 / 3.76 (4.95 / 4.95) | 0.3 (0.0) | 1.8 (0.1) | 236 | 171-265 | 47 |

- **With a clean connection** all four setups score 4.8 to 5.0.
- **FAF retail falls first.** 3.94 at 1 % loss, 1.38 at 3 % (11 stalls a minute), about 1 from 5 % on and on `bad` and `worst`. Our engine through the same adapter holds 4.90 at 1 % and 4.49 at 3 %, then 2.56 at 5 % and about 1.3 on `bad` and at 8 %.
- **Native ICE scores 5.00 up to 5 % loss, on `bad`, with one `worst` connection, on the busy line and through the RTT episode**, and falls where its links drop: 3.40 on `worst` everywhere, 2.23 at 8 % and 1.58 at 12 %, where one minute stood still 12-13 s.
- **Client-server's real views score 3.6 to 4.6 under loss**, with 0.2 to 1.6 stalls a minute, and 4.5 to 5.0 with the made-up beats. It scores lower at 1 % loss (3.58) than at 8 % (4.56), because its view buffer grows with loss. Loss in runs is its weak spot: 2.69 on real views and 4.50 with made-up beats at 8 %, where native ICE scored 4.98. In the 40-minute game its real views scored 3.97 against native ICE's 4.98.
- **Steadiness.** As long as it doesn't freeze, lockstep's minute-to-minute delay moves by 24 to 60 ms. Client-server's follows the network: up to 283 ms during the RTT episode, 125 ms at 1 % and 5 % loss; on the busy line one player's minutes reached 722 ms while the others stayed near 160.

## The model against the lab

The model of [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md#the-model) predicts each lab game from its network: the delay of each home connection and the core, the lab's own jitter table, the loss and how it comes (one at a time or in runs), how many players, and whether datagrams may pass each other. `tools/netcompare/model_check.py` turns each game's `run.json` into the model's inputs, runs `scfa_netmodel predict` and sets the prediction against the game's summary; `tools/netcompare/model_charts.py` draws the two charts. The only figure taken from the lab is the server's time from a tick to its view (5.3 ms, from the clean 4-player game).

| Setup | Order on screen, median: games within 2 times | Median model / lab | Time frozen: games within 2 times | Median model / lab |
|---|---|---|---|---|
| FAF retail | 28 of 32 | 1.00 | 15 of 15 | 0.98 |
| Our engine + FAF's ICE adapter | 16 of 18 | 1.00 | 8 of 8 | 1.12 |
| Native ICE | 34 of 36 | 1.00 | 1 of 10 | 2.48 |
| Client-server | 42 of 42 | 0.98 | 2 of 14 | 0.43 |

Frozen time counts the games where the model or the lab reached 30 ms a minute; below that a game holds one short freeze or none.

Those games ran before the lab's ARP holds were found (see [The network](#the-network)); they touched native ICE only, so its row above mixes the lab's fault into the lab side. The 39 games run again without them (with two more client-server games at 16 % and two native ICE games at 20 % with the beat log), checked the same way with the link-drop costs measured in them (a consent drop 6.2 s, an echo drop 1.4 s) and the issue thread's run-ahead (below):

| Setup | Games | Order on screen, median, within 25 % | Frozen within 2 times | Lab / model, median |
|---|---|---|---|---|
| FAF retail | 4 | 4 of 4 | 4 of 4 | 1.05 |
| Our engine + FAF's ICE adapter | 10 | 10 of 10 | 10 of 10 | 1.10 |
| Native ICE | 17 | 17 of 17 | 10 of 14 | 0.86 |
| Client-server | 8 | 8 of 8 | 6 of 7 | 0.65 |

Native ICE's frozen time misses for two reasons.

Where links drop, a 3-minute game holds a few drops, so single games scatter around the model: with libjuice's own rule about 7 a game (5.5, 11.7 and 12.2 s a minute against 6.4), without `net_NativeNetAlive` 0 to 2. Where none dropped, at 16 and 20 % loss, the model now comes within 2 times of the lab in six of seven games: 30 ms a minute against 17-74 in four games at 16 % (the miss 74), 287 against 280-419 in three at 20 % (19 and 187 before the acknowledgements below; 37 and 310 before each link's own datagrams and the reordering reset, 38 and 349 before a spurious timeout loss stopped moving the reordering rules, below).

Three more games with the channels' counters on (8 December) froze 2.8 at 16 % and 447 and 633 at 20 %. With losses in runs (the `b8` and `b12` networks: 8 and 12 % on every home connection in runs of 4) it gives 6.3 and 80 ms a minute (9.1 and 87 before the timeout-loss rule below, 2.9 and 28 before each link's own datagrams). Three lab games each froze 0-4 ms a minute on `b8` (2.9, 4.0, 0.0) and 7-86 on `b12` (85, 6.9, 85.7). Drawn as one loss chain per link, as before, it gave 47 and 274 (below).

Two more `b12` games that logged every beat (`net_DebugLevel 2`) froze 534 and 406. In each, two players fell behind the beat clock 323 to 642 times, against 6 to 17 times a player in the three `b12` games without it, so the log most likely held those players up (the 20 % games with the same log fell behind 27 to 38 times a player, as without it). They are left out. The order on screen is right in every game.

Without the run-ahead the order on screen was right in 0 of 4 FAF retail games and 5 of 10 of our engine through the adapter (590-1,128 ms against 1,364-6,135 for FAF retail), and frozen time came out at 0.78 and 0.93 of the lab. Client-server's order on screen is right in all 8 games, and its frozen time within 2 times in 6 of 7 (2 before the two fixes to its channel rules below). The miss is one of the three 16 % games, 60 against 24 ms a minute, where the three froze 24 to 92.

**The same changes on games they were not made from.** The model's three changes since that table (the issue thread's run-ahead, the acknowledgements in native ICE's streams, the shared home lines) came from the 39 games above. On the 138 earlier games, checked the same way before and after them (after: with the fixes to the channel rules of 8 December below as well):

| Setup | Games | Order on screen within 25 %, before / after | Frozen within 2 times, before / after | Lab / model, before / after |
|---|---|---|---|---|
| FAF retail | 37 | 28 / 37 | 19 of 19 / 19 of 19 | 1.02 / 1.30 |
| Our engine + FAF's ICE adapter | 23 | 18 / 23 | 12 of 12 / 12 of 12 | 0.88 / 1.09 |
| Native ICE | 36 | 34 / 34 | 0 of 8 / 1 of 7 | 2.52 / 2.20 |
| Client-server | 42 | 39 / 42 | 2 of 14 / 11 of 13 | 2.36 / 1.00 |

The order on screen comes right in every adapter game; frozen time stays within 2 times in all of them, the model now a little low for FAF retail.

Native ICE's misses are the loss sweep run with the lab's ARP holds in it (above), whose freezes were mostly the lab's. Client-server's order on screen moved with the display's own delays and the client's immediate acknowledgements below (39 to 41 and then 42 of 42), and its frozen time moved with the two fixes to its channel rules and the views' growth below (10 of 13), none of the three changes touching it.

The immediate acknowledgements took frozen time to 8 of 13: the `bad` and `wifi` games, where the model was already low, came out lower (11 against 31 and 35 against 79 ms a minute), and the worst network came within 2 times (45 against 40).

The server's beat message in a datagram of its own and its ack-only datagrams (below) took it to 11 of 13, the model no longer low on the whole (median model / lab 1.00): `bad` 25 against 31, `wifi` 53 against 79 and 41 against 42. Two games at 16 % loss now come out high (81 against 35, 60 against 24), though the five lab games on that network froze 24, 35, 49, 91 and 92 ms a minute among themselves (mean 58) and the model gives 60-81 for them (mean 66, 1.15 times the lab's).

**Most of these games are not a test of the model.** The model's three changes for lockstep (below) were made while looking at the games run before them, so the agreement on those games is a fit, not a prediction. The last change to the model's predictions (each player paced on its own acknowledgements) was committed before 20 adapter games were played: the one-connection networks, the cut, heavy orders and the loss sweep from 8 %. 9 of them, and 2 repeats of the client-server `wifi` game, have the same connection in every home, as the model check needs. Of the other 11, 10 have one different home or an event, which the check doesn't model, and one is the FAF retail game at 20 % loss (below). On those 11 checked games:

- **Time frozen:** within 2 times in all 7 adapter games where either side reached 30 ms a minute (model / lab 0.97 to 1.37; FAF retail at 8, 12 and 16 % loss 27.1 / 22.4, 41.4 / 30.3 and 48.7 / 36.7 s a minute; our engine + FAF's ICE adapter at 8 to 20 % 7.0 / 5.9, 15.0 / 13.5, 22.1 / 22.8 and 27.8 / 24.8 s a minute). The client-server `wifi` repeats missed as the first `wifi` game did: 8-9 against 38-42 ms a minute; a game of 8 December on the same network comes within 2 times (below, Client-server without losses in runs).
- **Order on screen, median:** right with heavy orders (550 / 549-550 ms) and in the `wifi` repeats (217-218 / 209-219 ms), too low wherever the game fell behind the clock: FAF retail 590-852 against 1,109-3,840 ms at 8 to 16 % loss, our engine + FAF's ICE adapter 553-612 against 637-1,340 ms at 8 to 20 %. That model left out the issue thread's run-ahead during a freeze; with it these orders come out right (see below). The FAF retail game at 20 % loss, played on its second try, is not in the check.

The two charts show all 189 lab games against the model as it now stands: the 138 earlier games, the 39 above, and three native ICE and nine client-server games with the channels' counters on (8 December).

![Model against the lab: order on screen](../images/net-comparison/lab_model_order.svg)

![Model against the lab: time frozen](../images/net-comparison/lab_model_frozen.svg)

The client's display buffer agrees as well. How long a beat waits between its view arriving and being shown (`shown_s` less `arrived_s` in the beat logs, in beats) comes within 0.25 beats of the lab in 56 of 59 client-server games, from 1.0 beat on clean links to 2.5-3.8 at 12 to 20 % loss and 3.8-4.0 on the worst network with 25 ms to the server. The model held beats longer in the `wifi` games with no delay to the server (1.3-1.4 against 1.06-1.15) and with 120 ms of jitter (2.8 against 2.0) until its client acknowledged at once as the channel does (below): now 1.0-1.1 and 2.0.

What the lab taught the model:

- **Each beat waits for the acknowledgements too.** The bench's beat exchange alone predicted FAF retail at 95 ms a minute frozen on the 1 % loss network; the lab measured 394 to 648. The game runs a beat only once every player has confirmed to this player that it has everyone's beat (`CClientManagerImpl::EveryoneResponsiveSince`, `CClientBase::IsReadyForBeat`), a second trip with its own send delay and resends. A log of when each beat was issued and arrived (`net_DebugLevel 2`) showed the cause was not late beats: of 18,063 beat deliveries in one game only 6 came after 500 ms, yet the game froze 648 ms a minute. With that second trip in the model, FAF retail at 5 % loss is 13,230 against the lab's 12,710 ms a minute.
- **Each player waits for its own acknowledgements, not everyone's.** A player checks the acknowledgements it received itself. Taking the slowest player's view of every beat put our engine + FAF's ICE adapter at 3 to 5 times the lab (1,378 against 286 ms a minute at 3 % loss). Pacing each player on its own and averaging, as the lab does, gives 475.
- **On native ICE a lost acknowledgement holds the beat behind it.** Two 20 % games with the beat log (`net_DebugLevel 2`) put every one of their 94 short freezes (30-180 ms) on an acknowledgement, the last thing in, never a beat. Beats and acknowledgements took alike: median 72-76 ms, 99th percentile 243-253 ms.

  What gave it away was the shape: of every link's beats only 41-46 % came on their first datagram (38-65 ms) at 20 % loss and 61-65 % at 12 % (a game from before the fixed neighbour entries), where two lossy home connections leave 64 % and 77 % of datagrams through, and four leave 41 % and 60 %. The other players' acknowledgements ride in the same ordered stream, a little ahead of each beat, so a beat waits for any of them that is lost.

  They leave as the shipped connection sends everything it writes: a message waits up to 25 ms for others (`net_SendDelay`), and a beat leaves at once with whatever waits (`net_FlushBeats`), so only acknowledgements written earlier than that go in a datagram of their own. With them in the model, sent each on its own, it froze 564 ms a minute against the lab's 280-419; batched as the connection batches them, 310, and the slowest orders (99th percentile) 648 ms against 646-660. The model still has more beats 200-420 ms late than the lab (6.0 % against 2.8-3.0 % in the two games) and fewer 80-200 ms late (34 % against 39-40 %).
- **A run of losses lasts as long as the line takes to carry it.** In the lab a home line's loss runs (netem's Gilbert-Elliott model) count datagrams on that line, and a native ICE link sends 101-112 datagrams a second (the link counters, every sweep game from 8 to 20 % loss and on the bursty networks). So a line to three peers carries about 320 a second and a run of 4 lasts about 13 ms, less than the 30 ms before a beat's first copy.

  The model now steps each home line's loss once per datagram at that rate, one timeline per line and direction shared by every link through it, where losses come in runs (with single losses which datagram shares a line changes nothing). The model's own count of datagrams on a link, about 50 a second, made its runs twice as long. That gave 65 and 418 ms a minute frozen on `b8` and `b12` with shared lines at that rate, 2.9 and 28 at the measured one, against the lab's 0-4 and 7-86 (three games each).

  The single trips come out right with shared lines: 10.4 % of beats 80-200 ms late on `b8` and 0.52 % 200-420 ms (the lab: 13.0 and 0.34 %), 16.4 and 1.59 % on `b12` (22.9 and 1.35 %). Pacing the waits measured in the logged games through the game's rule gives their screens' frozen time (533 against 534, 372 against 406 ms a minute), so those games' waits were long; the same network without the log froze 7-86.
- **While a beat is late, the game keeps issuing beats.** The issue thread (`CSimDriver::ThreadRun`, 0x0073BDF0) issues beat $k$ when it falls due counted from the last beat run, and while that beat stands still it goes on issuing up to two seconds' worth of beats past it.

  An order joins the next beat to leave. So in a game that keeps freezing it lands up to 20 beats out. The lab's orders were on screen a median 6 beats after they were given in our engine at 8 % loss (9.89 beats a second, 92 ms a beat), 8 in FAF retail at 8 % (6.24, 170 ms) and 12 at 16 % (3.92, 275 ms).

  With that rule the model's median order for FAF retail at 8 to 20 % loss is 1,074-4,987 ms against the lab's 1,364-6,135 (it was 590-1,128), and the 99th percentile at 12 and 16 % 6,284 and 8,904 against 6,025 and 8,208. Beats issued during a freeze are on their way when it ends, so the model's frozen time came down too: FAF retail at 16 % 35.7 against the lab's 36.4 s a minute (48.7 before).
- **The server sends each player about 28 datagrams a second, not 45.** The check read the server's rate from its log and averaged the line for all players in with the per-player lines, 1.6 times too high (44.9 a second against 28.1 from the per-player lines in the `b12` client-server game; the server's own link counters read 27 to 29 a second). With more datagrams the model found a lost view sooner than the server could.
- **A resend waits for the timeout of the moment.** The channel holds every datagram in flight against the resend timeout as it is when it checks, and the first acknowledgement after a timeout ends its doubling (`NetChannel::DetectLoss`, `ProcessAcks`). The model fixed each datagram's timeout when it left, so a resend sent just after a timeout waited twice as long even after acknowledgements came back. At 16 % loss the lab's views came more than 300 ms late 1.0-1.7 % of the time in four games; the model said 3.6 % before and 1.8 % after. With it, client-server's frozen time came within 2 times in 8 of 13 earlier games (2 of 14 before; 11 of 13 with the server's beat and ack-only datagrams, below) and 6 of 7 of the 39 (2 before). On the bench's 10-minute runs at 10 % loss in runs of 3 the model gives 252 ms a minute against the bench's 356 (201 before), at 6 % 172 against 248 (186).
- **A native ICE link's datagrams are its own.** The model's link from one player to another also carried the sender's datagrams to its other peers, and the receiver acknowledged them, so the model found a lost beat sooner than a game channel can. Each game channel's counters (`net_GameChannelStatsSec`) read 18,400 to 19,700 datagrams a link in 3 minutes at 20 % loss (two games), the model 27,700 (now 13,200 of its own and 5,900 acknowledgements for the other way, 19,100 in all, as a connection's counter counts them). The links also put their reordering allowance back to its start 120 to 146 times (after 16 losses with none late, `ChannelConfig::reorderPersist`, in the lab's builds from 7 December), which the model had left out. With both, the model gives 349 ms a minute at 20 % loss against the lab's 280-633 in five games (136 with the reset alone, 310 with neither).
- **The channel measures its round trip from the newest datagram acknowledged.** The model held the round trip at twice the link's delay; the channel samples it from the newest datagram each acknowledgement names (`NetChannel::SampleRtt`), mostly a quick one on a link that reorders. On the worst network the lab server's counters read 195-210 ms where the delays give 250. The model now samples as the channel does and sits at 225 ms, with a resend timeout of 364 (453 before). Like the lab server it finds its losses by timeout and resends views that were only late (143 in 3 minutes, the lab 254, the model 24 before). Over the client-server games it fits as well as the fixed round trip did, 20 of 26 within 2 times either way.
- **The server's views grow through a game.** The players received 5 KB/s each in a game's second minute and 40-57 KB/s in its tenth (the probes' per-second counts in three 10-minute and four 40-minute client-server games), and in the 40-minute games settled at 50-80 KB/s. A view of more datagrams is more often hit by a loss. The model drew every view from the game's mean size; it now takes the game's mean size minute by minute (`viewlist`, from the probe logs) and replays them in turn. Client-server's frozen time comes within 2 times in 23 of 27 games (20 of 26 before): the `wifi` games with no delay to the server 22 and 24 against 42 and 38 ms a minute (18 and 17 before), the one on the newer client 25 against 29 (15); the other `wifi` games 100 and 115 against 123 and 84 (66, 91). The worst network rises with it: 104 against 40 in the old game (85), 83 against 75 in the new one (75).
- **The order on screen follows the display, not its formula.** The model put an order on screen after the display's depth from a formula over the views' lateness. In the lab's beat logs the client holds each beat 1.0 beat after its view arrives on a clean link and 2.5-3.8 at 12 to 20 % loss, and the client's display code over the model's views holds them the same (within 0.25 beats in 55 of 59 games, above). The formula said 4.4 beats at 12 % loss in runs of 4 (3.3 in the lab) and 2.1 at steady 12 % (2.5). The model now takes each beat's delay to the screen from the display code. The order's median comes within 25 % in 58 of 59 client-server games (55 before) and its 99th percentile in 50 (45). On the worst network it gives 537, 762 and 537 against the lab's 534, 755 and 541 ms (496, 667 and 491 before). The one left was 120 ms of jitter, 476 against 372 (the next point).
- **The client acknowledges at once a datagram out of turn.** With 120 ms of jitter on the home connection (netem's table: half the draws at its floor of 0 ms, one in 37 more than 300 ms late) the model put views more than 300 ms past their median 0.8-0.9 % of the time, the lab 0.06-0.14 % (the old game, and two new ones that log the server's send times and link counters).

  The lab server's round trip averaged 63.5 ms over each game (variance 16 ms), though the link's median round trip is 95 ms, so it resent a held-up view after about 150 ms and the copy came through. The channel acknowledges at once a datagram that isn't the one after the newest so far (`NetChannel::Receive`: a gap or a late one), otherwise after its ack delay of 10 ms. On a link that reorders, most acknowledgements go at once, and the first to reach the server come from the quick datagrams.

  The model's client waited the ack delay every time. With the channel's rule (and, as `NetChannel::AckDown` does, no round trip taken from a datagram already counted lost) the order's median comes out 376 against 372 ms in the old game and 370 and 369 against 377 and 370 in the new ones, views past 300 ms 0.05-0.06 %, and the display holds 2.0 beats as the lab's does. Over the 57 client-server games with an order the median's error falls from 4.4 to 3.5 % and the 99th percentile's from 13.0 to 11.9 %.

  Frozen time is no closer on the whole (mean |log2(model / lab)| 0.656 and 0.666 over 36 games). The worst network falls from 104 to 45 ms a minute against 40, and the `bad` and `wifi` games, already low, fall further (11 against 31, 35 against 79). Native ICE's links keep their acknowledgements for the next flush (`net_SendDelay`), as the lab's beat logs showed, so the rule is the client-server link's alone.
- **A late order goes again too.** The model sent an order up once and again only when it was lost. So with 120 ms of jitter its 99th percentile on screen took the link's whole tail: 782 ms, where four lab games gave 540, 594, 604 and 732. The server acknowledges the player's next datagram at once (it comes out of turn), and the player then counts the held-up order lost by its time rule, or at its timeout, and sends it again; the copy takes a trip of its own. With the channel's timers as the model's views had them on average (the link is the same both ways) it gives 580-583 ms in those games, 602 against 610 in the first game and 546 against 559 at 80 ms of jitter (636 before). The order's 99th percentile comes within 25 % in 51 of 59 client-server games (50), the medians and frozen time unchanged.
- **A spurious loss found by the timeout moves neither reordering rule.** The channel lengthens its time rule only for a spurious loss its time rule found, and raises its reordering allowance only for one found by distance (`NetChannel::AckDown`). The model counted a loss found by the resend timeout as found by time. So on a link that reorders its time rule climbed to 15-16 eighths of the round trip, past the timeout, and the model found nearly every loss by timeout and copied it (the server's timeout copies).

  The bench, which can now write each view's arrival and its server channel's counters every 10 ms (`arrivalsout=`, `chanlog=`), showed it. On its bad network with reordering the channel's time rule stayed at 11-12 eighths and its very late views (more than 500 ms past the quickest) came 0.61 times a minute, the model's 0.28. With the copies off the figures are 1.01 and 0.75.

  With the channel's rule the model's time rule settles at 13 eighths and its very late views come 0.52 times a minute. Over the 36 client-server lab games with frozen time the model's distance from the lab falls (mean |log2(model / lab)| 0.666 to 0.620), and native ICE at 20 % loss gives 287 ms a minute against the lab's 280-633 (344 before).
- **The server sends each player a beat message of its own every tick.** Besides the view, the server sends an unreliable beat message every tick (`ESeatMessage::Beat`), in a datagram of its own after the view, and the player acknowledges it. The server's link lines now count a link's datagrams by kind (`--link-stats`): in two 5-minute games the server sent each player about 8,900, of them 5,000 with reliable data, 2,900 with the beat alone, 950 acknowledgements only and 13 keepalives.

  The model spread the link's other datagrams evenly over the run, so some went halfway between ticks and showed the server a lost view sooner than the next tick's beat can; the bench's server sent no beat at all. On the lab's `bad` home connection (3 bench runs of 10 minutes) the beat cuts the bench's runs of views more than 200 ms late from 5.95 to 4.47 a minute and its frozen time from 83 to 9 ms a minute. The lab game 5.61 and 7 and 14 for two players.

  The lab's late views fall on one player at a time (on 2,952 beats of each `bad` game, 136 and 144 beats with one player late, 1 with two, as many as independent players give), so no stall of the server's adds to them. What the measured rate holds beyond the views and the beats is resends, which the model makes itself, and ack-only datagrams (3.15 a second a player in the lab), which the player doesn't acknowledge. The model filled it with datagrams the player acknowledged, which found losses sooner still.

  With the beat and the ack-only datagrams, on the lab's `wifi` connection the model gives 1.20 late runs and 34 ms a minute frozen where the bench's real channel gives 1.38 and 47 (the filler: 0.96 and 24), on `bad` 5.44 and 11 against 4.47 and 9. Over the 36 client-server lab games with frozen time the model's distance from the lab falls again (mean |log2(model / lab)| 0.620 to 0.553); the other setups do not change.
- **One simulated hour is not enough for client-server.** Which datagrams are lost decides the few freezes in an hour of views: five seeds give 44-81 ms a minute for one 16 % game, 77-120 for a wifi game, 191-286 for the worst network. The model now averages five hours with different seeds (`NETMODEL_SEEDS`); a single hour had made one variant look 4 games worse than another that it equals.
- **The lab counts per minute of wall-clock time.** Freezes lengthen the minute they are counted in, so the model's lockstep figure, counted per minute of beats, is converted: $s / (1 + s / 60{,}000)$.
- **FAF's ICE adapter itself adds little.** The same games through the real adapter and with the shipped packets sent straight over the native links froze alike: 604 and 616 ms a minute at 1 % loss, 5,242 and 5,011 at 3 %, 12,710 and 13,060 at 5 %, 12,184 and 10,670 on the bad network. What decides FAF retail's freezes is the shipped packets' resend timing, which the model has, not the adapter's process.

- **The server's view of every 70th beat leaves late.** The sim's full Lua collection runs before the views are taken (Problem 6). The model now delays that beat's view, and the next one's, by what one 20-minute game measured for each 5 minutes of play. For a second game of the same kind it predicted 84 gaps over 200 ms between views, against 113-124 measured per player; without the delay it predicted 10. The rest of the difference is not explained yet: a random length for each collection made the prediction lower, not higher.

Where the model still misses, and what is known:

- **Native ICE links that libjuice ends.** The model counts a run of six unanswered consent checks (or nine lost echoes without `net_NativeNetAlive`) as a dropped link and charges the time the lab measured for one. Without the lab's ARP holds it is near on average and wrong per game: at 16 % loss with libjuice's own rule it says 6.4 s a minute against 9.8 (three games), with the change 0.02 against 0.02, without `net_NativeNetAlive` 0.5 against 0.5. Under 12 % loss in runs of 4 it says 0.22 s a minute where the lab stood still 0.09 s with no link dropped. The first lab games, which froze ten times what this term expects, had the lab's ARP holds in them.
- **Native ICE on the worst network** (150 ms each way ± 50, about 10 % loss per link, no link dropped): the model gives 612 ms a minute, the lab 1,817. The lab's delay table, mostly small with now and then a large delay, decides it: without that table the model gives 220. How often one of those large delays holds a beat up is what the model gets wrong; a game with the arrival log would measure it.
- **Client-server without losses in runs.** With the fixes above the model comes within 2 times under loss in runs (0.76 to 1.71 of the lab in six games at 2 to 12 % in runs) and under steady loss in most games. It missed on wifi with no delay to the server (17-18 against 38-42 ms a minute in two games before the views' growth above, 22-24 with it; 16 to 29 % of the lab's freezes there fall on the server's collection, below), the worst network (104 against 40 with the views' growth, 85 before; 45 with the client's immediate acknowledgements above) and a 150 ms round trip without loss (0 against 51; the same game on a server built on 8 December froze 0 ms a minute, its collections' views leaving 54 ms late in the first minute and 97 in the tenth, where the older server's left the players' views 320-500 ms apart around its late collections).

  Those games ran on builds from before 7 December. The same two conditions on the build of 8 December (one game each, the players still the test player, which reads its link on one thread as before) come within 2 times: wifi 25 against 29 ms a minute over 10 minutes, the worst network 83 against 75 over 5 (15 and 75 with one mean view size). The order on screen came at 232 against 204 and 537 against 541 ms. One game a condition does not tell the build from chance: five games of one 16 % network froze 24 to 92 ms a minute.

  Three games of 8 December with 25 ms each way to the server, which log the server's send time and link counters, come within 2 times: wifi 100 against 123 and 115 against 84, the worst network 209 against 145 (66, 91 and 204 with one mean view size; 80, 79 and 161 with the client's immediate acknowledgements).

  On the worst network the lab server's reordering allowance rose to 38-55 datagrams in the first seconds and never went back. So it found its losses by timeout and resent many views that were only late (254 such in 3 minutes on one link, the model 24). With the fixed round trip the model's views came more than 300 ms late 9.0 % of the time, the lab's 6.2 %. Measuring the round trip as the channel does (below) brings its resends close to the lab's, and the worst network still comes out high.

  With 120 ms of jitter it froze 35 against the lab's 5 while the server's own line was drawn with the home connection's jitter. The lab jitters the home connection alone, where netem's floor at 0 ms cuts more of the draws, and with that (`fixed` in the model's link, the server's line) it gives 9. Its order on screen was late there, 476 against 372 ms (496 with the depth formula), until the client acknowledged at once (above): 376. Four games of 8 December on the current build with no delay to the server, which log the server's send times and link counters, show the `bad` and `wifi` misses are not the older builds': `bad` 5.0 and 7.5 against 14.3 and 17.1 ms a minute, `wifi` 23 and 27 against 43 and 65. In the `bad` games 45 of 47 and 45 of 48 freezes come from views the network held up, not from the server sending late, and the lab's views come more than 200 ms past their median 0.61-0.68 % of the time, the model's 0.30-0.35 %. The lab server's round trip over each game (62.6-62.8 ms, variance 17) is the model's, and replaying the server's collections gives 7.2 and 3.4.

  The bench reproduces the size of the gap only with reordering, and most of that was the model's time rule (above). The lab's `bad` games barely moved with it (6.0 and 8.4), and the lab server's time rule really was at its maximum (16 eighths, netem's delay table reorders more than the bench's even spread). Neither the lab server's large allowance (37-48 datagrams; the model started there gives the same) nor the test player's gaps between reading its link (12-13 ms a game) explains the rest. Open.

  The last is the server's full Lua collection (every 70th beat, above). In that game all 66 freezes end within four beats of one, and from minute 8 the collection's view left 160-230 ms late with the next two or three late as well, so the client skipped them.

  Replaying each game's own collections, measured from its beat logs (`model_check.py --server-gc`), gave 32 there (one simulated hour, before the round-trip change below) and 29 against 31 on the bad network. But raises the games with loss 1.3 to 1.6 times, where the lab's freezes fall on a collection no more often than chance (5-14 % of them, against 7 % of beats), so it stays off by default.

  With the server's beat message in the model (above) all four games of 8 December come within 2 times, `bad` 12 and 13 against 14 and 17 ms a minute, `wifi` 41 and 35 against 43 and 65, and so do the older `wifi` games.

## Problems found

1. **A 10-second cut or a changed address ends a server player's game.** The client's link counts the server as gone after 10 s without a datagram, and the game client connects to the server once (`ServerConnect`). So a player whose line drops for 10 s, or whose home gets a new public address mid-game (a router restart, a mobile handover), is out for the rest of the game. The server keeps the seat for 60 s; nothing comes back.

   The client's link can start over (`CClientLink::Reconnect`), but only the test player calls it. Native ICE came through both: the 10 s cut froze every player for 11.7 s, and after the address change the links ran ICE again and came back on the new address, with an 11 s freeze for every player. Client-server needs the client to reconnect on its own before it holds up as well here.

   **Fixed:** the client now starts a new session by itself for up to 60 s after its link is lost (`net_ServerReconnect`), holding the player's orders meanwhile. And while its link has been silent for 2 s it asks the server for a handshake cookie, so an answer while the game data stays silent shows the address changed. In the lab the player was back 0.7 s after the 10 s cut's timeout and 2.7 s after an address change, and played to the end; orders afterwards showed in 0.222 s at the median (0.240 s before the cut). Orders given during the cut itself are lost with the old session.
2. **Native ICE links dropped under heavy loss.** libjuice keeps a link only while the other side answers its consent checks (RFC 7675: one check every 4-6 s; the link is given up after 30 s without an answer). A check and its answer cross four lossy home connections, so at 16 % loss each way on every connection about half of them go unanswered (`1 - 0.84⁴`), and six in a row come often enough to matter. The link then runs ICE again, and every player waits for it.

   **Fixed for our engine:** a local libjuice change lets the other side's own consent checks, which carry the same session credentials, keep the link alive too. So a working link is given up only when the checks of both sides fail for 30 s (`net_NativeNetConsent`, on by default).

   At 16 % loss and 5 ms jitter on every home connection, three games each: with libjuice's own rule, 25 "Lost connectivity" lines in the players' logs, 21 link drops of 5.5 s on average and 9.8 s a minute frozen (5.5 to 12.2 s). With the change there was no dropped link, and 0.02 s a minute frozen. The first runs of this problem showed drops from 8 % on and up to 30 s a minute frozen. Most of that was the lab (see [The network](#the-network)), and run again without it native ICE stood still 0 ms a minute up to 12 %. Two more causes showed at 16 %:
   - **Our link's echo check.** The side that offered the link sends an echo every second and drops the link after 10 s without an answer, as FAF's Java ICE adapter does. At 16 % loss an echo round trip fails about half the time, so nine in a row come about once in 1,000 seconds per link. **Fixed:** any datagram from the other player now counts as an answer (`net_NativeNetAlive`, on by default). Three games each at 16 %: off, 3 drops in 9 minutes (0.33 a minute; the model says 0.36), 1.4 s frozen each, 0.02 to 1.3 s a minute; on, no drop and 0.02-0.03 s a minute.
   - **A late CONNECT ended a connection that was up.** Both players connect to each other, and the one still connecting sends its CONNECT again every second. When the other side's ANSWER comes just after one of these, its first data follows a few ms behind that CONNECT, and jitter can deliver the data first. The other side then comes up on the data, and the late CONNECT ends that connection, as in the shipped game; while the map loads nothing accepts the new one, and one game of ten never started. **Fixed:** each connection gets a random handshake nonce, and a connection that is up ignores a late CONNECT with the nonce it already has (`net_LateConnectGuard`, on by default; a shipped peer's CONNECT carries no nonce and is handled as shipped). A unit test holds one CONNECT back until both sides are up: the connection ended with the guard off and stayed up with it on.
   - **What looked like a third cause was the lab.** One direction of a link sometimes received nothing for 2 to 7 s while its sender kept sending about 100 datagrams a second, and every player stood still for as long. Captures on each player's and each router's interface showed the sender's router holding that one destination's datagrams and then sending about a hundred at once, with the same ports before and after: Linux waiting for ARP, which the lab's lossy lines lost. With fixed neighbour entries the same five games at 16 % froze 0.06 s a minute instead of 2.1, and no flow went silent.
3. **FAF retail gives way to loss.** The shipped game through FAF's ICE adapter stood still 5.2 s a minute at 3 % loss and 12.7 s at 5 % on every connection (Test A), 12.2 s at `bad` and 28.2 s at `worst` (Test B). One `worst` connection made all four players stand still 5.6 s a minute. Our engine through the same adapter cut that to 0.3, 2.0, 6.2 and 24.2 s and 1.8 s; native ICE stood still 0 ms a minute in all of these but `worst` on every connection (1.8 s).

   Two causes, both in the model: a lost packet waits at least 100 ms (our engine: about a round trip) before its resend, and each beat waits for every player's acknowledgement as well as its beat, so a loss on either trip freezes everyone. **Fixed for our engine through the adapter:** while a connection has resent something in the last 10 s, each new data packet goes a second time 20 ms after the first (`net_DuplicateGapMs`, on by default).

   The copy has the first one's sequence number and answers nothing, so a player on any build drops it as a repeat, and a lost packet comes back after 20 ms instead of after the resend timer. The model, run before any game, said 2.25 s a minute frozen without copies and 0.12 s with them at 5 % loss, and 4.95 and 0.35 s on `bad` (30 ms). The lab, through FAF's ICE adapter 3.3.16: 1.79 and 0.065 s at 5 %, 6.2 and 0.55 s on `bad` (three games each). The players sent about 80 % more packets and 76 % more bytes: 11 KB/s each instead of 6.4.
4. **A busy line hurts a server player.** With another device filling the router's buffer, the server player's median order took 689 ms (the others 166 ms): the views wait in the router's queue. Native ICE's lead absorbed the same queue. A router with smart queue management (fq_codel) brought the server player back to 208 ms. The game can't empty a queue someone else fills, but it now says so: when the round trip stays 100 ms or more over its lowest for 5 s, the network panel shows the wait and that a router with SQM removes it. Replayed over every player of every lab server game, that rule marks only the busy line (from 15 s on) and a 3-minute round-trip episode.
5. **The server's real views pause a little everywhere.** Gaps between real views added up to 0-196 ms a minute on clean or near-clean connections, up to 1.4 s a minute at 1-2 % loss and 1.3-1.8 s with loss in runs. The longest single gap was 1.12 s (8 % loss in runs) and 0.53 s with spread-out loss. The buffer grows under loss, which trades pauses for latency (more loss, fewer pauses, slower orders). The client's two made-up beats cover nearly all of it (under 80 ms a minute left everywhere but loss in runs, 320-530, and cut lines). How those made-up beats look on a real screen, where units move on a guess and are corrected when the view comes, was not checked.
6. **The server's real views pause more as a game grows.** In the 40-minute game on `typical` connections the gaps added up to 0.1-0.4 s in the first 5 minutes and 5.1-6.7 s in the last 5 (5 ms a minute left with made-up beats over the whole game), while a player's download grew from 10 to 101 KB/s and the server kept real time. Native ICE stood still almost nothing after its first 5 minutes.

   The server's own processor was not the cause: a beat took 45 ms at the median and 64 ms at most of its 100 ms (the server's status lines). Why the stalls follow the size of the views was not measured further; more datagrams per view, each one a chance for a loss to hold the view up, is the likely reason.

   **Found and partly fixed since:** two causes. (a) The game client and the test player read the link on the thread that also decodes views. So as views grew their acknowledgements went late and the server resent datagrams that had arrived. In a 40-minute game the test player's longest wait between reads grew from 15 ms to 60-80 ms, and the server counted 2,638-3,259 datagrams lost per player (about 2 % of those sent on a 0.5 % loss line) with 2,019-2,525 resend timeouts.

   With the link read on a thread of its own (`net_ServerLinkThread`, on by default) the same game had 1,048-1,147 losses and about 600 timeouts, and gaps over 200 ms between views as they arrived stayed at 66-88 per 10 minutes from minute 10 to minute 40. (b) A loss that turned out not to be one raised the channel's allowance for reordering, and nothing lowered it: the first whole view's burst raised it to its most within 19 s. It now goes back after 16 losses with none of them spurious, as TCP does (RFC 8985); with the link thread that cut the long gaps a little further, to 207-216 a player. (c) Every 70th beat's view left the server late.

   The sim runs Lua's full garbage collection every 70 ticks, as the shipped game does, at the end of the beat and before the server takes that beat's views. In a 20-minute game the view of that beat left the server a median 116 ms after its beat, 110 ms of it before the sim had finished the beat (other beats: 9 ms). The delay grew from about 55 ms in the first minutes to about 110 ms from minute 8, and those views made 91 of player 1's 113 gaps over 200 ms between views.

   The display, with its default buffer, never paused more than 150 ms over them but skipped about a third of those frames. The collection stays where the shipped game has it; the server's sim worker threads now share its work (two by default, as many as the server's processors less two allow; same results).

   On 4 processors, in 15-minute games, that beat's view left a median 95 ms late with no workers and 64 ms with two, and a player's gaps over 200 ms fell from 56-68 to 11-25 (5-7 in the last 5 minutes, against 37-41; one game each). A server held to 2 processors gets no workers: there they only slowed the collection down.

   Two cautions about the figures above. The test player stamps a view when its own loop takes it, after it has decoded the ones before, so they include its decoding time, which grows with the game (the earlier check with one processor per test player kept that on one thread too). And the lab delays each datagram on its own, so a view of many datagrams waits for its slowest one more often than on most real paths.

## Not done

- **Every condition through FAF's ICE adapter.** The two adapter setups ran Test A, the Test B networks on every connection and on one, the loss sweep from 8 %, heavy orders and the connection cuts, one game each (the first FAF retail game at 20 % loss never started and was played again). The address change, the 3-minute delay spike, the slow, busy and mobile lines, 2 and 8 players and the 40-minute game ran with FAF retail's packets sent straight over the native links instead, or not at all for the adapter setups. The address change is where the adapter's own reconnect (ice4j running ICE again) would differ from libjuice's, and it was not run through the adapter.
- **FAF's ICE adapter on the real internet and against FAF's own servers.** The adapter ran here as it ships, with the lab's STUN/TURN server in place of FAF's and without FAF's client around it. Its handling of a player who leaves, and its keepalives over hours, were not tested. Where native ICE links dropped under heavy loss ([Problems found](#problems-found), 2), that is libjuice's consent check, so it describes the native links, not the adapter.
- **The real internet.** Every figure here is from the lab. [SERVER_NETWORK_MEASUREMENTS.md](SERVER_NETWORK_MEASUREMENTS.md) has server games over one real internet path; native ICE games over the real internet were not measured the same way.
- **Real game clients.** Neither the test player nor the native ICE player draws; a Windows client's frame time comes on top of both designs' figures alike. The end points differ slightly: the server figure goes through the client's display model, which takes beats on 60 fps frames, and the native ICE figure ends when the beat reaches the session, without that rounding (up to 17 ms).
- **A real client's clock.** The native ICE player takes one beat every 100 ms and does not make up a late one (`--pace 100`), and kept 9.99-10.00 beats a second wherever the network allowed. A real client with the default clock ran 103.9 ms a beat in an idle 2-player game (issue #287), which would add about 20 ms to native ICE's figures here (5 beats of `net_Lag` in about 520 ms) and run the game about 4 % slow.
- **Repeats of each run.** Each condition was played once (seed 1). Three conditions ran twice. 5 % loss with RTT 100 in Test A (10 minutes) and in the loss sweep (3 minutes): the server's median order 392 and 377 ms and its gaps 500 and 476 ms a minute, native ICE's median 545 and 549 ms and 0 both times. The server at 1 % and 3 % loss again with another order schedule (seed 2): median 285 against 283 ms and 365 against 362 ms, gaps 1,134 against 1,233 and 755 against 834 ms a minute (7-9 against 8-11 with made-up beats). Run-to-run spread beyond that was not measured.
- **Rejoining.** Native ICE's rejoin (`net_RejoinAccept`) is off by default and was off here; client-server's player has no reconnect (problem 1).
- **Uneven delay each way** and **router rules by port or a priority mark (DSCP)**: the runs cover equal delay each way and a router that shares its queue fairly (SQM), not these. (Orders inside bursts are measured: Test A's table of orders inside bursts against the rest.)
- **A score fitted to players.** The score under [What a player would notice](#what-a-player-would-notice) uses weights nobody fitted. Fitting them needs ratings from real players: a 1-5 rating after each game from a group of testers, paired with that game's network log, would be enough for its few weights. Players who leave a game during network trouble, which FAF's replays and logs already hold, would be the strongest signal; neither was collected.
- **The same buffering on both sides.** Client-server's view buffer (about 100 ms, growing with late views) and lockstep's `net_Lag` (500 ms) were each run at their defaults. A server client with a larger view buffer, or lockstep with a smaller `net_Lag`, was not run against the other.
- **Long games under loss.** The 40-minute game ran on `typical` connections only. Loss, `wifi` and `bad` ran 3 to 10 minutes, while real games run 20 to 40 minutes (issue #529), and the server's real views paused more as the game grew ([Problems found](#problems-found), 6). A full-length game under loss, and an 8-player game with AIs so its views are busy, were not run.
- **What the player feels on the real client.** Click to visible change on the Windows client in each mode (input handling, frame time, the view buffer on real frames) was not measured, nor the view buffer's depth over time. The buffer grows at once when views come late, up to `net_ClientInterpMaxTicks` (10 beats, 1 s), and shrinks one beat per 10 s. So after a jitter spike a server player can play with more delay for a while. The order delay after an RTT episode or a spike ends is in the RTT episode row (largest change 283 ms), but the depth itself was not logged.
- **A distant relay.** The lab's TURN server sits at the core with no delay of its own, so a relayed link took no detour; a real relay adds path length, most in layouts like `nearfar` and `spread`.
- **The real client after a cut.** That a server player stays out after a 10 s cut or an address change was run with the test player and read from the game client's code (it builds the same link with the same 10 s limit and never calls `Reconnect`). The game client itself was not run through a cut.
- **Slow lines on every connection.** The slow, mobile and busy lines ran on player 1's connection only, and the bench's 256 kbit/s uplink not at all. With every player on a slow uplink, native ICE's upload, which grows with the player count, would meet the limit first.
- **Other work on the machine.** Each run's container was pinned to its own processors, but other containers on the same machine (up to 18 processors' worth, not pinned) could use the same ones. Only the RTT 0 server run is known to have overlapped another job, and it was repeated.
- **Separate machines.** Every place in the lab ran on one machine, each process pinned to its own processors ([The machine](#the-machine)); the RTT 0 rows show what the machine adds (native ICE 0 ms a minute standing still, the server 51).
- **More player counts under bad conditions.** Test A ran with 4 measured players; 2 and 8 players ran once each, with jitter only, and the 8-player match has no AIs, so its server game is quiet. A busy 8-player server game on a 2 Mbit/s line was not run.

## Method

Both designs ran in the same lab, one game at a time, with the same match, the same orders and the same networks. Each was measured at the same two points: when a player gave an order, and when the beat holding it reached that player's screen.

### The network

The lab is a small simulated internet on one server (`tools/netcompare/lab.py`). Every box below is a Linux network namespace, not a real machine: each player's game sits in a simulated home behind a simulated home router, and the server and a STUN/TURN relay sit on the simulated internet.

![The lab's simulated network, and how each design connects its players](../images/net-comparison/lab_network.svg)

- **Every simulated home has its own router** that translates addresses (NAT) and drops unasked-for traffic, as a real home router does, so native ICE's links have to cross NAT as players' links do. Native ICE players find each other through ICE (libjuice, the native links), with a STUN and TURN server on the internet side; a link that can't go direct goes through the relay. With `--nat symmetric` every router gives each destination its own port, as mobile and carrier-grade NAT do, so direct links fail. Server players connect out to the server's address.
- **Distances.** A layout gives each place a one-way delay to the internet's core. In the `equal` layouts every place, the server included, is the same distance away, so both designs see the same round trip: two players are as far apart as a player and the server. `nearfar` puts the players 40 ms apart and 120 ms from the server; `spread` puts them 40 to 180 ms apart and the server in the middle.
- **Conditions are set on the home connection**, both ways: delay, jitter (netem's paretonormal: mostly small, now and then large), loss (independent, or in runs: a Gilbert-Elliott model), a bandwidth with the router's buffer (tbf), and on one line another device downloading and uploading as fast as it can (iperf3). A router with smart queue management shapes its own line with fq_codel, and that line's delay, jitter and loss then sit one hop further, in a bridge standing for the modem. On Linux 6.1, fq_codel below netem stops the line for good the first time fq_codel drops a datagram. The server's data-centre link has only its delay. So a native ICE link crosses two home connections, the server path one: that is where the two designs differ in reality too.
- **The routers, the server and the relay keep fixed neighbour entries.** They share one simulated segment, and its lines lose datagrams. Until 2026-12-07 they found each other's hardware addresses with ARP over those lines; when a refresh failed, Linux held every datagram for that one destination for seconds and dropped most of them. One flow then went silent for 2 to 7 s while every other flow went on, which no home router does (its only neighbour is its provider's gateway, over no lossy line). At 16 % loss that alone froze native ICE 2.1 s a minute; with fixed entries the same five games froze 0.06 s. Rows measured both ways say which they are; `--arp` restores the old behaviour.
- **Timed events** on one player's connection, timed from when the lab started the players. Play began about 4 s after that in client-server and about 22 s after in native ICE (its links and loading). So an event at 60 s fell about 56 s into a server game and 38 s into a native ICE game: outages of 3 and 10 s, a 3-minute stretch of 100 ms more delay with 40 ms jitter (an RTT episode, as one flow had in the internet runs of [SERVER_NETWORK_MEASUREMENTS.md](SERVER_NETWORK_MEASUREMENTS.md)), and a change of the home's public address.

### The game and the players

The match files (`tools/netcompare/matches.py`) are Seton's Clutch with 2, 4 or 8 measured players and AIs in the other spots, seed 5151, sandbox victory so the game runs its whole length; the 4-player one is the 4v4 of the server's earlier runs. Each measured player is:

- **Client-server:** `server --match` on the server's address and one test player (`scfa_server_probe`) per seat in that player's home. The test player decodes every view as a client does and checks it against the server's checksums.
- **Native ICE:** one `headless --live-match` per seat in that player's home. It builds the launch from the same match file as every player of a lobby does (`BuildLaunchInfo`), links every other player over the native links, and plays from beat 1 at the game's own pace (`--pace 100`, one beat per 100 ms as a live session takes them). The links carry native ICE's own network code (`net_GameChannel`, on by default).
- **FAF retail and our engine + FAF's ICE adapter:** in each player's home, FAF's ICE adapter as released (`faf-ice-adapter-3.3.16.jar`, unchanged), started as FAF's client starts it (`IceAdapterImpl.buildCommand`: the same Java options, `--id`, `--game-id`, `--login`, `--rpc-port` and `--gpgnet-port`) with three differences: no `--access-token` or `--icebreaker-base-url`, because the lab hands the adapter its STUN/TURN server with `setIceServers`, as FAF's client does, instead of from FAF's servers; `--lobby-port` set, so the firewall counters can name the game's port; and a telemetry address that refuses at once, as the lab has no internet) and one `headless` that talks to it as the shipped game does (GPGNet: lobby, join, connect, launch, `--live-gpgnet`).

  The part of FAF's client and server that the adapter needs (its JSON-RPC calls, the ICE messages between players) is `tools/netcompare/adapter_client.py`, with the lab's STUN/TURN server. The game's datagrams went through the adapter: in the 10-minute game at round trip 100 ms, player 1's firewall counters show 55,913 datagrams from the game to the adapter and none from the game's own port to the internet (`adapter-net-1-end.txt` in the run's folder).

  FAF retail uses the shipped send settings (`net_FlushBeats=0`, `net_FastRetransmit=0`, `net_MaxSendRate=2048`, `net_MaxBacklog=2048`); our engine + FAF's ICE adapter its defaults.

  **Which adapter version.** FAF's client downloads the newest adapter release when it needs one (it asks GitHub for the latest release of FAForever/java-ice-adapter). The games above ran 3.3.16; while they ran, 3.4.1 came out (5 December 2026), and its 3.4.0 changed how game data is sent. Ten of the games were played again with 3.4.1, the same way (frozen ms a minute, median / 99th percentile order to screen in ms, beats a second):

  | Game | 3.3.16 | 3.4.1 |
  |---|---|---|
  | RTT 50, FAF retail | 0, 550 / 595, 10.00 | 0, 550 / 595, 10.00 |
  | RTT 50, our engine + FAF's ICE adapter | 0, 545 / 596, 10.00 | 0, 554 / 595, 10.00 |
  | 3 % loss, FAF retail | 5,242, 592 / 1,261, 9.11 | 6,198, 586 / 1,429, 8.95 |
  | 3 % loss, our engine + FAF's ICE adapter | 286, 549 / 619, 9.94 | 266, 549 / 662, 9.95 |
  | 5 % loss, FAF retail | 12,710, 742 / 2,145, 7.86 | 13,275, 755 / 2,235, 7.76 |
  | 5 % loss, our engine + FAF's ICE adapter | 1,980, 561 / 1,936, 9.65 | 1,891, 563 / 855, 9.66 |
  | `bad`, FAF retail | 12,184, 677 / 1,933, 7.94 | 11,102, 764 / 1,765, 8.12 |
  | `bad`, our engine + FAF's ICE adapter | 6,210, 627 / 940, 8.93 | 5,760, 594 / 976, 9.01 |
  | `worst`, FAF retail | 28,158, 1,684 / 4,416, 5.29 | 28,216, 1,655 / 5,025, 5.28 |
  | `worst`, our engine + FAF's ICE adapter | 24,243, 1,237 / 2,062, 5.93 | 24,315, 1,227 / 2,110, 5.92 |

  In time frozen the largest difference is FAF retail at 3 % loss, 18 % more with 3.4.1; every other pair is within 10 %, in both directions, and the order of the setups is the same in every condition. The slowest orders move more from game to game (our engine at 5 % loss: 99th percentile 1,936 ms with 3.3.16, 855 with 3.4.1), as a few long freezes decide them. Each condition is one game per version, so how much of that is the version and how much one game against another is not known (the same 3 % FAF retail game with the shipped packets sent straight over the native links froze 5,011 ms a minute, 4 % below the 3.3.16 game). The conclusions above hold for the adapter FAF players download today.
- **FAF retail's packets without the adapter's process** (the earlier games, kept where the adapter games don't cover a run): the native links carrying the shipped packets and send settings (`net_GameChannel=0`, `net_NativeNetRedundancy=0` and the shipped values above). Where both ran, they froze alike (Test A, Test B).

`net_Lag` stays at the shipped 500 ms: FAF's `lua/userInit.lua` blocks it in the console, so 500 ms is what players get. The other switches are at their defaults.

### The orders

Every measured player gives the same orders in both designs, from one schedule file per player (`tools/netcompare/schedule.py`). A schedule follows the per-player figures of 270 FAF games quoted in issue #529: actions at the player's average rate, one unit most of the time and a selection now and then (the game sends one message per unit); one 10-second peak at the busiest-10-second rate with the busiest second's flood inside it; and smaller bursts and floods through the game. Each order moves one of the player's units 8 world units east or west, the units in turn.

| Profile | Orders a minute | Busiest 10 s, a minute | Busiest second | Used in |
|---|---|---|---|---|
| typical (the median player) | 51-54 | 408-540 | 50-54 | every run unless said |
| busy (90th percentile) | 93-99 | 870-1,086 | 101-104 | the 40-minute game |
| heavy (99th percentile), plus one action of 4,065 messages | 148-155 before the big action | 2,946-3,216 | 4,065 | the order-load run |

The table's figures are the generated schedules', 10 minutes, seeds 1-3. The big action is the largest one in the sample (271 factories each queueing 15 bombers).

### What is measured, and where

| | Native ICE | Client-server |
|---|---|---|
| An order is given | the player's process issues it at its scheduled time (`ISTIDriver::IssueCommand`), any time within a beat | the test player sends it at its scheduled time |
| It runs in beat B | the beat it was put in (the open beat, `net_Lag` ahead of the one on screen) | the beat the server's answer names |
| It is on screen | beat B is handed to the session (the sync after the sim ran it) | the game client's display starts showing beat B: the arrivals measured, played through the client's own view buffer at its defaults (`remote/client/DisplayModel`) |
| The picture stands still | a beat comes more than 125 ms after the one before it | the display model has a real beat more than 125 ms after the one before it; given twice, as measured and with the made-up beats (below) |

The test player and the native ICE player both draw nothing, so neither figure includes a frame's drawing time, which both designs pay alike. The server's figure includes the view buffer, which only client-server has. The `arrived` figure, when the first view holding the order came, is the server's figure without the buffer.

Figures leave out the first 20 s of play (loading, the first whole view of the map, the buffer's start) and the last 10 s. **Stall** is the time past 100 ms between beats shown, counting only gaps of more than 125 ms (a frame and a half at 60 fps: the display takes beats on frames, so 117 ms is rounding), per minute of play. A stall of 60 ms a minute is 0.1 % of play, the threshold [NETWORK_MEASUREMENTS.md](NETWORK_MEASUREMENTS.md) uses. A **pause** is one stall of 150 ms or more. **Beats a second** is beats shown over the time they took: 10 is real time.

**Made-up beats (server only).** When the next real view is late, the game client goes on for up to two beats past the last one it has, predicting the motion (`net_ClientExtrapolateBeats`, 2 by default), and corrects when the real view comes. The display model logs real beats only, so the server's stall is given twice: as the gaps between real views, and in brackets with the first 200 ms of each gap counted as covered by made-up beats, the most they can hide. What a player sees lies between the two: the picture moves through a short gap, on a guess. Native ICE makes nothing up; its figure is the only one.

### The machine

Everything ran on one home high-performance server: two Intel Xeon Gold 6144 (8 cores each at 3.5 GHz, 32 logical processors in all), 46 GB of memory, Debian 12 with Linux 6.1. Two runs went at a time, each in its own container pinned to its own 12 processors and limited to 20 GB of memory, every process inside pinned to its own (a native ICE player two in the 4-player game, five in the 2-player and one in the 8-player; the server two; two test players share one). The round trip 0 runs, with no delay, jitter or loss anywhere, show what the machine itself adds.

## Repeating the runs

[tools/netcompare/README.md](../../tools/netcompare/README.md) has the build, the lab image, one run by hand and the report and chart commands. Each run is one `lab.py` call with a design, a match, a length, a layout, a profile on every connection or one, and timed events; the lab writes them into the run's `run.json`.
