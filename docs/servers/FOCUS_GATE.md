# Focus gate

A game server runs one simulation and builds a view for every player from it, so the simulation must not depend on which army is watched. A player's own game builds its packets for its own army (the "focus army"), and the server has to compute the same game whatever focus it runs with. The focus gate checks that on recorded games. Run it with every change to the code of the simulation, and at every step of the server.

## Running it

```
scfa test release replays --views checksum
scfa test release replays 26902315 --views packets
```

It builds `headless`, the game without a window, gets the games and the files of their version, and plays each game several times: for nobody, as a server does, and once for each army. Without a number it plays the core set of the [PR replay check](../development/PR_REPLAY_CHECK.md). M28AI in the version of the recording comes by itself. Each game has two threads that help the simulation, as a server's has.

| `--views` | Compares on each beat | Games for each replay |
|---|---|---|
| `checksum` | the checksum of the simulation | one, and one for each army |
| `oracle` | that, and what a server would let each army see: every entity, whether it is sent and how it is shown | the same |
| `packets` | that, and what a server would send each army against what the army's own game builds: created units, updates, deletes | two for each army |

What headless publishes to its client (`--state-digests`) is not compared: that is filtered by the focus army on purpose.

## Reading the result

A line for each replay, then a sum:

```
26902315: the same for each of 2 armies, on 8191 beats
26930624: DIFFERS or was not compared; what its games wrote is in tmp/replays/release/views/26930624
  army 1: other packets on 31 beats from 500 on (deletes on 31)
1 of 2 replays are the same whoever watches, 8 games in 6:12
```

- **"The same"** means every beat that both games have. After the end of a recording the number of extra beats depends on how long the threads take, so beats that only one game has behind the last one of the other don't count. One that is missing before that counts as a difference.
- **"Differs"** names the first beat. The simulation, or what a server sends, depends on the army there; that is a fault to repair before merging.
- **"Not compared"** has the reason: a game that crashed or stopped before the end of its recording proves nothing, so the run fails for it too. With `oracle` so does a game in which `headless` itself found that a server would show an army something else than the simulation says, as two games that are wrong alike would agree.

The command ends with 0 only when every replay was compared and none differs. The files of a replay that differs stay: `headless.out` and `engine.log` of each game, and what was compared.

To see which records of a packet differ, start [the program](../../tools/replays/README.md) by hand with `views --compare packets --records 1`: it names them for each beat that the number divides. The files then take about 130 MB for each game of 14 minutes, so take a larger number for a long game.
