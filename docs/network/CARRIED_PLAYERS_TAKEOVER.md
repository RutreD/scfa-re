# Carried players: a carried player becomes a simulating one

In a game where only some players' PCs simulate (issue #717), a carried player's PC gets views from a simulating player and sends its orders through it. When a simulating player leaves, the game should not shrink for good: a carried player's PC takes a seat among the simulating players and simulates from then on (issue #725). This page says how that works, what was measured, and what is not done.

It exists in the lab player only (`headless --live-match`, built with `SCFA_HEADLESS_LIVE=ON` on Linux; on Windows the target `headless_live`; or the game's own exe on Windows, Linux and macOS, started with the same switches). A game window does not offer it yet.

## Summary

- Two simulating and two carried players; one simulating player's process ends mid-game. The other ejects it and serves both carried players. One carried player then asks for its seat, gets a save, loads it and simulates. The game goes on with two simulating players, the other carried player keeps playing, and both recordings play back with every checksum matching.
- Every player waits once while the seat is taken: 9.2 s at the simulating player and 9.7 s at the carried player in a 45-second-old game with eight commanders (save 99.8 MB, 6.6 MB packed). Most of it is the save going over the link at 1 MB/s (`net_RejoinSendRate`): sent at 8 MB/s the wait was 3.9 s.
- A player that is given its seat and then disappears costs the others one wait (the limit a simulating player sets, 20 s in the run here) and stays carried.
- The carried player that takes the seat needs no restart of the game for the others. Its own PC starts a second process here; one process that goes from showing views to simulating is not built.

## How it works

1. **A seat is kept for every carried player at launch.** A lockstep game has one client seat per simulating player. A game with carried players also has one seat per carried player, which counts as left from the first beat and has no command source, so the game does not wait for it. The match file's `MatchSeatKeys` gives the public half of each such seat's key (`headless --make-seat-key` makes a key file and prints it).
2. **The player asks for its seat.** Its PC connects over UDP to the game port of each simulating player it knows (`--live-takeover-port` there, `--live-takeover-from` here) and proves the seat's key, as a player who rejoins a game proves theirs. A simulating player offers a kept seat only when every simulating player announced the `Takeover` peer feature ([PEER_FEATURES.md](../modding/PEER_FEATURES.md)).
3. **One simulating player names the beat.** The first player in the asker's list is the one asked for the save. It picks the first beat it has not ended, B, and tells the other simulating players on the ordered game link (`TakeoverAdmit`: seat, command source, beat). From then on every simulating player treats the seat as a player again whose stream starts with beat B, so the game runs to the end of beat `B - 1` and waits there.
4. **The save is made while the game waits.** The asked player saves the game at beat `B - 1` and sends the recording so far, the save, and a roster: who plays, who has left, who is being ejected and from which beat, which players are still carried, the game speed. The other simulating players send what they have issued from beat B on.
5. **The player loads the save and plays beat B.** Its game builds the client seats from the roster and the recording's header, loads the save, and issues its first beat. At beat B every simulating player gives the seat the player's command source and stops taking that player's orders from the player that carried it. The game goes on.
6. **Its replay is whole.** The player's recording starts with the recording it was sent and goes on from beat B, so it holds the game from the first beat.

## What keeps the players' games the same

- The seat's command source changes hands at one beat that every simulating player reads before its own stream gets there. Orders the player gave as a carried player are taken until the simulating player that carried it has issued beat `B - 1`; later ones are dropped until the player's own game gives them.
- A seat that ends before it plays beat B leaves its player carried, and nothing in the game changes. Whether it plays the beat is decided as for any player that is leaving: from the last beat every player holds of it. In the lab a simulating player ejects such a seat after `--live-takeover-seconds` (default 120), or when another simulating player has asked to eject it.
- The player asked for the save refuses when a player that is leaving still has beats to play from B on: the asker has no copy of those beats. The seat is ejected again, its player stays carried and may ask again.
- The order-stream check ([PEER_FEATURES.md](../modding/PEER_FEATURES.md), `OrderStreamCheck`) restarts for the seat at the admission. The player that took the seat runs without that check, because it has not seen the streams from the first beat.

## Measurements

One machine, loopback, Linux x64, `tools/netcompare/takeover.sh`: four players and four AIs on Seton's Clutch, 1,500 beats, orders from `tools/netcompare/schedule.py`. Players 1001 and 1002 simulate; 1003 is carried by 1001 and 1004 by 1002 (test players).

| Run | Seat's first beat | Save, packed | Save there after the ask | Wait, simulating player | Wait, carried player | Result |
|---|---|---|---|---|---|---|
| 1002 quits at beat 400, 1003 takes its seat | 443 | 6.6 MB | 7.3 s | 9.2 s | 9.7 s | 1001 and 1003 simulate to beat 1,500 with no checksum mismatch; their recordings are the same file and play back with none; carried 1004: 1,505 views, 189 checks, 0 mismatches, 153 orders applied |
| the same, save sent at 8 MB/s | 442 | 6.6 MB | 2.0 s | 3.9 s | 4.4 s | as above |
| nobody quits, 1003 asks both at beat 300 | 364 | 6.5 MB | 5.3 s | 7.2 s | 7.7 s | 1001, 1002 and 1003 simulate to beat 1,500 with no checksum mismatch; all three recordings play back with none |
| 1001, 1002 and 1004 simulate with the state vote of issue #723 on, 1003 asks all three at beat 300 | 365 | 6.5 MB | 4.8 s | 6.7 s | | four simulating players to beat 1,500 with no checksum mismatch; all four recordings play back with none |
| a 12,000-beat game: 1002 quits at beat 11,000 (18 minutes in), 1003 takes its seat | 11,043 | 12.4 MB | 14.2 s | 17.0 s | 17.5 s | 1001 and 1003 simulate to beat 12,000 with no checksum mismatch; their recordings are the same file and play back with none; carried 1004: 1,501 checks, 0 mismatches, 1,094 orders applied |
| 1002 quits, and the process that takes the seat is killed as it is admitted | 443 | | | 19.6 s | 20.1 s | 1001 ejects the seat at the 20 s limit set for this run and plays on; 1003 stays carried and 134 orders it gave afterwards were applied; 1001's recording plays back with no mismatch |

The wait is one pause for everyone. In the first run it had two parts, by the logs. From the ask to the save having arrived took 7.3 s: the key proof, the game running on to beat `B - 1`, 0.8 s to make the save of 99.8 MB and pack it, and the rest to send it at `net_RejoinSendRate`, 1 MB/s by default. Then came the load. The second run shows how much of it is the transfer: with the rate at 8 MB/s the same pause is 3.9 s. In the runs where 1002 quits, every player also waited 3 s before that for the player that had gone (`--live-eject-seconds 3`).

The late run shows how the pause grows with the game. Eighteen minutes in, the save is 173.7 MB, 12.4 MB packed, and takes 1.4 s to make; sending it at 1 MB/s is most of the 17.0 s. It is the same four players and four AIs, so it is a long game more than a heavy one: the test player's view held 38,931 entities at the end.

## What this does not show

- A heavy game. The late run is 18 minutes old with four AIs; an eight-player game an hour in has a larger save, and the transfer and the load grow with it.
- A real connection. The save crossed loopback; a player's upload below `net_RejoinSendRate` makes the wait longer.
- The game exe. Hosting carried players and taking a seat are in the lab player only, and the lab's link for the seat is plain UDP, not the ICE link a P2P game uses.
- The state vote after a takeover. With three simulating players the vote was on while the seat was taken and no game differed, so no vote was settled with the new player in it.
- Two carried players asking two different simulating players in the same moment. Each would name a beat for its seat, and the simulating players take one admission at a time.
- A player that takes a seat and then serves carried players itself. Until it does, the carried players that are left have one simulating player less to fall back on.
- Who takes the seat and who sends the save. Here a player's process is started by hand and asks the first simulating player it is given; the game choosing the fastest carried PC, and the simulating player with the fewest carried players making the save, is not built.
- A save crossing operating systems or builds. The player is refused unless it runs the same build with the same pointer size as the player it asks, so an x86 player can't take a seat from an x64 one; Windows to Linux was not tried.
- The player who left coming back as a carried player after its seat's game went on (`--live-keep-ejected` together with a takeover).

## What would shorten the wait

Sending the save while the game runs and naming the beat only once the player has loaded it would leave a pause of about the time the player needs to catch up from the save to the game. That needs the recording's tail to follow the save, as a rejoin has it, and is not built.

## Running it

```bash
cmake --preset linux-clang-x64-release -DSCFA_HEADLESS_LIVE=ON
cmake --build --preset linux-clang-x64-release --target headless scfa_server_probe
export BIN=build/linux-clang-x64-release DATA=<FAF game data>
bash tools/netcompare/takeover.sh runs/quit
MODE=both bash tools/netcompare/takeover.sh runs/both
MODE=dies bash tools/netcompare/takeover.sh runs/dies
RATE=8388608 bash tools/netcompare/takeover.sh runs/fast
MODE=three bash tools/netcompare/takeover.sh runs/three
bash tools/netcompare/takeover.sh runs/late 12000 11000
```

Each run prints what every player logged about the seat, the longest wait between two beats, and plays the recordings back.
