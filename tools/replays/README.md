# scfa_replays

Plays recorded games with `headless` and compares each beat with what the players recorded. `scfa test <how> replays` and `scfa profile` start it, and so do the workflows [Replay check](../../.github/workflows/replay-check.yml), [Replay parity](../../.github/workflows/replay-parity.yml) and [Parity prewarm](../../.github/workflows/parity-prewarm.yml). How those work, and the lists of games that it reads, is in [tools/parity-data](../parity-data/README.md).

It is a program of its own, without the engine: a change of the engine does not build it again, and a change of it needs no build of the game. What both have to read the same way comes from the engine's own sources: the head of a recording ([`FafReplay`](../../src/online/FafReplay.h)), JSON, SHA-256 and how a program is started.

## To start it by hand

```
cmake -P tools/replays/Build.cmake
build/replays-tool/scfa_replays shard --help
```

The first line takes half a minute once, and does nothing when no source of the program changed. The commands of `scfa` do it by themselves. GitHub builds it once in each run and hands it to the other jobs ([`.github/actions/replays`](../../.github/actions/replays/action.yml)).

| Command | What it does | Sources |
|---|---|---|
| `plan` | Picks the replays of a run (`core`, `extended`, `sample`, `nightly`, `all`, or some by their ids) and packs them into shards, one job each, by how long each should play. With `--reach` it only says whether they are long enough for a stretch | `Plan`, `Corpus` |
| `prewarm buckets`, `replays`, `assets`, `game` | Fill the caches from FAF: one request at a time, and only for what is missing | `Prewarm`, `Faf` |
| `pack retail`, `build`, `types`, `verify` | Cut the game's data down to what `headless` reads, and check that nothing of it is missing | `Pack`, `Zip` |
| `stage` | Gathers what the games of a plan need into one folder, for the jobs on Windows | `Stage` |
| `sets` | Makes the replays of [tests/replay_sets](../../tests/replay_sets/README.md) ready for the recorder of call hashes | `Stage`, `Prepare` |
| `shard` | Plays the replays of one shard, some at a time, and writes a line for each into `results.jsonl`. With `--stretch` it looks at a few beats only, and starts from a point that an earlier run saved. With `--perf` it times them, on Linux | `Shard`, `Prepare`, `Course`, `Stretch`, `Measure` |
| `views` | Plays each replay for nobody and once for each army, and compares them: [the focus gate](../../docs/servers/FOCUS_GATE.md) | `Views` |
| `server-game` | Plays the recording of a game server's game again, with other builds of `headless`, and compares each beat with what the server computed; or holds the logs of the original game against it. The verdict goes into the server's `result.json` | `ServerGame` |
| `server-watch` | Does that while the game still runs, from another computer, and tells the server at the first difference | `ServerGame` |
| `report` | Merges the results, writes `report.md` and `report.json`, and fails for a new difference, crash or error | `Report` |
| `perf-report` | How fast the replays of a timed run (`shard --perf`) were, alone or against another run: `perf.md`, `perf.html`, `perf.json` and `perf.csv` | `PerfReport` |
| `charts` | Draws the charts of a whole run that the README shows | `Charts` |
| `runner` | Plays thousands of recordings on a computer at home, day and night, with a live console: [tools/replay-parity](../replay-parity/README.md) | `Home`, `HomePool`, `HomeGame`, `HomeRunner`, `HomeScreen`, `HomeCommands`, `HomeSystem` |
| `corpus login`, `export`, `build` | Lists the replays of a game version that may be played, by FAF's API, which wants a signed-in user | `Export`, `Api`, `Corpus` |
| `sync-rules observe`, `generate`, `compare`, `writers`, `export`, `emit` | [Which player a game server may tell what](#what-a-server-may-tell-whom), worked out from recorded games | `SyncRules`, `SyncTable`, `SyncWriters`, `SyncCommand` |
| `unpack` | Turns FAF's file of a recording into the one that the original game loads, on request with another version or map in it | `UnpackCommand`, `Recording` |
| `manifest` | Lists recorded games for the training of a computer player ([`tools/neural-bot`](../neural-bot/)): map, length, and each player's team, faction, start and rating as the game began | `ManifestCommand` |
| `probe` | Writes the recording that measures how fast a computer simulates, and its map, to play them with `headless`: [the sim-speed model](../simspeed/README.md#the-probe). `shard --load-trace` does it by itself | `Probe` |

A verdict is read from the log of `headless` in [`Course.cpp`](Course.cpp). The tests are in [`tests/launch/ReplayToolTests.cpp`](../../tests/launch/ReplayToolTests.cpp) and [`ReplayRunnerTests.cpp`](../../tests/launch/ReplayRunnerTests.cpp): they need no game, as a small program stands in for `headless`. Those of `sync-rules` are in [`SyncRulesTests.cpp`](../../tests/launch/SyncRulesTests.cpp).

## What a server may tell whom

The simulation tells the interface of its news in one table, `Sync`, which has some hundred keys. In a game over our server each player gets only the part that is theirs, by a rule for each key: everyone, the owner of the unit, its allies, or only who watches. The rules that a person accepted are in [`tools/sync-routing/policy`](../sync-routing/policy), one file for each version of FAF's game with a review beside it, and they are compiled into the server ([`SyncPolicy.h`](../../src/remote/SyncPolicy.h)). [Replay check](../../.github/workflows/replay-check.yml) stops at a version that has none.

For a new version of the game, with some of its recordings:

```
headless --replay <the recording> /init <init file> --focus -1 --sync-dump nobody.bin --sync-allies allies.txt
headless --replay <the recording> /init <init file> --focus 0 --sync-dump army0.bin        and so on, once for each army
scfa_replays sync-rules observe --nobody nobody.bin --armies army0.bin army1.bin --allies allies.txt --game <its id> --replay <the recording> --out <its id>.json
scfa_replays sync-rules generate --summaries <the folder with these files> --game-version <n> --accepted tools/sync-routing/policy/<the last version>.tsv --out-generated generated.tsv --out-merged <n>.tsv --report <n>.review.txt
```

`observe` compares what each army's own game was told with what each rule would have told it. `generate` gives a key the narrowest rule that no beat of any game speaks against, once enough games had the key. It never changes an accepted rule by itself: the review names those that the games speak against, and `--accept` takes them over after somebody read it. It ends with 2 while there is something to look at.

When somebody has read the review, `<n>.tsv` and `<n>.review.txt` go into the folder of the policies, the lines that `emit` prints of the policy into `kRoutes` of [`SyncPolicy.cpp`](../../src/remote/SyncPolicy.cpp), and the version into `kSyncPolicyGameVersions` of [`SyncPolicy.h`](../../src/remote/SyncPolicy.h). The test `SyncRules.AcceptedPoliciesAreTheCompiledTable` compares them.

`compare` holds what a server really sent a player (`--lua-routing-dump`) against that player's own game. `writers` lists the functions of FAF's Lua that write a key which no rule explains, and says whether the server runs them once for each player. `export` and `emit` turn the compiled rules into a file and back.
