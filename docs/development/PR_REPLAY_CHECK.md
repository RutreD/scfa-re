# PR replay check

Replays to play back before opening a pull request that can change what the sim does, and how to read the result. The pull request template asks for the replay IDs you played and what each one did; using the replays below means every PR is checked against the same games and results can be compared across PRs.

Every replay here plays back on master with every recorded checksum matching, so a mismatch on your branch comes from your change. The sets are FAF game version 3841's, the version FAF plays now, picked from [Replay parity](../../.github/workflows/replay-parity.yml) run 50271385194 (every one played to game over, on a map the CI caches hold). Game version 3835's sets are kept below: [tests/replay_sets](../../tests/replay_sets/README.md) holds the original game's call hashes recorded on its core replays, and the replay check still plays those for it.

## Which replays

- **A PR that doesn't touch sim code:** none. UI and its Lua, rendering, audio, movies, lobby and network, replay controls, tools, other build files and documentation are shown to work by the PR's Evidence section ([What every pull request needs](../../CONTRIBUTING.md#what-every-pull-request-needs)).
- **A build change that changes the sim's machine code** counts as sim code, although no source changes: another compiler version, or other optimisation, floating-point or CPU options for it.
- **Core set:** required in full, on x64 and on x86, for any PR that touches sim code, shared containers included, one row per replay and architecture in the PR's Testing table. The `PR sim impact` check fails with fewer than 3 different replays on x64 or on x86. Eight games, 2 to 12 players, the built-in AI and two M28AI versions.
- **Extended set:** the core set plus ten longer or larger games. Run it as well for changes to pathfinding, formations, x87 math helpers, engine functions the AI scripts call, and sim worker threading, where past divergences only showed up late in long games ([Where divergences came from](RETAIL_REPLAY_PARITY.md#where-divergences-came-from)).
- **Performance switches:** play the core set with the switch on and with it off. Both runs must match ([Switches](../reference/SWITCHES.md)).
- **Server mode:** for a server-mode build, also run the [focus gate](../servers/FOCUS_GATE.md) on the core set, `scfa test release replays --views checksum`: the sim must give the same game whichever army it builds its view for.
- **Routing spy:** the Replay check workflow plays each replay on linux-x64 with one sim worker through the view bench with Lua routing and the spy; a replay whose routed `Sync` reaches a player it shouldn't fails with the verdict `spy` ([parity-data README](../../tools/parity-data/README.md)).

### Core set

| Replay | Map | Players | Length | M28AI |
|---|---|---|---|---|
| 28143496 | Open Palms | 2 | 14 min | |
| 28134984 | The Dark Heart | 2 | 15 min | |
| 28172409 | Debris | 4 | 20 min | |
| 28226258 | Astro Crater Battles 4x4 Rich XL | 8 | 21 min | |
| 28223242 | Astro Crater Battles | 3 + M28AI | 23 min | v329 |
| 28221755 | Dual Gap Adaptive | 12 | 25 min | |
| 28234073 | Astro Crater Battles | 6 | 25 min | |
| 28257003 | Astro Crater Battles 4x4 Rich Huge | 2, with the built-in AI | 37 min | |

### Extended set (in addition to the core set)

| Replay | Map | Players | Length | M28AI |
|---|---|---|---|---|
| 28196140 | Astro Crater Battles 5x5 Rich Huge | 10 | 16 min | |
| 28155401 | Seton's Clutch | 8 | 26 min | |
| 28197354 | Project Tabula | 8 | 27 min | |
| 28273167 | Dual Gap Adaptive | 12 | 33 min | |
| 28271807 | Dual Gap Adaptive | 12 | 35 min | |
| 28166635 | Ophius | 8 | 47 min | |
| 28160911 | High Noon | 2, with the built-in AI | 48 min | |
| 28215552 | Emerald Crater | 2 + M28AI | 51 min | v327 |
| 28248707 | Falcon Stone River | 4, with the built-in AI | 59 min | |
| 28161683 | Betrayal Ocean | 2, with the built-in AI | 61 min | |

### Game version 3835's core set (tests/replay_sets)

| Replay | Map | Players | Length | M28AI |
|---|---|---|---|---|
| 26902315 | The Dark Heart | 3 | 13 min | |
| 26930624 | Open Palms | 2 | 14 min | |
| 26943656 | Mechanoclastic Rush | 6 + M28AI | 15 min | v294 |
| 26883423 | Dual Gap | 2 + M28AI | 18 min | v292 |
| 26881085 | Fields of Isis | 4 | 21 min | |
| 26928211 | Astro Crater Battles 4x4 Rich Huge | 8 | 27 min | |
| 26989770 | High Noon | 1 vs AI | 33 min | |
| 26897073 | Dual Gap | 12 | 34 min | |

### Game version 3835's extended set

| Replay | Map | Players | Length | M28AI |
|---|---|---|---|---|
| 26975290 | Astro 7923542 | 4 + M28AI | 28 min | v295 |
| 26953273 | Seton's Clutch | 8 | 30 min | |
| 27034831 | Astro Crater Battles 3x3 Rich | 6 | 35 min | |
| 26917867 | Dual Gap | 12 | 35 min | |
| 26876279 | Seton's Clutch | 8 | 37 min | |
| 26935800 | Dual Gap | 12 | 41 min | |
| 26898759 | Dual Gap | 12 | 46 min | |
| 27004084 | The Wilderness | 2 | 48 min | |
| 26915859 | Dunes of Arracis | 2 | 50 min | |
| 26905122 | Cursed Souls | 3 + M28AI | 83 min | v293 |

26876279 and 26935800 match on every gameplay beat and differ only on the final beat, where the remaining players' commands end. That difference is deliberate ([final-beat difference](RETAIL_REPLAY_PARITY.md#results)); report it as "match except final beat".

## Playing a replay

`scfa test release replays` does steps 1 to 4 for a few of these games on its own: it builds the game without a window, gets the games and the data of their version, plays them and writes a report. Run it after a change to the simulation, a container, the network code or the replay code: it shows early whether the game still computes the same. A pull request's table still needs the x64 and x86 builds.

1. **Build** your branch for both architectures: `.\build.ps1 -Arch both -Name main_test` copies the x64 build to `C:\ProgramData\FAForever\bin_x64\main_test.exe` and the x86 build to `C:\ProgramData\FAForever\bin\main_test_x86.exe`. Play each replay with both.
2. **Download** the replay. The game and headless play the `.fafreplay` as the vault hands it out:

   ```bash
   curl -o 26902315.fafreplay https://replay.faforever.com/26902315
   ```

3. **Game data.** The installed game data must be the game version the replay was recorded on (`lua/version.lua` in `gamedata/lua.nx2`): 3841 for the sets above, 3835 for the 3835 sets; the engine refuses a replay recorded on another version. Custom maps must be in your vault's `maps` folder, and an M28AI replay needs exactly the M28AI version in the table in `mods/M28AI`: any other version desyncs within minutes in the game window and looks like an engine bug. Headless refuses such a replay before it loads the game: an `ERROR` line names the mod, the recorded version and what the folder holds, and the exit code is 4 (`--any-mod-version` plays it anyway).
4. **Run** it from the build's own folder:

   ```
   main_test.exe /init init.lua /nobugreport /replay C:\full\path\26902315.fafreplay /replayid 26902315 /nosound /windowed 1280 720 /log game.log
   ```

   For x86, run `main_test_x86.exe` from the `bin` folder the same way. Press `=` (or numpad `+`) a few times once the game starts so the sim runs flat out. Add `/simworkers 8` to test the threaded sim. Replays without a game-over event stop on their last frame; close the game once the game time stops moving. More options: [SWITCHES.md](../reference/SWITCHES.md).

### With the pieces of a parallel phase in another order

When a pull request adds or changes a parallel phase of the sim (`CSimWorkerPool`, `CSimJobStream`), also play a game that runs it with [`sim_WorkerOrderCheck`](../reference/SWITCHES.md) 1, 2 and 3, which no release build has. A phase whose result depends on the order of its pieces then gives the same wrong result each time:

```
scfa build dev headless -DSCFA_WORKER_ORDER_CHECK=ON
headless --replay 26881085.fafreplay /init init.lua /nosound /simworkers 3 /con "sim_WorkerOrderCheck=1" --state-digests order1.txt
```

Play it with 0 too: every value must match the recorded checksums and write the same `--state-digests` file, which also covers a game without recorded checksums.

**Your phase must be in the report at the end, with `reordered` above 0.** A phase that stayed serial (below its grain, nested, no workers) is missing from the report, and a missing phase or `NOT COVERED` means it was not tested: play a game that runs it. On Linux the report names a phase `headless+0x434f20`: `llvm-symbolizer --no-inlines --obj=<path of headless> 0x434f20` prints its function.

**Checksums and state digests hold no client-only data** (poses, effects, decals, short records), so an error there passes. For poses, effects, command records, the Lua `Sync` and what each player is sent, play it once more with each value, with a view for every player. Only this run has the phases of the server's views:

```
headless --replay 26943656.fafreplay /init init.lua /nosound /simworkers 3 /con "sim_WorkerOrderCheck=1" --keep-client-data --parallel-views --view-bench view1.csv --view-bytes view1.txt --view-poses --view-effects --view-commands --view-tables --lua-routing
```

The `--view-bytes` files must be the same for every value, except the lines of the lane `prints`: they hash the log lines, which carry timings. Nothing here compares decals or short records.

The switch leaves out code that only a worker runs, so play the game with `/simworkers 8` and without the switch as well. `=OFF` takes the option out of the build folder again.

## Reading the result

The engine compares its sim checksum with the checksums the players' clients recorded every 50 beats and logs each difference as a warning:

```
Beat 3400 checksum does not match: <md5> (sim) != <md5> (<player>).
```

- **No such line** in `game.log` from start to the end of the game: report "all checksums match".
- **One or more lines:** report "first mismatch at beat N" with the beat of the first line, and keep the log. The parity doc explains how a divergence is narrowed down to one beat.
- **Crash or hang:** report it with the last game time the log shows.

In the PR, fill one row of the testing table per replay and architecture: ID, arch (`x64` or `x86`, as the check reads it), `sim_Workers` (0, or the value you passed), renderer and result.
