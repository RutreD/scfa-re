# Network: four ways to connect, a model of each, and bench measurements

This document compares the four ways a game can connect its players, on simulated networks where every figure can be repeated, and with a mathematical model that predicts each figure from the network's numbers and the setup's settings. [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) plays whole 4-player games of each setup on a lab network, FAF's real ICE adapter included, and checks the same model against them; [SERVER_NETWORK_MEASUREMENTS.md](SERVER_NETWORK_MEASUREMENTS.md) covers the dedicated server's side. Every number here comes from a run whose command is under [Repeating the runs](#repeating-the-runs).

## The four setups

| Setup | Who plays this way | How a game travels |
|---|---|---|
| **FAF retail** | FAF players today: the shipped game, through FAF's ICE adapter | lockstep over the shipped connection (`CNetUDPConnector`) with its shipped settings: a beat waits 25 ms before it leaves (`net_SendDelay`), a lost packet is resent after at least 100 ms, at most 2,048 bytes a second per player (`net_MaxSendRate`) |
| **Our engine + FAF's ICE adapter** | our engine in a FAF game, with players on any build | the same connection and packets, with our engine's send settings: a beat leaves as soon as it is written (`net_FlushBeats`), a lost packet is resent after about a round trip (`net_FastRetransmit`), 65,536 bytes a second |
| **Native ICE** | games where every player runs our engine (`/nativenet`) | lockstep over native ICE links (libjuice) carrying the game on our own network code (`NetChannel`): each beat is repeated while unacknowledged, and losses are found from the acknowledgements |
| **Client-server** | games on the dedicated server | the server runs the game and sends each player a view 10 times a second; the player's client shows the views through a small buffer, and sends its orders to the server |

FAF's ICE adapter forwards each datagram as it is, so on the bench a game through it is the shipped connection with the setup's settings; the lab games in [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md) run the adapter itself.

## Summary

This document is the **bench**: one program that runs each setup's real network code between simulated players over simulated links, with no game around it, so every figure can be repeated exactly. Whole 4-player games of each setup are in [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md); where the two disagree, the games are closer to what players get.

- **How long after a click an order runs.** In the three lockstep setups (every player runs the whole game) each player's orders are sent a fixed time ahead, the *order delay*, so all players can run the same step together. The shipped game uses 500 ms on every connection. On a typical home connection (40 ms each way, give or take 10 ms, 0.5 % of packets lost) the bench stays smooth with 200 ms for FAF retail, 125 ms for our engine + FAF's ICE adapter and 75 ms for native ICE. An order then runs that long after the click, plus 50 ms on average. In client-server the order reached the screen 232 ms after the click (median).
- **The bench understates lockstep freezes in whole games.** The bench sends each step's orders and nothing else. In a real game every step also waits until each player has confirmed it has everyone's orders, a second trip across the network. With it, whole games of FAF retail at 1 % loss froze 394 to 648 ms a minute, 4 to 7 times what the model gave for the same network without that trip (95) ([NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#the-model-against-the-lab)). Read the lockstep figures below as the best case.
- **Freezes on a bad connection** (80 ms each way, give or take 30 ms, 3 % of packets lost, usually two in a row), with the shipped 500 ms order delay: FAF retail froze 1,047 ms a minute, our engine + FAF's ICE adapter 325 ms, native ICE none. Client-server froze 167 ms a minute, with orders on screen 389 ms after the click.
- **The model** (a program that predicts lag and freezes from a network's numbers; formulas in [The model](#the-model)) agrees with the bench. In 95 % of 395 test cases its typical delay is within 25 ms or 10 % of the bench's. Its freezes are between half and double the bench's in 84 % of the FAF retail cases, 85 % for our engine + FAF's ICE adapter, 74 % for native ICE and 54 % for client-server (counting cases where either side froze 30 ms a minute or more). Against whole lab games it does well for the two setups through FAF's ICE adapter, and its frozen time comes within 2 times in 10 of 14 native ICE games and 6 of 7 client-server games of the latest lab run (11 of 13 of the older client-server games). [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#the-model-against-the-lab) has the detail.
- **Problems found:** a client-server player with a slow upload who sends one large order resends it 3 to 13 times over, and the server's updates to that player stall for seconds. A limit on unconfirmed data on the player's side removed it in every test run ([problem 1](#problems-found)). When packets are lost several in a row, client-server's wait before resending doubles each time and stretches the recovery ([problem 2](#problems-found)). After a connection cut, client-server catches up by running the picture up to 15 % fast for about 25 s ([problem 3](#problems-found)).
- **Settings worth changing:** native ICE resending every 10 to 20 ms instead of every 30 lowers the order delay the bad connection needs from 350 to 250-275 ms, for more bytes sent ([Console variable sweeps](#console-variable-sweeps)). A client-server player on a lossy connection freezes less when the client may guess up to 4 steps ahead instead of 2 (`net_ClientExtrapolateBeats=4`: 17 against 167 ms a minute on the bad connection), with no extra delay.
- **The bench's network names are not the lab's.** Here `bad` (or `typical`, `wifi`, `worst`) describes the whole path between two players. In NETWORK_COMPARISON.md the same name describes each player's home connection, and a path between players crosses two of them, so it loses about twice as many packets: the two documents' figures under one name are not the same network.

## Terms

| Term | Meaning here |
|---|---|
| Beat | One simulation step: 10 a second. In lockstep each player sends one per beat to every other player: its orders for that beat, a checksum and the beat's end. |
| Order delay (`net_Lag`) | How long before its turn a beat is sent. An order given now runs this much later, plus half a beat on average. 500 ms in the shipped game. |
| Order delay needed | The shortest order delay, in steps of 25 ms, at which the game is frozen less than 60 ms a minute (0.1 % of play) with at most one pause in 10 minutes. |
| Delay after a click | Lockstep: the order delay needed plus 50 ms. Client-server: from the click to the order's result on screen, measured. |
| Delivery | From a beat leaving one player to the other having all of it. |
| Frozen | Time the picture stood still: lockstep, because some player's beat hadn't arrived by its turn; client-server, because the next view hadn't arrived when the display needed it. Counted in ms per minute of play. |
| Pause | One freeze of 150 ms or more: the stutter a player notices. |
| View | What the server sends a player each beat: what changed in the game that player can see. 1,000 bytes on average early in a game, 10,000 late in a large one. |
| Display buffer | How many beats the client shows behind the newest view (`net_ClientInterpTicks`, adaptive by default), so a late view needn't freeze the picture. |
| Made-up beats | Up to 2 beats the client shows ahead from the last view when the next is late (`net_ClientExtrapolateBeats`). |
| Acknowledgement (ack) | A short message saying which datagrams arrived. A sender resends what isn't acknowledged in time. |
| Resend timeout (RTO) | How long a sender waits for an acknowledgement before it counts a datagram lost: the round trip plus a margin. |
| Loss in runs of b | Losses come in runs of b datagrams on average (a Gilbert-Elliott chain, as home connections and Wi-Fi lose them). |

## Bench results

Every cell is 3 seeds of 60 s of play. Each lockstep figure is "model / bench": the model's prediction from the network's numbers, then the bench's measurement. The networks are listed under [Method](#method).

| Network | Setup | Delivery median, model / bench (ms) | 99 % | Order delay needed | Frozen at 500 ms (ms a minute) | Datagrams a second per link |
|---|---|---|---|---|---|---|
| lan | FAF retail | 27 / 26 | 28 / 28 | 50 / 50 | 0.0 / 0.0 | 20.0 / 20.1 |
| lan | Our engine + FAF's ICE adapter | 2 / 2 | 3 / 4 | 50 / 50 | 0.0 / 0.0 | 20.0 / 20.3 |
| lan | Native ICE | 2 / 2 | 3 / 3 | 50 / 50 | 0.0 / 0.0 | 20.0 / 20.2 |
| good | FAF retail | 47 / 45 | 49 / 52 | 125 / 100 | 0.0 / 0.0 | 20.0 / 20.1 |
| good | Our engine + FAF's ICE adapter | 22 / 21 | 24 / 25 | 50 / 75 | 0.0 / 0.0 | 20.0 / 20.3 |
| good | Native ICE | 22 / 21 | 24 / 24 | 50 / 50 | 0.0 / 0.0 | 30.0 / 24.8 |
| typical | FAF retail | 67 / 65 | 87 / 96 | 200 / 200 | 0.0 / 0.0 | 20.1 / 20.2 |
| typical | Our engine + FAF's ICE adapter | 42 / 41 | 51 / 54 | 150 / 125 | 0.0 / 0.0 | 20.1 / 21.4 |
| typical | Native ICE | 42 / 41 | 51 / 51 | 75 / 75 | 0.0 / 0.0 | 40.1 / 40.8 |
| wifi | FAF retail | 57 / 54 | 303 / 174 | 675 / 400 | 96.6 / 0.0 | 20.5 / 21.3 |
| wifi | Our engine + FAF's ICE adapter | 32 / 32 | 209 / 181 | 325 / 325 | 0.9 / 0.0 | 20.5 / 25.9 |
| wifi | Native ICE | 32 / 34 | 107 / 103 | 250 / 200 | 0.0 / 0.0 | 30.3 / 34.6 |
| bad | FAF retail | 107 / 106 | 336 / 432 | 750 / 1,375 | 543.7 / 1,047.1 | 10.6 / 16.5 |
| bad | Our engine + FAF's ICE adapter | 82 / 87 | 292 / 301 | 575 / 650 | 199.9 / 324.7 | 20.6 / 22.3 |
| bad | Native ICE | 82 / 91 | 135 / 200 | 300 / 300 | 0.0 / 0.0 | 50.1 / 44.3 |
| worst | FAF retail | 179 / 186 | 928 / 580 | - / 1,200 | 4,814.2 / 3,011.3 | 21.1 / 20.3 |
| worst | Our engine + FAF's ICE adapter | 154 / 165 | 549 / 563 | 1,025 / 925 | 1,732.8 / 1,971.9 | 21.1 / 22.4 |
| worst | Native ICE | 153 / 172 | 215 / 218 | 250 / 250 | 0.0 / 0.0 | 70.0 / 52.9 |

"-": no order delay up to 1,500 ms is enough in the model.

| Network | Setup | Delay after a click, median, model / bench (ms) | 99 % | Display buffer (beats) | Frozen, with made-up beats (ms a minute) | Received (KB/s) |
|---|---|---|---|---|---|---|
| lan | Client-server | 162 / 152 | 215 / 202 | 1.0 / 1.0 | 0.0 / 0.0 | 10.8 / 11.6 |
| lan | Client-server, late game | 162 / 152 | 214 / 203 | 1.0 / 1.0 | 0.0 / 0.0 | 105.4 / 104.4 |
| good | Client-server | 200 / 194 | 256 / 241 | 1.0 / 1.0 | 0.0 / 0.0 | 10.8 / 11.6 |
| good | Client-server, late game | 202 / 193 | 256 / 247 | 1.0 / 1.0 | 0.0 / 0.0 | 105.5 / 104.9 |
| typical | Client-server | 243 / 232 | 306 / 286 | 1.0 / 1.0 | 0.1 / 0.0 | 10.8 / 11.9 |
| typical | Client-server, late game | 286 / 270 | 402 / 384 | 1.4 / 1.4 | 0.6 / 0.0 | 106.0 / 106.0 |
| wifi | Client-server | 233 / 225 | 486 / 374 | 1.5 / 1.3 | 64.7 / 16.7 | 11.0 / 12.4 |
| wifi | Client-server, late game | 275 / 283 | 531 / 402 | 1.8 / 1.6 | 6.9 / 8.4 | 107.5 / 107.7 |
| bad | Client-server | 453 / 398 | 777 / 723 | 2.6 / 1.8 | 122.4 / 133.8 | 11.1 / 12.2 |
| bad | Client-server, late game | 572 / 574 | 878 / 879 | 3.0 / 3.1 | 16.2 / 16.7 | 108.6 / 108.4 |
| worst | Client-server | 826 / 808 | 1,247 / 1,348 | 4.0 / 3.7 | 213.6 / 525.6 | 11.3 / 12.3 |
| worst | Client-server, late game | 908 / 959 | 1,356 / 1,414 | 3.1 / 3.6 | 586.1 / 256.7 | 110.7 / 110.7 |

"Late game" sends views of 10,000 bytes instead of 1,000. Its views span more datagrams, so their arrival is steadier and the display buffer settles deeper; that is why it froze less than the early game on the wifi and bad links.

![Delay after a click each network needs](../images/net-measurements/needed_delay.svg)

Each lockstep bar is the order delay needed plus 50 ms; the client-server bar is the measured median delay from a click to its result on screen.

![Delay after a click against time frozen, bad network](../images/net-measurements/click_vs_frozen_bad.svg)

![Delay after a click against time frozen, worst network](../images/net-measurements/click_vs_frozen_worst.svg)

![Delay after a click against time frozen, wifi](../images/net-measurements/click_vs_frozen_wifi.svg)

![Delay after a click against time frozen, typical network](../images/net-measurements/click_vs_frozen_typical.svg)

Each lockstep line runs over the order delay: the longer the delay, the later every order, and the less the game freezes. Client-server has no such knob for the player; its point is where its display buffer settles.

![Beats still on the way, bad network](../images/net-measurements/delivery_bad.svg)

![Beats still on the way, worst network](../images/net-measurements/delivery_worst.svg)

![Beats still on the way, typical network](../images/net-measurements/delivery_typical.svg)

![What one player sends and receives](../images/net-measurements/bytes.svg)

A lockstep player sends each beat to the other three players. That is 1,228 bytes a second per link for FAF retail on the typical network, 1,306 for our engine + FAF's ICE adapter and 3,429 for native ICE, whose repeats send most beats more than once (1,636 bytes a second on the LAN, where the acknowledgement beats the first repeat). A client-server player receives 11 KB/s early in a game and about 105 KB/s late in a large one, and sends 1.0 to 1.9 KB/s.

### Every game: how our engine sends through FAF's ICE adapter

Our engine + FAF's ICE adapter is FAF retail with three send settings changed. One at a time and together:

| Network | FAF retail | Beat flush | Fast resend | Rate 65,536 | All three |
|---|---|---|---|---|---|
| Median delivery, lan | 26.4 ms | 2.2 ms | 26.4 ms | 26.4 ms | 2.2 ms |
| Median delivery, typical | 65.0 ms | 40.6 ms | 65.4 ms | 64.8 ms | 41.2 ms |
| Order delay needed, bad | 1,375 ms | 700 ms | 650 ms | 725 ms | 650 ms |
| Frozen at 500 ms, worst | 3,011 ms/min | 4,488 ms/min | 2,877 ms/min | 3,577 ms/min | 1,972 ms/min |
| A 44,891-byte order (order-burst) | 20,901 ms/min | 20,926 ms/min | 20,906 ms/min | 0 | 0 |
| The same order on a 256 kbit/s uplink | 20,922 ms/min | 20,957 ms/min | 20,923 ms/min | 3,053 ms/min | 3,095 ms/min |
| 3 s with no connection (outage) | 3,476 ms/min | 3,458 ms/min | 2,680 ms/min | 3,478 ms/min | 2,664 ms/min |
| Bytes a second per link, typical | 1,228 | 1,231 | 1,293 | 1,228 | 1,306 |

- **Beat flush** (`net_FlushBeats`): the shipped connection holds what it is given for 25 ms so more can join it, and in a running game nothing flushes it early. Our engine flushes right after a beat is written: the 24 ms of waiting go, at the same bytes.
- **Fast resend** (`net_FastRetransmit`): a lost packet's first resend follows the round trip instead of waiting at least 100 ms.
- **Rate** (`net_MaxSendRate`, `net_MaxBacklog`): 2,048 bytes a second per player hold a large order for 21 s, and every later beat waits behind it. 65,536 sends it in under a second.

The worst network's frozen time (3,011 against 4,488 for beat flush alone) comes from 3 one-minute seeds; the model puts beat flush at 3,947 and FAF retail at 4,814. The order delay needed on the bad network is decided by one pause in 3 minutes: the model gives 750 ms for FAF retail and 575 to 750 ms for the others.

![A 44,891-byte order at 20 s](../images/net-measurements/timeline_order-burst.svg)

![The same order on a 256 kbit/s uplink](../images/net-measurements/timeline_slow-uplink.svg)

![3 s with no connection at 30 s](../images/net-measurements/timeline_outage.svg)

### A player of the original game acknowledges later

Our builds acknowledge a packet within 5 ms (`net_FastAckDelay`). The original game waits up to 25 ms (`net_AckDelay`) for something to send along. The first resend after 1.15 round trips overtook that answer, and each such resend counted as a loss, so copies went out for the next 10 s ([issue 1472](https://github.com/Draiget/scfa-re/issues/1472)). Since 1 January 2027:

- A connection watches how long its peer's answers take. When about one in ten comes behind the quick resend and within a round trip plus 25 ms plus 5 ms, the first resend waits that long from then on, but never longer than with `net_FastRetransmit=0`. A peer that announced how it acknowledges is taken at its word.
- A resend counts as a loss only if the answer doesn't show that the first packet had arrived, and only if it comes later than such a wait.

3 runs of 60 s on each network, both ways added up. All five ran at the same time, "late" against an end that answers after 25 ms, "quick" between two of our builds. "Off" is `net_FastRetransmit=0`.

| Network | KB sent, late: off / before / now | Copies, late: before / now | KB sent, quick: before / now | Copies, quick: before / now | 99 % of beats within, late: off / before / now | The same, quick: before / now |
|---|---|---|---|---|---|---|
| lan, no loss | 236 / 267 / 237 | 594 / 0 | 238 / 238 | 0 / 0 | 2.4 / 2.5 / 2.4 ms | 2.5 / 2.6 ms |
| 30 ms each way, no loss | 237 / 269 / 242 | 594 / 99 | 340 / 238 | 1,563 / 0 | 36 / 36 / 36 ms | 36 / 36 ms |
| 60 ms each way, no loss | 237 / 280 / 237 | 850 / 0 | 326 / 239 | 1,368 / 0 | 71 / 71 / 71 ms | 71 / 71 ms |
| typical, 0.5 % lost | 349 / 442 / 365 | 3,594 / 2,168 | 486 / 390 | 3,584 / 2,118 | 62 / 61 / 62 ms | 58 / 62 ms |
| wifi, 2 % lost | 448 / 494 / 457 | 3,618 / 3,381 | 520 / 459 | 3,612 / 3,280 | 145 / 135 / 160 ms | 108 / 135 ms |
| bad, 3 % lost | 435 / 449 / 441 | 3,619 / 3,461 | 487 / 467 | 3,606 / 3,345 | 337 / 294 / 324 ms | 274 / 290 ms |

- Without loss the needless copies are gone, and our builds send what the shipped timers send.
- With loss, copies start with a loss instead of running all the time. On `bad` that costs a late peer something: the slowest 1 % of the beats came 30 ms later than before, and 21 ms in a second round of the same runs, about as with the switch off (337 ms here). On `wifi` one round was better and one worse, by about 25 to 35 ms, towards either peer: that is the spread of these short runs.
- One match with two players of the original game (32-bit) and two of our builds, before and after, 2,900 beats on one computer, nothing lost: before, 65,873 packets, 2.95 MB, 16,880 resends and 12,339 copies; after, 37,890 packets, 1.59 MB, 292 resends and 832 copies. Everyone stayed in step.

## Console variable sweeps

Each setting below was moved alone from the setup's default, 3 seeds of 60 s on each network. Lockstep cells give the delay after a click needed (the order delay needed plus 50 ms); client-server cells give the median delay after a click and the time frozen. Every cell is "bench / model". A "-" means no order delay up to 1,500 ms was enough.

**FAF retail, `net_SendDelay`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 25 (default) | 250 / 250 | 450 / 725 | 1,425 / 800 | 1,250 / - |
| 0 | 225 / 225 | 400 / 725 | 775 / 775 | - / - |
| 5 | 225 / 225 | 400 / 725 | 1,450 / 775 | - / - |
| 10 | 225 / 225 | 425 / 725 | 775 / 775 | 1,275 / - |
| 50 | 250 / 275 | 425 / 775 | 1,525 / 825 | - / - |

**FAF retail, `net_MinResendDelay`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 100 (default) | 250 / 250 | 450 / 725 | 1,425 / 800 | 1,250 / - |
| 50 | 250 / 250 | 450 / 725 | - / 800 | 1,225 / - |
| 200 | 325 / 325 | 500 / 825 | 775 / 800 | 1,300 / - |

**FAF retail, `net_ResendDelayBias`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 25 (default) | 250 / 250 | 450 / 725 | 1,425 / 800 | 1,250 / - |
| 0 | 225 / 225 | 375 / 650 | 1,300 / 750 | 1,225 / - |
| 50 | 275 / 275 | 500 / 925 | 850 / 925 | 1,325 / - |

**FAF retail, `net_AckDelay`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 25 (default) | 250 / 250 | 450 / 725 | 1,425 / 800 | 1,250 / - |
| 5 | 225 / 225 | 375 / 675 | 700 / 825 | 1,250 / - |
| 50 | 250 / 275 | 500 / 925 | 1,550 / 800 | 1,325 / - |

**Our engine + FAF's ICE adapter, `net_FastResendPings`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 1.15 (default) | 175 / 200 | 375 / 375 | 700 / 625 | 975 / 1,075 |
| 1 | 175 / 175 | 450 / 400 | 700 / 625 | 875 / 850 |
| 1.5 | 225 / 225 | 350 / 400 | 700 / 600 | 1,050 / 1,175 |
| 2 | 275 / 275 | 350 / 400 | 725 / 625 | 1,425 / 1,300 |

**Our engine + FAF's ICE adapter, `net_FastAckDelay`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 5 (default) | 175 / 200 | 375 / 375 | 700 / 625 | 975 / 1,075 |
| 1 | 200 / 200 | 350 / 400 | 675 / 625 | 925 / 1,050 |
| 15 | 200 / 200 | 625 / 400 | 700 / 625 | 925 / 1,075 |

**Our engine + FAF's ICE adapter, `net_MinResendDelay`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 100 (default) | 175 / 200 | 375 / 375 | 700 / 625 | 975 / 1,075 |
| 50 | 200 / 200 | 350 / 375 | 700 / 625 | 975 / 1,075 |
| 200 | 200 / 200 | 425 / 400 | 725 / 625 | 925 / 1,075 |

**Native ICE, `net_GameChannelRepeats`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 5 (default) | 125 / 125 | 250 / 325 | 350 / 350 | 300 / 300 |
| 0 | 225 / 225 | 350 / 500 | 775 / 675 | 1,200 / 1,350 |
| 1 | 125 / 125 | 325 / 450 | 475 / 525 | 625 / 625 |
| 2 | 125 / 125 | 300 / 350 | 400 / 425 | 450 / 500 |
| 3 | 125 / 125 | 275 / 325 | 350 / 350 | 300 / 300 |
| 8 | 125 / 125 | 300 / 325 | 350 / 350 | 350 / 300 |

**Native ICE, `net_GameChannelRepeatMs`** (delay after a click needed, ms)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 30 (default) | 125 / 125 | 250 / 325 | 350 / 350 | 300 / 300 |
| 10 | 125 / 125 | 225 / 250 | 275 / 275 | 275 / 275 |
| 20 | 125 / 125 | 250 / 300 | 250 / 300 | 275 / 275 |
| 60 | 150 / 150 | 275 / 375 | 350 / 400 | 375 / 400 |
| 100 | 200 / 200 | 300 / 375 | 450 / 400 | 525 / 525 |

**Client-server, `net_ClientInterpTicks`** (delay after a click, median ms; frozen ms a minute)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 1 (default, adaptive) | 232 / 243; 0 / 0 | 225 / 233; 17 / 65 | 398 / 453; 134 / 122 | 808 / 826; 526 / 214 |
| 2 | 333 / 343; 0 / 0 | 322 / 329; 0 / 18 | 435 / 463; 8 / 73 | 795 / 826; 17 / 204 |
| 3 | 435 / 443; 0 / 0 | 413 / 429; 0 / 5 | 526 / 538; 17 / 16 | 793 / 826; 317 / 186 |
| 5 | 632 / 643; 0 / 0 | 621 / 629; 0 / 1 | 726 / 738; 17 / 1 | 898 / 921; 42 / 76 |

**Client-server, `net_ClientInterpAdaptive`** (delay after a click, median ms; frozen ms a minute)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 1 (default) | 232 / 243; 0 / 0 | 225 / 233; 17 / 65 | 398 / 453; 134 / 122 | 808 / 826; 526 / 214 |
| 0 | 235 / 243; 0 / 0 | 214 / 230; 59 / 78 | 323 / 341; 434 / 469 | 525 / 561; 1,751 / 2,097 |

**Client-server, `net_ClientExtrapolateBeats`** (delay after a click, median ms; frozen ms a minute)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 2 (default) | 232 / 243; 0 / 0 | 225 / 233; 17 / 65 | 398 / 453; 134 / 122 | 808 / 826; 526 / 214 |
| 0 | 235 / 246; 0 / 68 | 236 / 248; 176 / 413 | 443 / 476; 761 / 524 | 808 / 836; 1,098 / 524 |
| 1 | 232 / 243; 0 / 17 | 230 / 235; 117 / 250 | 416 / 461; 459 / 337 | 796 / 832; 117 / 381 |
| 4 | 232 / 243; 0 / 0 | 224 / 232; 0 / 8 | 403 / 456; 0 / 10 | 802 / 824; 0 / 32 |

**Client-server, `net_ClientInterp`** (delay after a click, median ms; frozen ms a minute)

| Value | typical | wifi | bad | worst |
|---|---|---|---|---|
| 1 (default) | 232 / 243; 0 / 0 | 225 / 233; 17 / 65 | 398 / 453; 134 / 122 | 808 / 826; 526 / 214 |
| 0 | 155 / 165; 335 / 396 | 147 / 175; 770 / 982 | 318 / 351; 1,956 / 2,199 | 656 / 666; 4,780 / 4,588 |

**Client-server, the channels' settings** (`cc`: the server's congestion window, then `--congestion-control` and Reno's; on by default with a queue target since 21 December, docs/reference/SWITCHES.md; `ackdelay`, `minrto`: both channels' acknowledgement delay and least resend timeout in ms; `view`: a view's bytes; `clientcc`: a congestion window on the player's own channel too, which the game client has on since 8 December, `net_ServerLinkCongestion`; `tcopy`: the server's timeout copies, `--timeout-copy-ms`, 20 ms by default, 0 off; delay after a click, median ms; frozen ms a minute)

| Setting | typical | wifi | bad | worst |
|---|---|---|---|---|
| defaults (cc 0, ackdelay 10, minrto 50, view 1,000, clientcc 0, tcopy 20) | 232 / 243; 0 / 0 | 225 / 233; 17 / 65 | 398 / 453; 134 / 122 | 808 / 826; 526 / 214 |
| cc 1 | 232 / 243; 0 / 0 | 231 / 233; 84 / 67 | 410 / 460; 285 / 125 | 813 / 826; 367 / 182 |
| ackdelay 2 | 232 / 243; 0 / 0 | 218 / 233; 17 / 68 | 404 / 453; 234 / 116 | 796 / 825; 175 / 194 |
| ackdelay 25 | 233 / 243; 0 / 0 | 235 / 234; 0 / 72 | 417 / 463; 92 / 123 | 792 / 830; 116 / 214 |
| minrto 20 | 232 / 243; 0 / 0 | 230 / 234; 75 / 76 | 390 / 458; 117 / 118 | 808 / 826; 367 / 190 |
| minrto 100 | 232 / 243; 0 / 0 | 234 / 233; 0 / 73 | 398 / 454; 109 / 122 | 795 / 827; 166 / 207 |
| view 300 | 232 / 242; 0 / 0 | 223 / 231; 0 / 78 | 376 / 434; 117 / 158 | 790 / 805; 217 / 201 |
| view 3,000 | 237 / 246; 0 / 0 | 229 / 243; 8 / 29 | 487 / 529; 17 / 38 | 898 / 895; 33 / 221 |
| view 30,000 | 346 / 355; 0 / 0 | 356 / 352; 0 / 1 | 611 / 592; 67 / 34 | 1,206 / 1,112; 66 / 216 |
| clientcc 1 | 234 / 243; 0 / 0 | 229 / 233; 8 / 74 | 404 / 450; 201 / 122 | 796 / 826; 175 / 182 |
| tcopy 0 | 233 / 243; 0 / 0 | 232 / 236; 84 / 92 | 382 / 454; 218 / 123 | 801 / 829; 456 / 204 |

What the sweeps show:

- **FAF retail's settings move little.** No single shipped setting brings the bad or worst network under the shipped 500 ms; sending at once (`net_SendDelay=0`) gains 25 ms on the typical network. The bad network's bench column jumps between 700 and 1,550 ms from one setting to the next, because one pause in 3 minutes decides it; the model, which plays 100 minutes, stays at 750 to 925 ms.
- **Native ICE's repeats are what make it fast.** Without them (`net_GameChannelRepeats=0`) the bad network needs 775 ms; with 3 or more, 350 ms. Repeating every 10 or 20 ms instead of 30 lowers that to 250-275 ms on the bad network and 275 ms on the worst; repeating every 60 or 100 ms raises it. Shorter gaps cost bytes: on the bad network 5,804 bytes a second per link at 10 ms and 4,953 at 20 ms, against 3,940 at 30 ms, since more repeats leave before the acknowledgement comes back.
- **Client-server's display buffer trades delay for freezes, and the adaptive buffer finds the trade on its own.** A fixed buffer of 3 beats freezes nothing on wifi but adds about 190 ms to every click there. Switching the adaptive buffer off (`net_ClientInterpAdaptive=0`) freezes 434 ms a minute on the bad network. Switching the buffer off entirely (`net_ClientInterp=0`) shows orders 77 to 152 ms sooner and freezes 0.3 to 4.8 s a minute. More made-up beats (`net_ClientExtrapolateBeats=4`) take the freezes on wifi, bad and the worst network to 0 (against 17, 134 and 526 ms a minute) at no cost in delay. Fewer raise them on wifi and bad (one made-up beat 117 and 459, none 176 and 761).
- **The server's own settings matter less than the client's.** Its congestion window, acknowledgement delay and least resend timeout move the bad network's frozen time between 92 and 285 ms a minute in 3-minute cells, where a few freezes decide the figure. Turning the timeout copies off raises it on wifi and bad (84 and 218 against 17 and 134; on the worst network 456 against 526, within that swing), the player's own window moves the delay after a click by 12 ms at most. Only the view's size moves the delay, by the time a large view takes to arrive and the deeper buffer it settles on.

<details><summary>The sweeps as charts (bench solid, model dashed, one line per network)</summary>

![FAF retail: net_SendDelay](../images/net-measurements/sweep_retail_net_SendDelay.svg)
![FAF retail: net_MinResendDelay](../images/net-measurements/sweep_retail_net_MinResendDelay.svg)
![FAF retail: net_ResendDelayBias](../images/net-measurements/sweep_retail_net_ResendDelayBias.svg)
![FAF retail: net_AckDelay](../images/net-measurements/sweep_retail_net_AckDelay.svg)
![Our engine + FAF's ICE adapter: net_FastResendPings](../images/net-measurements/sweep_tuned_net_FastResendPings.svg)
![Our engine + FAF's ICE adapter: net_FastAckDelay](../images/net-measurements/sweep_tuned_net_FastAckDelay.svg)
![Our engine + FAF's ICE adapter: net_MinResendDelay](../images/net-measurements/sweep_tuned_net_MinResendDelay.svg)
![Native ICE: net_GameChannelRepeats](../images/net-measurements/sweep_channel_net_GameChannelRepeats.svg)
![Native ICE: net_GameChannelRepeatMs](../images/net-measurements/sweep_channel_net_GameChannelRepeatMs.svg)
![Client-server: net_ClientInterpTicks](../images/net-measurements/sweep_server_net_ClientInterpTicks.svg)
![Client-server: net_ClientInterpAdaptive](../images/net-measurements/sweep_server_net_ClientInterpAdaptive.svg)
![Client-server: net_ClientExtrapolateBeats](../images/net-measurements/sweep_server_net_ClientExtrapolateBeats.svg)
![Client-server: net_ClientInterp](../images/net-measurements/sweep_server_net_ClientInterp.svg)
![Client-server: congestion window](../images/net-measurements/sweep_server_cc.svg)
![Client-server: acknowledgement delay](../images/net-measurements/sweep_server_ackdelay.svg)
![Client-server: least resend timeout](../images/net-measurements/sweep_server_minrto.svg)
![Client-server: view size](../images/net-measurements/sweep_server_view.svg)

</details>

## The model

The model predicts, from a network's numbers and a setup's settings, how long beats and views take, how long the game freezes, and what order delay each setup needs. It is the program in `tools/netmodel` (CMake target `scfa_netmodel`): `scfa_netmodel predict` for one case, `scfa_netmodel check` against bench runs, and `tools/netcompare/model_check.py` against the lab's games. Each rule below is the engine's own, read from its code; nothing is fitted to a result except the constants in [Constants measured once](#constants-measured-once).

### A link

A datagram from one player to another takes the network's one-way delay $\delta$ and is lost or not.

- **Delay.** On the bench, $\delta \sim U(L-J,\ L+J)$: latency $L$, jitter $\pm J$, in sending order. In the lab, each home connection a datagram crosses adds $\max(0,\ L_h + \sigma_h t)$ with $t$ drawn from the network emulator's own `paretonormal` table, and datagrams may pass each other.
- **Loss.** Losses come in runs (a Gilbert-Elliott chain, as both the bench and the lab draw them): $p$ is the share of datagrams lost, $b$ the mean length of a run of losses. With $a = 1/b$ and $c = \dfrac{p\,a}{1-p}$,

$$\lambda = 1 - a - c, \qquad \pi(n) = p + (1-p)\,\lambda^{\,n}$$

  where $\pi(n)$ is the chance that a datagram $n$ datagrams after a lost one is lost too ($\pi = p$ when losses are independent, $b = 1$).

### Copies of a message

Every setup sends a message once and again until it is acknowledged; only the timing differs. If copy $k$ leaves $t_k$ after the first ($t_0 = 0$), and copies $k-1$ and $k$ are $n_k$ datagrams apart on the same line, the message is in after

$$D = h + t_K + \delta, \qquad P(K = k) = p \prod_{i=1}^{k-1} \pi(n_i)\,\bigl(1 - \pi(n_k)\bigr), \quad P(K = 0) = 1 - p$$

where $h$ is how long it waits before it leaves. Messages are delivered in order, so one that has arrived waits for those before it, sent 100 ms apart:

$$F_A(x) = \prod_{j \ge 0} F_D(x + 100\,j)$$

**The copies each setup sends** (the names are the engine's console variables):

| Setup | Wait before leaving, $h$ | When the copies leave |
|---|---|---|
| FAF retail | `net_SendDelay` (25 ms) | resend $i$ after $R_i = \mathrm{clamp}\bigl(2^{\min(i,3)}(P + 25),\ 100,\ 1000\bigr)$ ms, $P$ the ping: the round trip plus the other side's wait before it acknowledges (`net_AckDelay`, 25 ms) |
| Our engine + FAF's ICE adapter | 0 (the beat leaves as soon as it is written) | the first resend after $\max(1.15\,P,\ 10)$ ms (`net_FastRetransmit`, `net_FastResendPings`), to a player of the original game at least $P + 30$, the rest as above; and once the other side reports 3 later packets in, again on the next acknowledgement a round trip or more after the last send: no later than $\max(t + \mathrm{RTT},\ 300 + \mathrm{RTT} + \alpha) + 25$ ms, $\alpha$ the acknowledgement delay |
| Native ICE | 0 | repeats after $g, 3g, 7g, 15g, 31g$ while unacknowledged ($g$ = `net_GameChannelRepeatMs`, 30 ms; `net_GameChannelRepeats`, 5); then the channel's loss rules below |
| Client-server | 0 | the channel's loss rules below. The bench's client-server cells run with the server's view repeats off (`srepeats=0`), as the server was until 9 December; since then it repeats each new range of a losing player's stream up to 2 times, $g$ and $3g$ after it left ($g$ = 30 ms), until the repeats raise that player's own loss (`--view-repeats`, `--view-repeat-max-loss-rise`, problem 4 below) |

**The channel's loss rules** (native ICE and client-server, `NetChannel`). A datagram counts as lost, and its data goes again at once, in three cases:

- one sent $k$ later is acknowledged ($k$ starts at 3);
- one after it is acknowledged and it is $e/8$ of a round trip old ($e$ starts at 9);
- it is older than the resend timeout $\mathrm{RTO} = \mathrm{SRTT} + \max(4\,\mathrm{RTTVAR},\ 1) + 25$ ms (at least 50 ms; SRTT and RTTVAR are the smoothed round trip and its spread).

The timeout doubles each time it fires, up to 64 times, and starts over at the next acknowledgement of anything new. The round trip is measured from the newest datagram acknowledged (RFC 6298: the smoothed value moves an eighth of the way to each sample, its variation a quarter), which on a link that reorders is mostly a quick one. Each datagram in flight is held against the timeout of the moment, so a resend sent while it was doubled counts as lost at the plain timeout once an acknowledgement has come back.

A datagram counted lost whose acknowledgement comes after all (it was only late) raises $k$ to its distance + 1 (up to 64) or $e$ by one (up to 16). In builds from 7 December 2026, 16 losses in a row with none of them late put both back to 3 and 9 (`ChannelConfig::reorderPersist`), and before that neither came down. The bench's 10-minute runs end with $k = 3$, $e = 9$ on a link that keeps order and $k = 5$ to $7$, $e = 16$ on one that reorders, as these rules predict.

### Lockstep: FAF retail, our engine + FAF's ICE adapter, native ICE

Each beat runs once every player's beat for it is in. A beat leaves `net_Lag` $= \ell$ ms before its turn; when it arrives later, the game freezes for the difference, and the beats after it leave later by as much. Per beat $k$, with $D_k$ the slowest delivery of beat $k$ over the $n(n-1)$ links and $m = \lceil \ell / 100 \rceil$:

$$I_k = \min\bigl\{\,t :\ t \ge E_{j(t)} + 100\,(k - j(t)) - \ell,\ \ k - j(t) \le 20\,\bigr\}, \qquad A_k = \max(I_k + D_k,\ A_{k-1}), \qquad E_k = \max(E_{k-1} + 100,\ A_k)$$

$I_k$ is when the beat leaves, $A_k$ when it is in, $E_k$ when it runs, $j(t)$ the last beat run by time $t$; the game is frozen for $E_k - (E_{k-1} + 100)$. On time, beat $k$ leaves when beat $k - m$ runs, $I_k = E_{k-m} + 100\,m - \ell$. While a beat is late the game's issue thread (`CSimDriver::ThreadRun`) goes on issuing as the due times pass, up to two seconds' worth of beats (20) past the last one run. An order given at $t$ goes into the next beat to leave, the $k$ with $I_{k-1} < t \le I_k$, and is on screen when that beat runs, $E_k - t$: 500 to 600 ms on time at $\ell = 500$, and in a game that keeps freezing up to 20 beats out, each as long as the game's beats then are. When beats are independent this gives, to first order,

$$\text{frozen per minute} \approx 600\ \mathbb{E}\bigl[(D_{\max} - \ell)^+\bigr], \qquad \text{pauses per 10 minutes} \approx 6000\ P(D_{\max} > \ell + 150)$$

On a link whose losses come in runs they are not independent. One run delays two or three beats together, and the sum counts each as its own freeze (1.6 times too many beats 80 to 900 ms late at 3 % loss in runs of 3, against the bench).

So the figures here come from the model played **beat by beat**. Every link's datagrams (beats, their copies, acknowledgements) are drawn in time order through its loss chain, a player's links to all others through one chain (its home connection). Each beat's arrival is the first copy to get through, held until the beats before it are in. The recursion above runs over 100 minutes of such beats.

Native ICE's datagrams are drawn through the channel's loss rules, the acknowledgements on the way back through the return link's own chain.

In a whole game a native ICE link also carries the other players' acknowledgements of their beats (below), each a reliable message in the same ordered stream, sent when that player's beat reaches the sender (`CClientBase`, which sends one to every other client as each beat is queued). The model sends $n - 1$ of them a beat on each link, a one-way delay after the beat they acknowledge left, later by the channel's repeat schedule for each copy lost on the way.

Written messages wait for others up to `net_SendDelay` (25 ms) from the first of them and then leave in one datagram, and a beat leaves at once (`net_FlushBeats`) with whatever waits. So acknowledgements written less than 25 ms before a beat go in the beat's own datagram, and the others leave together on the timer, ahead of the next beat. A beat is handed on only after every message sent before it, so a lost datagram of acknowledgements holds the beat behind it until a copy gets through.

**In a whole game, each beat also waits for the acknowledgements.** A player $C$ runs beat $k$ only when it has every other player's beat $k$ *and* has heard from each of them that they have all the others' (`CClientManagerImpl::EveryoneResponsiveSince`, `CClientBase::IsReadyForBeat`, which reads the acknowledgements $C$ itself received; the acknowledgement is a message of its own, sent when a beat arrives, in the same stream). With $w_{AB}(k)$ the delivery of $A$'s beat $k$ to $B$ and $\mathit{ack}_{BC}(k)$ the delivery of $B$'s acknowledgement of it to $C$:

$$D_k^{(C)} = \max\Bigl(\  \max_{A \ne C} w_{AC}(k),\  \  \max_{B \ne C} \bigl[\  \max_{A \ne B} w_{AB}(k) + \mathit{ack}_{BC}(k)\  \bigr]\Bigr)$$

Each player is paced on its own $D^{(C)}$ and the frozen time is the players' mean, as the lab counts it. Each leg has its own send delay and resends, so FAF retail's 25 ms wait and 100 ms least resend come twice. The bench exchanges beats without this round, as its own beat message has none; the lab's games have it, and the model applies it there ([NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#the-model-against-the-lab)).

**Native ICE links that libjuice ends.** libjuice asks the other end for consent every 4 to 6 s and ends the link after 30 s without an answer, so after 6 checks in a row fail. A check fails when the request or the answer is lost, $f = 1 - (1-p)^2$. A dropped link freezes everyone until it is back (21 drops in three lab games at 16 % loss were down 5.5 s and froze the game 6.2 s each):

$$\text{frozen per minute} = n(n-1)\cdot 12\,(1-f)\,f^6 \cdot 6{,}200 \text{ ms}$$

With the fix that lets the other end's own checks count as an answer (`net_NativeNetConsent`, on by default) a period fails only when both checks fail, so $f$ becomes $f\,p$. Our link's echo check is a second way to drop a link. The side that offered it sends an echo every second and drops the link after 10 s without an answer, that is after 9 failed echo round trips in a row, on each of the $n(n-1)/2$ links. Such a drop costs less, as the link is offered again at once (two timed in the lab froze 0.8 and 2.0 s), and none happens when the game's own datagrams count as answers (`net_NativeNetAlive`, on by default):

$$\text{frozen per minute} = \tfrac{n(n-1)}{2}\cdot 60\,(1-f)\,f^9 \cdot 1{,}400 \text{ ms}$$

The bench's links have no consent checks; the lab's do, and there this term is too high under moderate loss and too low under heavy independent loss ([NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#the-model-against-the-lab)).

The **order delay needed** is the smallest $\ell$, in steps of 25 ms, that keeps the game frozen under 60 ms a minute with at most one pause in 10 minutes.

### Client-server

The server runs a tick every 100 ms and sends each player that tick's view; the client shows the views behind its display buffer and makes up to 2 beats when a view is late.

- **A view** of $n$ datagrams (its size over 1,168 bytes) gets through whole with probability $(1-p)(1-c)^{n-1}$. When one of its datagrams is lost, the loss run from it is $R$ datagrams long; the server learns of it when the first datagram after the run is acknowledged, $R\,g$ later ($g$ the gap between the server's datagrams to that player), and resends:

$$X_R = \max\bigl(\tfrac98\,\mathrm{RTT},\ R\,g + \mathrm{RTT} + \alpha\bigr), \qquad D_v = \varepsilon + \delta \ \text{ or } \ \varepsilon + X_R + \delta$$

- **The display buffer** follows the last 200 views: $d = \bigl\lceil (Q_{95} - Q_{50})/100 + 0.3 \bigr\rceil$ beats, from 1 to 10 (`net_ClientInterpTicks`, `net_ClientInterpMaxTicks`), $Q$ the views' lateness against the quickest one. It rises past $k - 1$ beats when 10 or more of the 200 views are later than $Q_{50} + 100\,(k - 1.3)$:

$$P(d \ge k) = P\Bigl(\mathrm{Bin}\bigl(200,\ P(A_v - q > Q_{50} + 100\,(k - 1.3))\bigr) \ge 10\Bigr)$$

- **An order on screen** after it was given:

$$O = D_{\text{up}} + W + T_s + q + Q_{50} + 100\,d + F$$

  $D_{\text{up}}$ the order's way to the server (sent at once, resent like a view's datagram), $W \sim U(0, 100)$ the wait for the next tick, $T_s$ the server's time from a tick to its view, $q$ the quickest view, $Q_{50} + 100\,d$ the display's distance behind the views, $F \sim U(0, 16.7)$ the frame.

  When the model plays its views through the client's display code (below), it takes $q + Q_{50} + 100\,d$ from there instead: each beat's delay from its server time to its first moment on screen, over the hour's beats. The formula for $d$ misjudges the buffer when losses come in runs (4.4 beats at 12 % loss in runs of 4, where the display code holds 3.3 and the lab 3.3) and at steady loss (2.1 at 12 %, the display code and the lab 2.5). With the display's own delays the order's median comes within 25 % of the lab in 58 of 59 client-server games, 55 with the formula.

- **Frozen.** The model draws the views beat by beat and plays them through the client's own display code (`scfa_netbench carrier=display`). Every datagram goes down through the player's download loss chain and the client's acknowledgements up through the upload's, by the channel's loss rules above, the timeout's doubling included. With each tick's view goes the server's beat message, an unreliable datagram of its own that the player acknowledges, at 97 % of ticks as the server's link lines count them, and its ack-only datagrams, which the player doesn't acknowledge, 3.15 a second in the lab. The rest of the server's datagrams are resends. So the buffer, the made-up beats and the clock's speed changes are the engine's, not a model of them. Frozen time is counted as the lab counts it: from the moments real beats were shown, after the first 20 s, less the made-up beats' cover (100 ms each).
- **Bytes.** Down: 10 views a second of $V$ bytes and $n$ datagrams of 60 bytes of headers each, $10\,(V + 60\,n)(1 + p)$; up: an acknowledgement per view and the orders.

### Events

- **A large order** of $B$ bytes on the shipped connection waits for the send rate: about $B / 2{,}048$ s at 2,048 bytes a second, during which every later beat waits behind it (20,486 ms predicted, 20,901 measured, for 44,891 bytes). With our engine's rate it leaves within a beat. On a slow uplink it takes at least $8B / \text{bandwidth}$.
- **An outage** of $T$ ms freezes lockstep for about $T$ plus the first resend after it; client-server freezes for the outage, then catches up.

| Event | Setup | Model | Bench |
|---|---|---|---|
| 44,891-byte order | FAF retail | 20,486 ms/min | 20,901 ms/min |
| 3 s outage | FAF retail | 3,476 ms/min | 3,476 ms/min |
| 3 s outage | Native ICE | 2,631 ms/min | 2,583 ms/min |
| 3 s outage | Client-server | 2,790 ms/min | 2,780 ms/min (as displayed) |
| order on a 256 kbit/s uplink | FAF retail | 20,486 ms/min | 20,922 ms/min |
| order on a 256 kbit/s uplink | Native ICE | 1,055 ms/min | 1,518 ms/min |
| order on a 256 kbit/s uplink | Our engine + FAF's ICE adapter | 1,066 ms/min | 3,095 ms/min |

### Constants measured once

| Constant | Value | Where it comes from |
|---|---|---|
| $\varepsilon$, every lockstep setup | 1.4 ms | the time a beat spends in the connection's threads, from the bench's `lan` network |
| $\varepsilon$, client-server | 1.0 ms | the same, the server's link |
| $T_s$, the server's tick to its view | 5.3 ms | the lab's clean 4-player game, the only lab figure the model takes |

### What the model leaves out

- **The player's resends of a large order on a slow uplink** ([problem 1](#problems-found)): the model counts the order's own wait, not the resends that follow it.
- **The simulation's own time**: a game whose simulation takes longer than a beat freezes whatever the network does.

## Model against the bench

The client-server cells here and in the tables above were measured with the server's timeout copies on (problem 2 below) and its beat message in a datagram of its own after each view, as the server now runs. Before 9 December the bench's server sent no beat message, which the player acknowledges and which shows the server a view lost at a tick's end sooner. On the lab's `bad` home connection the bench froze 83 ms a minute without it and 9 with it (3 runs of 10 minutes each).

Their frozen time rests on few events. A one-minute run on the `bad`, `wifi` or `worst` network stalled 0 to 6 times, so a cell's figure moves with one stall more or less (`wifi` early in a game fell from 117 to 8 ms a minute between two sets of 3 runs, the model saying 106). The order on screen and its 99th percentile are the cells' firm figures; over the ten-minute runs (below) the model's frozen time comes within 2 times of the bench in all six client-server cells.

| Quantity | Cells | Median error (ms) | Median error (%) | Within 25 ms or 10 % |
|---|---|---|---|---|
| medians (beat delivery; an order to the screen for client-server) | 395 | 5.0 | 3.8 % | 95 % |
| 99th percentiles (the same) | 395 | 16.8 | 6.7 % | 70 % |
| order delay needed | 207 | 25.0 | 4.3 % | 65 % |
| traffic (datagrams a second per link; KB/s received for client-server) | 395 | 1.1 | 7.4 % | 100 % |

Time frozen, in the cells where either side froze 30 ms a minute or more (lockstep at order delays of 200 and 300 ms; one-off events left out):

| Setup | Cells | Median model / bench | Within 2 times |
|---|---|---|---|
| FAF retail | 116 | 1.16 | 97 (84 %) |
| Our engine + FAF's ICE adapter | 92 | 1.06 | 78 (85 %) |
| Native ICE | 73 | 1.08 | 54 (74 %) |
| Client-server | 65 | 1.13 | 35 (54 %) |
| Client-server, late game | 18 | 2.16 | 3 (17 %) |

![Model against bench: time frozen](../images/net-measurements/model_frozen.svg)

![Model against bench: medians](../images/net-measurements/model_p50.svg)

![Model against bench: 99th percentiles](../images/net-measurements/model_p99.svg)

![Model against bench: order delay needed](../images/net-measurements/model_lag_needed.svg)

![Model against bench: traffic](../images/net-measurements/model_traffic.svg)

Where the model and the bench part, and why:

- **Order delay needed** (64 % within 25 ms or 10 %): the bench's figure allows one pause in 10 minutes but each cell plays 3 minutes, so a single pause moves it by hundreds of ms (FAF retail on the bad network: 1,375 ms against the model's 750). The ten-minute runs below are the closer check.
- **Client-server freezes** (median 1.13; late in a game 2.16, within 2 times in 3 of 18 cells): most of the spread is from 3-minute cells with a few freezes each. Late in a game on wifi and bad, 43 of the ten-minute runs' 60 minutes have no freeze and a few minutes carry the rest. So a 3-minute cell mostly reads below the long-run mean the model gives.

  The bench's worst network says 526 ms a minute early in a game and 257 late against the model's 214 and 586. Over the ten-minute runs the model comes within 2 times in all six client-server cells, within 10 % in five (on the worst network 190 against 209 ms a minute early in a game and 570 against 577 late; on the bad network 129 against 129).

  A fixed display buffer of 2 to 5 beats (`net_ClientInterpTicks`) moves little on the worst network in either (the bench 17 to 317 ms a minute, the model 76 to 204). The setting is the least depth under the adaptive buffer (`InterpBuffer`'s `floorBeats`), which already holds about 4 beats there.

  Over ten-minute runs of the same setting (3 seeds of 10 minutes a cell on wifi, bad and worst), the model's frozen time comes within 2 times in all four cells where either side reaches 30 ms a minute: 67.9 against 101.2 ms a minute on the bad network at 2 beats, and on the worst network 191.9 against 166.1 at 2, 204.1 against 205.2 at 3 and 88.8 against 79.9 at 5. The delay after a click is within 4 % in all nine cells.
- **Client-server's delay after a click on the worst network** (826 against the bench's 808 ms; 862 against 846 before the server's beat message, 919 against 798 before the server's timeout copies, in the bench and in the model, and before the model's client acknowledged at once as the channel does). The model now takes the display's delay from the client's display code over its own views (in [The model](#the-model)). That brought the wifi cell from 264 to 235 against 226 and, in the lab's three worst-network games, the order on screen to 537, 762 and 537 against 534, 755 and 541 ms (496, 667 and 491 before). On the bench's worst network it is now 2 % high (15 % before), where the formula was 2 % low.
- **FAF retail on wifi** (2 % loss in runs of 3): in 3-minute cells the model needs 675 ms and the bench 400; over 30 minutes the bench needs 775 (below), so the 3-minute figure was short of pauses. Over those 30 minutes the model's frozen time at an order delay of 500 ms was 0.47 of the bench's. Over 12 more ten-minute runs it is 0.76 (96.6 against 127.0 ms a minute), 0.96 at 200 ms, 0.93 at 300 and 0.72 at 400, and the order delay needed 675 against 725 ms.

  These freezes come from beats whose first copy and first two resends are all lost: 41 in 145,191 in those 12 runs, 2.8 per 10,000, against 2.2 under the model's rules (0.8 to 3.5 from one simulated 100 minutes to the next). The bench's datagram log shows the engine's resends as the model has them: the first copy lost 1.81 % of the time (the model 1.8), the resend 110 ms later lost too 25.5 % (25.5), the one 330 ms later 6.1 % (6.7).

  With so few of them, one ten-minute run carries anywhere from 0.008 to 0.250 % of its beats 420 to 900 ms late, and the first three runs, at 0.20 %, sat at the top of that range.
- **A large order on a slow uplink**: the model is 1.4 to 2.9 times low for native ICE and our engine + FAF's ICE adapter, and has nothing for the client-server late game, which [problem 1](#problems-found) explains.

### Ten-minute runs

The 3-minute cells above can't tell one pause in 10 minutes from none, which is what the order delay needed allows. The `long` set plays 3 seeds of 10 minutes on the wifi, bad and worst networks, 30 minutes of play per cell (model / bench):

| Network | Setup | Order delay needed (ms) | Frozen at 500 ms (ms a minute) | Delivery or order on screen, 99 % (ms) |
|---|---|---|---|---|
| wifi | FAF retail | 675 / 775 | 96.6 / 203.4 | 303 / 238 |
| wifi | Our engine + FAF's ICE adapter | 325 / 400 | 0.9 / 9.3 | 209 / 196 |
| wifi | Native ICE | 250 / 250 | 0.0 / 0.0 | 107 / 117 |
| wifi | Client-server | | 70 / 75 (with made-up beats) | 484 / 375 |
| wifi | Client-server, late game | | 9.0 / 13.8 | 533 / 435 |
| bad | FAF retail | 750 / 950 | 543.7 / 724.6 | 336 / 388 |
| bad | Our engine + FAF's ICE adapter | 575 / 650 | 199.9 / 309.0 | 292 / 308 |
| bad | Native ICE | 300 / 300 | 0.0 / 1.4 | 135 / 182 |
| bad | Client-server | | 129 / 129 | 782 / 738 |
| bad | Client-server, late game | | 14.9 / 13.8 | 879 / 843 |
| worst | FAF retail | - / - | 4,814 / 4,657 | 928 / 938 |
| worst | Our engine + FAF's ICE adapter | 1,025 / 900 | 1,733 / 1,912 | 549 / 562 |
| worst | Native ICE | 250 / 250 | 0.0 / 0.0 | 215 / 218 |
| worst | Client-server | | 190 / 209 | 1,241 / 1,292 |
| worst | Client-server, late game | | 570 / 577 | 1,363 / 1,408 |

- **The order delay needed settles.** FAF retail on the bad network needed 1,375 ms in the 3-minute cells and 950 in 30 minutes, against the model's 750; on wifi 400 in 3 minutes and 775 in 30, against 675. Native ICE's cells match the model on all three networks. Every lockstep cell is within 200 ms of the model; where the two differ, the bench needs more in all but one (our engine + FAF's ICE adapter on the worst network, 900 against 1,025).
- **Freezes agree within 2 times in every cell** where either side passes 30 ms a minute, client-server included. FAF retail on wifi gave 0.47 of the bench (96.6 against 203.4 ms a minute) on these 30 minutes and 0.76 on 120 (above); the model is also low, within 2 times, for the shipped resend timing on the bad network (0.75). Client-server's six cells come within 0.65 to 1.08 of the bench (wifi late in a game the lowest).

## Problems found

1. **A large order on a slow uplink makes a client-server player's channel resend it many times over.** On a 256 kbit/s uplink (32 KB/s), a 44,891-byte order takes about 1.4 s to leave. The player's channel counts its datagrams lost when their acknowledgements don't come back within its resend timeout (about 130 ms), though they are only waiting in the uplink's queue, and sends them again, behind the rest.

   Each resend lengthens the queue, and the player's acknowledgements of the server's views wait behind all of it, so the server stops getting acknowledgements and its views stall.

   In a late game (views of 10,000 bytes), 7 of 8 one-minute bench runs went this way. The player counted 128 to 609 of its own datagrams lost on a link that lost 0.5 %, resent 131 to 574 KB (3 to 13 times the order), and views arrived up to 3.3 to 13.8 s late, with orders on screen up to 9.4 s after the click (median of the minute). With no loss at all, 3 of 4 runs went this way. The one run in eight that stayed smooth resent nothing.

   The server's congestion window does not help (6 of 8 runs the same with `cc=1`), since the resends come from the player's side. A congestion window on the player's own channel (the bench's `clientcc=1`) removes it. In the same 8 runs no view came more than 1.4 s late, orders reached the screen after 260 to 344 ms (median of the minute), and the player resent at most 109 KB. The game client has it since 8 December (`net_ServerLinkCongestion`, on by default).

   Rerun with the window on and off (3 runs of the late game): frozen 290 against 6,297 ms a minute, the latest view 1.1 against 10.6 s late. Early in a game one run in three still resent 334 KB and held orders up to 12 s while the views stayed smooth. Those resends were not losses: in that run the uplink dropped 7 datagrams and the player's channel counted 328 lost.

   Each datagram's resend timeout ran from its own send. So every datagram that waited in the uplink's queue longer than a timeout (about 130 ms) behind others that kept being acknowledged was counted lost, sent again behind itself, and forgotten before its late acknowledgement could show the loss was spurious.

   Since 9 December the player's channel runs the timeout from the last acknowledgement that brought progress and counts only the oldest datagram lost per timeout, as TCP does (RFC 6298; `net_ServerLinkTimeoutFromAck`, on by default).

   Bench, 29 runs of each stage: 54-55 datagrams counted lost a run where the uplink dropped 5, and 54 KB resent, against 2 and under 1 KB; slowest orders 4,058-6,248 against 1,162-1,315 ms early in a game and 2,042-3,239 against 1,310-1,492 late; frozen 46 against 4 ms a minute early, 139 against 111 late; the `bad`, `wifi` and worst networks unchanged within their spread.

   The same rule on the server's side froze more on `wifi` and `bad` (0 against 36, 16 against 62 ms a minute early in a game), where its losses are real, so the server keeps its timeouts as they were. At ordinary loss (3 % steady, `bad`, `wifi`, 11 runs each) the order's median moved by 5 to 11 ms either way.

   In the lab, on a 256 kbit/s uplink with heavy orders over 10 minutes (two games each), the window froze 15 and 17 ms a minute against 115 and 16 without, with orders' 99th percentile at 1,255 and 1,244 against 1,427 and 1,631 ms. The model has no term for it: it predicts the order's own 1.5 s wait and nothing after. The same resends are the likely reason the slow-uplink figures of native ICE and our engine + FAF's ICE adapter are 1.4 and 2.9 times the model's.
2. **Client-server's resend timeout doubles through a run of losses.** When a run of losses outlasts the resend timeout, the resend is lost in the same run, and each further timeout waits twice as long (up to 64 times) until an acknowledgement of something new comes back (`NetChannel.cpp`, the backoff). Recovery times on the bench cluster at 100, 165, 260, 365 and 465 ms.

   On 10 minutes of 10 % loss in runs of 3 this freezes the picture 356 ms a minute (bench; the model 252, the average of five simulated hours), on 6 % in runs of 3, 248 (172). Since 8 December the server copies each such resend once, 20 ms after it, unless it is acknowledged by then (`--timeout-copy-ms`, 20 by default; 0 turns it off). So a resend lost in the same run gets a second try a gap later instead of after the doubled timeout.

   The model predicted it first (25 to 30 % less frozen time on losses in runs, 81 % less on the worst network). In the lab's 5-minute games with copies against none the picture froze 381 against 540 ms a minute at 8 % loss in runs of 4, 411 against 544 at 12 %, 9 against 122 on the worst network and 103 against 117 on wifi. On the bench, 15 runs of 60 s on 8 networks early and late in a game, it was lower in 12 of the 13 cells that froze, 1,810 against 2,496 ms a minute summed.

   The copies cost datagrams only after a timeout, up to about a third of the resent bytes late in a game at 10 % loss, and the wifi late game's 99th percentile of orders rose from 433 to 473 ms.
3. **After an outage, client-server catches up by running fast.** After 3 s with no connection, the orders given during the outage reach the screen up to 5.5 s after the click (99th percentile of the minute). The display then runs up to 15 % fast, gaining about 0.115 s a second, until it is back at its usual distance behind the server about 25 s later. Lockstep freezes for the outage and then goes on at its usual pace.

![Client-server after a 3 s outage](../images/net-measurements/outage_catchup.svg)

4. **Client-server's views waited for loss detection where native ICE repeats.** Native ICE's game channel sends each new range of its stream up to 5 more times while it is unacked (`net_GameChannelRepeats`). So a lost datagram is nearly always covered by a copy already on its way.

   The server's channel to each player had the same mechanism off. Every lost datagram of a view waited for the channel to find the loss and resend it, and every view behind it waited too, which the client covered with made-up beats or a deeper buffer. The model, given 2 repeats on the server's channel, predicted orders on screen 5-395 ms sooner on the lossy networks (most on the worst one) and the picture frozen far less.

   Since 9 December the server repeats each new range of a player's view stream up to 2 times while unacked (30 ms after it was sent, then 60 ms later; `--view-repeats`), only while no more than 64 KB is in flight, for 10 s after each datagram counted lost and while at least 1 % of the last 256 datagrams were lost. Bench, 6-8 runs of 60 s a cell, the player's window on:

   | Network, stage | Order on screen, median (ms) | Frozen (ms a minute) | Made-up beats a minute | Server's bytes to the player (KB/s) |
   |---|---|---|---|---|
   | `wifi`, early | 232 / 220 | 22 / 0 | 7.7 / 4.5 | 12.0 / 21.0 |
   | `bad`, early | 436 / 342 | 93 / 20 | 13.3 / 6.8 | 12.1 / 32.0 |
   | `bad`, late | 563 / 432 | 0 / 25 | 8.0 / 9.3 | 108.1 / 272.7 |
   | worst, early | 797 / 480 | 120 / 28 | 9.0 / 1.2 | 12.1 / 33.1 |
   | worst, late | 954 / 640 | 512 / 142 | 28.8 / 10.7 | 109.4 / 301.5 |
   | 10 % loss in runs of 3, late | 573 / 377 | 82 / 0 | 12.3 / 1.0 | 125.0 / 320.8 |
   | `typical`, late | 293 / 254 | 0 / 0 | 0.0 / 0.7 | 104.5 / 123.3 |

   (without / with the repeats; the first set of 8 runs a cell gave the same picture, `bad` late 564 against 350 ms with repeats always on.) A cap of 16 KB barely acts late in a game, where 10 KB views keep more than that in flight. Repeats for 3 s after each loss gave about the same gains at the most bytes (the typical network late 228 KB/s). A 2 % threshold gave more bytes than 1 % on the typical network (196 against 123 KB/s late) but fewer on `wifi` (143 against 173). Native ICE's orders take 551-563 ms on these networks in the model, so with the repeats client-server shows a click sooner everywhere but the worst network late in a game. The cost falls on the server's upload while a player loses packets: about 2.5-3 times that player's bytes.

   In the lab, four players on the dedicated server for 5 minutes, the same network on every home connection, the repeats off (`--view-repeats 0`) against the default, two seeds each (no delay to the server; on the 5 % network a 100 ms round trip to it, since netem's jitter needs a delay under it):

   | Network, seed | Order on screen, median (ms) | 99th percentile (ms) | Frozen (ms a minute) | Server's bytes to each player (KB/s) |
   |---|---|---|---|---|
   | `wifi`, 1 | 204 / 195 | 356 / 362 | 20.6 / 0.0 | 11.0 / 15.3 |
   | `wifi`, 2 | 227 / 204 | 601 / 290 | 72.6 / 4.5 | 10.5 / 14.2 |
   | `bad`, 1 | 350 / 231 | 467 / 376 | 10.7 / 16.1 | 10.1 / 20.5 |
   | `bad`, 2 | 354 / 243 | 480 / 385 | 14.3 / 1.8 | 10.3 / 19.6 |
   | worst, 1 | 526 / 305 | 861 / 586 | 13.4 / 0.9 | 11.0 / 25.1 |
   | worst, 2 | 537 / 315 | 771 / 590 | 18.8 / 6.3 | 11.2 / 23.2 |
   | 5 % loss, 1 | 370 / 272 | 535 / 436 | 13.4 / 0.0 | 10.7 / 26.8 |
   | 5 % loss, 2 | 377 / 271 | 528 / 439 | 0.9 / 0.0 | 10.4 / 26.3 |

   (without / with the repeats.) With them an order reached the screen sooner in all eight pairs, 9 to 23 ms on `wifi`, 111 to 119 on `bad`, 221 to 222 on the worst network and 98 to 106 at 5 % loss, and its 99th percentile was lower in seven. Time frozen fell from 164.7 to 29.6 ms a minute summed over the eight; the one pair that froze more, `bad` seed 1 (10.7 against 16.1), is within what one game to the next does at so few freezes (its second seed 14.3 against 1.8). The server sent each player 1.4 to 2.5 times the bytes.

   A player whose downlink is slower than the repeats make the stream loses with them. A slow line's router queues what it can't carry and drops the rest; the drops count as loss, keep the repeats on, and the repeats' bytes fill the queue further.

   On the bench, with the player's downlink limited and a drop-tail queue in front of it (`downbandwidth`, `downqueue`), the repeats as first shipped made every one of 18 cells worse (3 networks, downlinks of 128 kbit/s to 3 Mbit/s, queues of 100-300 ms, 6 runs of 60 s). The typical network late in a game at 1.5 Mbit/s gave 474 against 972 ms to the screen and 341 against 15,583 queue drops a minute, `bad` early at 128 kbit/s 749 against 4,792 ms. Loss is what tells the two kinds of link apart.

   With the repeats on, the share of the server's datagrams lost went from 4-7.5 % to 45-71 % on every slow downlink and stayed where it was without a cap (the worst network early 4.1 against 4.5 %, `bad` late 3.0 against 3.0 %). The RTT does not. On the worst network it rises 7-12 ms with the repeats and no queue at all, so limits on the RTT (above its lowest, or risen since the repeats came on, at 25-60 ms) stopped them in every worst-network run and lost that network's gains.

   Since 9 December the repeats stop when the recent loss rose more than 20 points above its level while they were on (`--view-repeat-max-loss-rise`). The recent loss is the share lost of the last 256 datagrams, taken over those resolved at least two of the link's shortest round trips ago (250 ms at least) and leaving out the ones a late acknowledgement has shown were only late (`lossRecentConfirmed`).

   A game's first state, some 130 KB sent at once, arrives shuffled even on a link with 5 ms of jitter, and the server counts about half of it lost within a round trip, before the late acknowledgements come (within 100-200 ms in the tests). Read at once, those losses stopped the repeats in the first 5 s of the lab games (21 stops in 8 games). The wait is no longer because a slow line's window of 256 datagrams spans only 0.5-2 s, and the shortest round trip because a queue the repeats fill lengthens the others.

   The wait costs a slow line about a quarter of a second more of a filled queue before the stop: at 128 kbit/s early in a game the orders took 700-1,026 ms (median) against 575-777 when the losses were read at once. The level is taken when they come on, over the whole window as it stands, and follows the loss down over about 3 s and up over about 30 s. So a first reading from a few datagrams fades and a link that loses more over minutes moves it, while a queue filling in seconds stands out.

   They then stay off for a minute, twice as long after each stop that comes soon after they were back, up to 16 minutes (`--view-repeat-stop-ms`, `--view-repeat-stop-max-ms`): a household's other traffic can free the line again, and trying again costs one filled queue.

   Five seconds after a stop the limit looks again. If over 256 datagrams sent without the repeats the loss stays more than 10 points above that level and has not fallen 20 points below the loss at the stop, the loss is the link's own and the repeats come back at once.

   At 5 or 10 points and with a level taken once, the limit also stopped the repeats on lossy links without a queue (at 10 points in 6 of 36 runs). At 20 points as now, in none of 84 runs of `wifi`, `bad`, the worst network, 12-20 % steady loss and a network that reorders (100 ms of jitter on 30 ms, 1 % loss), and at least once in each of the 54 slow-downlink runs (two or three times in 14 of the 18 at 1 Mbit/s, where the views alone overflow the line and the look after the first stop let the repeats back). Orders on screen, median (ms), without the repeats / with them always / with the limit (6 runs of 60 s a cell, the long runs 2 of 25 minutes):

   | Network | Downlink of the player | Without | Always | With the limit | Stops a run |
   |---|---|---|---|---|---|
   | `typical` | 1.5 Mbit/s, 100 ms queue, late | 474 | 970 | 558 | 1 |
   | `wifi` | 1.5 Mbit/s, 100 ms queue, late | 484 | 1,035 | 595 | 1 |
   | `bad` | 1.5 Mbit/s, 100 ms queue, late | 742 | 1,230 | 831 | 1 |
   | `typical` | 1 Mbit/s, 200 ms queue, late | 857 | 2,101 | 1,325 | 1-2 |
   | `typical` | 128 kbit/s, 200 ms queue, early | 438 | 2,898 | 700 | 1 |
   | `bad` | 128 kbit/s, 200 ms queue, early | 749 | 4,246 | 1,026 | 1 |
   | `typical` | 1.5 Mbit/s, 100 ms queue, late, 25 minutes | 486 | 976 | 500 | 5 |
   | `typical` | 1.5 Mbit/s, 1.5 s queue, late | 388 | 1,062 | 1,067 | 0 |
   | `wifi` | no cap, late | 294 | 243 | 250 | 0 |
   | `bad` | no cap, late | 568 | 428 | 405 | 0 |
   | worst | no cap, early | 804 | 483 | 484 | 0 |
   | worst | no cap, late | 966 | 747 | 679 | 0 |
   | 12 % steady loss | no cap, late | 414 | 276 | 286 | 0 |
   | 20 % steady loss | no cap, late | 536 | 302 | 304 | 0 |
   | 12 % loss in runs of 4 | no cap, late | 477 | 353 | 451 | 1-2 |
   | 3 s outage at 30 s | no cap, late | 370 | 337 | 322 | 1 |

   Two cases it does not cover. A deep router buffer (1.5 s at 1.5 Mbit/s) holds what the repeats add instead of dropping it. So the loss never rises and the limit never acts: the delay is what grows, the same as with the repeats always on, and the cap on what they keep in flight (`--view-repeat-max-kb`, 64 KB) is what bounds it. And loss in runs of 4 at 12 % swings the share of 256 datagrams so far that the limit stops the repeats once or twice a minute late in a game, the share at the stop reading so high that the loss without them looks like a fall. That link then gets what the server gave it before the repeats. What is left elsewhere is the one filled queue before the limit acts, which weighs most where the views alone fill the line (1 Mbit/s late in a game) and in a run of 60 s.

   In the lab with the limit (the same games as above, and two more networks: a player's downlink of 128 or 256 kbit/s with a 200 ms router queue and 1 % loss, `tools/netcompare` profiles `down128` and `down256`; medians of the order on screen, ms, without the repeats / with them always / with the limit, two seeds each):

   | Network | Without | Always | With the limit | Stops a game (4 players) |
   |---|---|---|---|---|
   | `wifi` | 204, 227 | 195, 204 | 185, 196 | 0, 0 |
   | `bad` | 350, 354 | 231, 243 | 248, 250 | 0, 0 |
   | worst | 526, 537 | 305, 315 | 322, 314 | 0, 0 |
   | 5 % loss | 370, 377 | 272, 271 | 272, 279 | 0, 0 |
   | 128 kbit/s downlink | 506, 523 | 1,745, 1,923 | 571, 602 | 14, 14 |
   | 256 kbit/s downlink | 217, 213 | 428, 423 | 318, 320 | 11, 8 |

   Read at once, the loss had stopped the repeats 21 times in the same 8 games on lossy networks, all in their first seconds. At 128 kbit/s the line cannot carry the game's views even without the repeats late in a game (frozen 4,192 and 8,757 ms a minute without them, 20,251 and 20,912 with them always, 6,879 and 4,682 with the limit).

   At 256 kbit/s it carries the views but not three copies of them, and the limit closes about half the gap: each stop lasts a minute and longer, and every time the repeats come back they fill the queue once more before the next.

   Native ICE's game channel repeats its own stream all the time (`net_GameChannelRepeats`, 5) and has no such limit, and needs none on these lines. On the bench, with one of four players on a 128 kbit/s downlink with a 200 ms queue shared by its three peers (`downbandwidth=128 downqueue=200`, `carrier=channel players=4`, 3 runs of 60 s a cell), the queue dropped nothing in any run. That player received 96-117 kbit/s with the repeats and 36-39 without, and its beats were still readier with them (99th percentile on `bad` 313 against 487 ms, on a 120 ms one-way link 210 against 473, none later than 500 ms against 5 a run on `bad`). The line costs 7-26 ms at the median over an uncapped one.
5. **Client-server slid teleported build effects across the map.** Lockstep draws each beat from an entity's last transform to its current one. A warp in the sim (`Entity::Warp`, 0x00679210) moves the entity's coordinates on twice, so its last transform is the new spot and nothing slides. The server's views carried only the current position, and the client drew the beat from where it showed the entity before, so every warp slid across the screen over one beat.

   A late view made it worse: the client's made-up beat carried the jump on as motion. The build effects warp all the time. The end points of engineers' build beams move to random spots on the unit being built. Each UEF engineer keeps one build drone, warps it to the corner of each building it starts, and gives it a speed in the same tick, so the drone's last transform is the warp point, not the spot it left.

   In a game against the server on a lossy link (3 % of the server's datagrams lost in runs of 2, 80 ± 30 ms of delay, fog of war explored), the window logged 40 one-beat steps longer than 8 units (an aircraft moves about 3) before it stopped logging them, all on build beam end points and build drones, the longest 72.8 units. Since 9 December a changed position in a view carries a jump bit: the server keeps where each entity stood at its last update, and a beat that starts anywhere else is a jump.

   The record then also carries where the beat started, when that is not where it ended (the drone's warp point). The client draws the beat from there, as lockstep does. The same game again:

   | Version | Steps over 8 units in one beat | Jumps drawn at once | Of them on units | Desyncs |
   |---|---|---|---|---|
   | Before | 40 logged, then the log stopped (8.1 to 72.8 units) | none | none | 0 |
   | Jump bit, last transform equal to current only | 20 (12.6 to 149.6 units, all on build drones) | not counted | not counted | 0 |
   | Jump bit, any beat that starts away from the last update | 0 | 14,989 | 0 | 0 |

   Units take the same path, so none of them flagged in 12 minutes says ordinary motion isn't taken for a jump. A changed position costs one more bit, a jump two, and a drone's jump also the three coordinates of its start.

## Why replays can't tell the difference

A lockstep game runs the whole simulation on every client, and only orders travel. A replay file holds the game's setup and that stream of orders, and playing it back reads the stream from the file (`CReplayClient`); no connection is opened. Everything here changes when and how the orders' bytes travel between players, never what a beat holds, so a replay recorded with any of these settings plays on any build. The order delay (`net_Lag`) decides how far ahead of its turn a beat is sent; the beat an order runs in is still recorded as it happened.

## Two-client games

Two of our x64 clients in native mode on one machine, both armies handed to M28AI at its hardest, 8 minutes of play on scfa_re_lockstep, the link shaped by mpemu (`shaping: links`) from the start of play. "Before" set the shipped values (`net_FlushBeats=0;net_LagAuto=0;net_GameChannel=0;net_MaxSendRate=2048;net_MaxBacklog=2048;net_FastRetransmit=0`, which is native ICE as it was before this work, carrying the shipped packets); "after" used the defaults. The clients logged every pause (`net_LogShownBeatMs=150`), every late beat (`net_LogBeatWaitMs=150`) and, every 100 beats, how long beats took from being sent to being on screen. Each game's recording was then played back in headless.

| Game (played 2026-11-17/18) | Link | Network code | Pauses (client 1 / 2) | Time paused | Beats that waited 150 ms or more for the other player | Beat sent to on screen, median |
|---|---|---|---|---|---|---|
| Before, 22:26 | typical | native ICE before this work | 37 / 24 | 6.4 / 4.4 s | 18 / 26 | 506 / 507 ms |
| After, 00:13 | typical | native ICE | 19 / 21 | 3.3 / 3.7 s | 28 / 27 | 504 / 504 ms |
| Before, 22:43 | bad | native ICE before this work | 18 / 20 | 3.0 / 3.7 s | 165 / 165 | 506 / 504 ms |
| After, 00:21 | bad | native ICE | 21 / 16 | 3.7 / 3.0 s | 86 / 128 | 505 / 506 ms |

Pauses and waits leave out the first 100 beats (loading and the first frames). Every game reached beat 4,500 to 4,630 without a desync, and every recording plays back in headless with every checksum matching to its last beat. Two clients and two AI armies on one machine make the simulation itself late now and then, and at the shipped 500 ms order delay both carriers cover these two links, so most of the pauses left are the machine's, not the network's. On the bad link, beats that waited on the other player fell from 165 to 86 and 128 a game.

Three more games checked other kinds of player:

- **Our released x86 build and this one** (2026.11.001-stable, through mpemu's relay on the typical link, M28AI, the shipped connection since neither end runs native links): no desync to beat 4,510.
- **A player on the retail exe and ours** (the shipped exe, x86, through mpemu's relay on the typical link): the link carried the game, with this side on the new send settings, until the two desynced at beat 1,400. The same game with every send change switched off on this side desynced as well, at beat 1,200, so the desync comes from that exe meeting FAF game version 3841's data, not from how the beats travelled. A third game sent the retail player a 44,891-byte test order at beat 300 at the new rate (`net_TestBurstBeat=300`, `net_TestBurstBytes=44891`): the beats after it arrived 194 to 205 ms after the ones before them, where the shipped rate held them for about 21 s.
- **An older build of ours and this one** (the playable exe from 2026-11-13, natively on the typical link). Both fell back to native ICE as it was before this work, and play went on until a desync at beat 1,800 that the older exe's own log explains (it predates the simulation patches for FAF game version 3841).

## A player back after a crash

Games started as the in-game launcher starts them, on one machine with native links and FAF game version 3841's data, M28AI at its hardest on every army (tools/scenarios, `2p-return-launcher` and its variants, 29 December 2026). One game is killed after four minutes and started again 20 s later with nothing about the match on its command line; it finds its match, takes its seat back and plays on for four minutes. In the four-player game every player also gave factory orders and script orders that change what the checksums cover.

| Game | Killed | Back at beat, played to | The save on the staying player | From asking for the seat to loading the save | Checksum beats compared, after the return | Orders by the returned player and the others after the return |
|---|---|---|---|---|---|---|
| 2 players | a guest | 2,148, 4,125 | 127 MB, 9.5 MB packed, 1.5 s | 24 s | 40 | 2, 2 |
| 2 players | the host | 2,203, 4,366 | 128 MB, 9.6 MB packed, 1.3 s | 15 s | 42 | 2, 6 |
| 3 players | a guest | 2,160, 4,094 | 131 MB, 9.7 MB packed, 1.3 s | 27 s | 38 | 2, 2 |
| 4 players | the host | 2,252, 4,271 | 141 MB, 10.5 MB packed, 1.3 s | 16 s | 40 | 63, 240 |

In every game all players' replays hold the same orders at the same beats and the same checksum from every player at every compared beat, before and after the return. In November a return was seen to desync on this data; the likely cause, Lua tables that changed their order in a save, was fixed on 24 December (94327add4).

**What it costs a match in which nobody crashes.** Each player keeps the match's recording in memory, which is as large as its replay: of 400 FAF replays the median was 0.5 MB, one in ten was over 2.2 MB, and the largest was 5.0 MB. Beyond that it is one announcement and one key for each link. The save is only written when somebody comes back, and the staying players' game stands for the 1.3 to 1.5 s it takes. In a match with an older build of ours nothing opens: when one of three players was killed for good beside such a build, the others' game waited 175 s, ejected the player and went on in step, FAF's own rule for a 90 s disconnection delay.

## Not done, and why

- **Native ICE with players on another build or through FAF's ICE adapter.** Native ICE needs our engine at both ends of a link; with anyone else a link keeps the shipped packets with our engine's send settings. FAF's games still go through the adapter by default.
- **Less upload in large games.** Each lockstep player sends every beat to every other player, so upload grows with the player count (seven copies in a 4v4). Sending it once to a relay that copies it on needs a relay in every game, which peer-to-peer play doesn't have; the dedicated server already works that way.
- **Coming back after a drop, in every game.** It is on in FAF matches the game's own launcher runs (`net_LauncherRejoin`, [above](#a-player-back-after-a-crash)). Elsewhere `net_RejoinAccept` stays off by default, as nothing there remembers the match for the player.
- **Native ICE links that libjuice drops.** libjuice ends a working link when 30 s pass with no answer to its consent checks (one every 4 to 6 s, never resent). Under heavy loss on every connection the lab saw this end links that then took 5 to 12 s to come back, and not under the same loss in runs ([NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#problems-found)).
- **The order delay set from the network by default.** The bench shows most networks need far less than 500 ms. But the two automatic versions tried pulled the two clients' delays apart (each client sees only how late the other's beats arrive, not its own), so `net_LagAuto` stays a switch for good links. Doing better needs each player to hear how late its beats arrive at the others, through the shared peer announcement (`net_PeerFeatures`), which is off by default.
- **Compressing the stream with zstd, parity datagrams instead of repeats, sending each datagram on two paths, priority marks (DSCP).** A beat is tens of bytes, so headers and repeats make up the bytes on the wire. Each of these would save or gain little for its cost, and none was measured.
- **IPv6 between players.** Peer-to-peer links stay IPv4; the dedicated server takes IPv6.

## Method

### The bench: real connections, simulated network

`scfa_netbench` (`tests/net/NetBench.cpp`) runs the game's real network code in one process, joined by in-process links that add one-way latency, jitter (uniform, order kept), loss (independent, or in runs of `burst` datagrams on average), an uplink bandwidth and outages:

- **FAF retail and our engine + FAF's ICE adapter** (`carrier=plain`): two of the game's `CNetUDPConnector`s with the setup's settings. Each player sends a beat every 100 ms as the game's issue thread does: each order its own message (a Poisson count at 120 actions a minute, 1 to 12 unit ids and a target each), a 20-byte checksum, then the beat's end. The other player times each beat's end as its dispatch delivers it.
- **Native ICE** (`carrier=channel`): the same beats on two `NetChannel`s with native ICE's settings.
- **Client-server** (`carrier=server`): a server `NetChannel` sending views of log-normal size (1,000 or 10,000 bytes on average, as the server's compressed stream carries them) every 100 ms, each followed by the server's beat message in a datagram of its own (as the game server sends it; `beatmsg=none` leaves it out, as the bench did before 9 December), and a player's `NetChannel` and display code. The client's own buffer, made-up beats and clock decide when each beat is shown. The player sends orders up at the same rate as above. The server's simulation time is left out.

Each run is 60 s of beats and every cell is 3 seeds, 6 runs at a time, on a home high-performance server (Linux, the Linux release build, in a container held to 8 cores). `tools/netbench/run.py` runs the sets: `base` (the networks below × the four setups and the three send settings), `grid` (the model's check grid: one-way 20, 60 or 120 ms, loss 0 to 10 %, alone or in runs of 3), `sweeps` (the tables above) and `long` (10-minute runs on wifi, bad and worst).

| Network | One way | Jitter | Loss | Other |
|---|---|---|---|---|
| lan | 1 ms | ±0.5 ms | 0 | |
| good | 20 ms | ±3 ms | 0.1 % | |
| typical | 40 ms | ±10 ms | 0.5 % | |
| wifi | 30 ms | ±25 ms | 2 %, in runs of 3 | |
| bad | 80 ms | ±30 ms | 3 %, in runs of 2 | |
| worst | 150 ms | ±50 ms | 5 % | |
| order-burst | 40 ms | ±10 ms | 0.5 % | one 44,891-byte order at 20 s (a large order from replay 27039808) |
| slow-uplink | 40 ms | ±10 ms | 0.5 % | the same order on a 256 kbit/s uplink |
| outage | 40 ms | ±10 ms | 0.5 % | 3 s with nothing getting through either way, at 30 s |

### From delivery times to freezes

The bench records when each beat (lockstep) or view (client-server) arrived. Lockstep freezes come from those arrival times through the game's pacing, the recursion in [The model](#lockstep-faf-retail-our-engine--fafs-ice-adapter-native-ice), so the bench and the model count them the same way: per minute of beats. Client-server freezes come from the moments the client's display showed a real beat, after the first 20 s, as the lab counts them.

## Repeating the runs

The bench ran on 2026-12-06/07 from branch `feat/netcompare-529`; the model was checked against it again on 2026-12-08 after the fixes to its channel rules (see [NETWORK_COMPARISON.md](NETWORK_COMPARISON.md#the-model-against-the-lab)).

```bash
# The bench and the model (Linux; on Windows the targets are the same). By hand: no command builds them. The model's own
# tests are scfa_netmodel_tests, which run with all others.
cmake --build --preset linux-clang-x64-release --target scfa_netbench scfa_netmodel
B=build/linux-clang-x64-release/scfa_netbench
M=build/linux-clang-x64-release/netmodel-tool/scfa_netmodel
for S in base grid sweeps; do
  python3 tools/netbench/run.py --bench $B --out bench-$S.jsonl --set $S --seeds 3 --jobs 6
done
python3 tools/netbench/run.py --bench $B --out bench-long.jsonl --set long --seeds 3 --seconds 600 --jobs 6
# The model's prediction for every bench cell.
python3 -c 'import json,sys; sys.path.insert(0,"tools/netbench"); import run; json.dump(run.PROFILES, open("profiles.json","w"))'
for S in base grid sweeps; do
  # The stored bench predates the channel's reordering reset and the DATA copies' default (both 2026-12-07): give its
  # rows those builds' values. A bench made now needs neither option.
  $M check bench-$S.jsonl --profiles profiles.json --out model-$S.json --display $B --reorder-persist 0 --convar net_DuplicateGapMs=0
done
# Tables and charts (the charts above are docs/images/net-measurements/).
python3 tools/netbench/fourway.py --model model-base.json model-grid.json model-sweeps.json \
    --runs bench-base.jsonl bench-grid.jsonl bench-sweeps.jsonl --images docs/images/net-measurements --tables tables.md
# One prediction by hand, e.g. native ICE on the bad network at the shipped order delay:
$M predict setup=channel latency=80 jitter=30 loss=0.03 burst=2 lag=500 --json
# One bench run by hand, e.g. the slow uplink in a client-server late game:
$B seconds=60 carrier=server view=10000 latency=40 jitter=10 loss=0.005 bandwidth=256 burstat=20 burstbytes=44891
```
