# Replay parity runner

Plays FAF vault replays on a rebuilt engine in the background and records, per build, whether every checksum the live players recorded matches. It is `scfa_replays runner`, a part of the program in [tools/replays](../replays/README.md): it starts the games, watches their logs and writes the results.

Two modes, headless on every system and gui on Windows:

- **headless** (the default) plays each replay in `headless_x64.exe`, the console replay player that links the simulation alone (no window, rendering or audio; [docs/reference/SWITCHES.md](../../docs/reference/SWITCHES.md#headless)). The sim runs flat out, so it is the fast way to screen a build: replay 26942923 (5:40 of game time) plays in about 10 s.
- **gui** plays each replay in the game (`main_x64.exe`, hidden) with `wld_RunWithTheWind 1` at `WLD_GameSpeed 50`. Slower, but it tests the client as players run it: use it for changes to the session, UI-side Lua or anything headless does not link.

`parity.cmd` builds the program first, which takes half a minute once and does nothing when no source of it changed, and hands it its words. It needs a CMake; Ninja, LLVM and a newer CMake are fetched when this computer lacks them, as the commands of `scfa` do. On Linux and macOS start it by hand: `cmake -P tools/replays/Build.cmake`, then `build/replays-tool/scfa_replays runner`, with `headless_exe` set in the config to a `headless` that has an `init_faf.lua` beside it.

## Quick start

```bat
tools\replay-parity\parity.cmd fetch -n 20     :: once: 20 recordings of FAF's vault for the pool
tools\replay-parity\parity.cmd                 :: the console: runs the games (headless) and shows them live
tools\replay-parity\parity.cmd console --mode gui   :: the same in the game, hidden
```

## Console

`parity.cmd` without arguments (or `parity.cmd console [-n N]`) opens a full-screen live view, refreshed every second: state, build, progress bar with pass/desync counts, speed and ETA, the running games with their game time, the latest results and the runner log.

| Key | |
|---|---|
| `+` / `-` | One instance more / fewer |
| `p` | Pause / resume (running games are suspended) |
| `r` | Resume: clears a pause and a pending stop; starts the runner again if it stopped |
| `m` | Mode: gui / headless. New games use the other exe (its own build); running games finish as they are |
| `a` | Auto-fetch on/off (on by default): when every ready replay has a result for the build and a slot is free, fetch `auto_fetch` (10) more for the game version the exe plays, so the runner never runs dry |
| `f` | Fetch 10 more replays from the vault. A FETCH panel shows how many are ready, how many were looked at, what was skipped and why, the file that is coming with its size so far, and what came of each |
| `s` | Stop after the running games finish (press again, or `r`, to cancel) |
| `k` | Kill the running games now (they are queued again) |
| `q`, Ctrl+C | Quit |

With no runner going, the console is the runner, like a miner: `q` kills its games, and they are played again next time. When its runner stops (after `s`, or on an error) the console stays open with the reason in LOG; `r` starts it again. Only `q` and Ctrl+C quit. A runner error is logged and the loop carries on; if it keeps failing, the runner kills its games before it stops. On Windows its games end with the runner, however it ends; on Linux and macOS those of a runner that was killed are ended when the next one starts. With a background runner going (`start`), the console attaches to it, the keys steer it, and `q` leaves it running.

## Commands

| Command | What it does |
|---|---|
| `console [-n N] [--mode gui\|headless]` | The live console (the default command). |
| `init` | Creates `tmp/parity` with `config.json` and `control.json`. Every other command does it too. |
| `import DIR...` | Copies `<id>.fafreplay` files into the pool and prepares them. |
| `fetch [-n 20]` | Reads replay headers at random ids in `scan_range` (one 4 KB request each) and downloads replays that qualify until `-n` more are ready. Maps and M28AI versions are downloaded as needed. |
| `retry` | Tries again the replays whose recording, map or M28AI version did not come or came damaged. |
| `start [-n N] [--mode gui\|headless]` | Starts the runner detached from the console. With `-n` it also sets the instance count. |
| `mode [gui\|headless]` | Shows the mode and the exe it tests, or switches it (`mode` in `config.json`). A running runner takes it for its next games. |
| `instances N` | Number of games running at once. Lowering it suspends the newest games; raising it resumes them first, then launches new ones. |
| `pause` / `resume` | Suspends every running game (their CPU drops to zero) and stops launching / resumes them. |
| `stop` | Starts no new games and exits after the running ones finish. `stop --now` kills them; they are queued again. |
| `status [-v]` | Pool size, results per build, every non-passing replay, running games. `-v` adds older builds and the reasons replays were left out. |
| `run` | The runner in the foreground (what `start` launches). |

`instances`, `pause`, `resume` and `stop` only edit `tmp/parity/control.json`; the runner reads it every second. Editing the file by hand works the same way.

## What a game does

In both modes the game runs in a user profile of its own, `tmp/parity/profiles/<build>/<id>`, which goes with it: preferences, recordings, saved games and the shader cache are not the player's. When the system would still give it the player's folders, as when the Documents folder was moved to a fixed place, no game is started and the runner says so.

In headless mode:

- **Launch:** `headless_x64.exe --replay <id>.scfareplay /init <exe folder>\init_parity[_m28_vNNNN].lua /nosound /log logs/<build>/<id>.log --label parity-<id> --timeout <max_wall_minutes + 5>` plus `headless_args` (default `/simworkers 8`), from the exe's folder, with no window or console. The init file is the one described under gui mode; its hook does nothing here, as headless has no user Lua state.
- **Watch:** its output goes to `logs/<build>/<id>.out`: `loaded in`, a `beat N game time` line every 30 s, each mismatch (`DESYNC-LINE Beat N checksum does not match: ...`, judged with the same live-client vote as in gui mode), `GAME-ENDED beat N`, and at the exit `beats=... last-beat=... game-over=...` and `VERDICT ended=... mismatches=... crash=...`. It plays the replay flat out and exits, and the verdict is taken then: pass when the sim's game ended, game over was reached or the last beat is within 2 of the stream's length; incomplete otherwise; crash on `crash=True` or no VERDICT line.

In gui mode:

- **Launch:** `<exe> /init init_parity[_m28_vNNNN].lua /replay <id>.scfareplay /replayid <id> /nosound /nomovie /windowed 1024 576 /log ... /savereplay <profile>/replay /title parity-<id>` plus `args` from the config (default `/simworkers 8`), from the exe's folder.
- **Init file:** generated next to the exe from its `init_faf.lua` at every launch. It points the vault at `tmp/parity/vault` (downloaded maps), also mounts the maps in `extra_map_dirs`, mounts the M28AI version the replay was recorded with at `/mods/m28ai`, and adds the `hook` folder.
- **Hook** (`hook/lua/ui/game/gamemain.lua`, appended to the stock file): `wld_RunWithTheWind 1` (the session frame takes every queued beat instead of waiting for the tick clock) and `WLD_GameSpeed 50` (the uncapped console rate, so the sim driver does not wait for its rate schedule either; both commands exist in retail, so the same hook drives a retail run), camera reset to the map centre and zoomed fully in, and a `PARITY heartbeat tick=... time=...` log line every 2 seconds. It runs in the user Lua state only. With `/parityfocuscycle <seconds>` in `args` it also moves the focus army to the next army (then observer) that often and logs `PARITY focus <army> tick=<beat>`, as a viewer clicking through the score board does: the sim has to give the same checksums whoever the viewer watches. Use it with `"window_mode": "normal"`, as a minimized game draws nothing, and the desync of issue #727 came from drawing (a structure leaving sight wrote its last drawn frame into the pose it shared with the sim; fixed by 6f87edc5b): the 2026.12.003 build put replay 28279669 out of step at beat 2800 with the focus army moved every second, master plays it to the end.
- **Hidden:** the game starts minimized (its window never appears) and the runner removes its taskbar button. A minimized window keeps running the sim but skips rendering (`CScApp` frame loop), so this is close to headless. `"window_mode": "minimized"` keeps the taskbar button; `"normal"` shows the window, for watching a game.
- **Watch:** the runner reads the game log. `Beat N checksum does not match` (`Checksum for beat N mismatched` from the original game) ends the game at once, unless the live game itself disagreed at that beat: when a client recorded in the replay has the sim's checksum at that beat, the live game split there and the mismatching client is on the other side, whichever side is larger (a player leaving can split the rest; 28083432: two clients and the sim against three from beat 7950 to the end). The game plays on and the note says `<client> disagreed at beat N` (26946725: nine clients and the sim agree at beat 6700, Paulosan alone differs). A client outvoted once is ignored for the rest of the game, so it cannot turn a later 1-vs-1 split into a desync (26988102: Auhram desynced live at beat 8950; by beat 20150 only Auhram and jamaker were left, and the sim matched jamaker). The heartbeat's `over=true` held for 5 seconds ends it as played to the end: the sim stops at game over, a few beats before the stream ends after a victory (the beats where players leave are never simulated), one tick past the last beat when the replay simply runs out. A replay that never reports game over ends when its beat stops advancing for `stall_seconds`.
- **Length:** the exact game length is the sum of the `CMDST_Advance` beat counts in the replay's command stream, read once when the replay is prepared. The header's `launched_at`..`game_end` is the live game's wall time with lobby, loading and pauses (26935800: 40:56 of game against 51.5 header minutes), so it is only a fallback.

## Verdicts

| Verdict | Meaning | Kept in |
|---|---|---|
| `pass` | No mismatch; the replay played to its end: game over held for 5 s, or the beat stopped within 2 of the stream's length | `logs/<build>/<id>.log` |
| `desync` | First mismatched beat recorded; the game is killed | `desyncs/<build>/<id>_beat<N>/`: both replay files, the logs, `info.json` |
| `incomplete` | No mismatch, but the replay stopped well before its length | `crashes/<build>/<id>_incomplete/` |
| `crash` | The process exited, an `Ack!` box or a FATAL/assert line appeared, or no heartbeat within `startup_seconds` | `crashes/<build>/<id>_crash/` |
| `timeout` | Still running after `max_wall_minutes` | `crashes/<build>/<id>_timeout/` |
| `aborted` | Killed by `stop --now`; queued again | |
| `launchfail` | Died before its first heartbeat within 30 s: a launch problem, not a result. Queued again; three in a row pause the runner, so a broken exe or init file cannot mark the whole pool as crashed | `crashes/<build>/<id>_launchfail/` |

Every finished game is also one line in `tmp/parity/results.txt`. A desynced replay is not played again on the same build.

What the runner knows is in four files of `tmp/parity` with one JSON object a line, which only grow: `pool.jsonl` (the last line of an id counts), `games.jsonl`, `builds.jsonl` and `looked.jsonl` (what `fetch` looked at). Until December 2026 the runner was a Python script that kept this in `parity.sqlite`. This one does not read that file; `import tmp\parity\pool` takes the recordings over. Set `scan_range` in an old `config.json` to `null`: that script wrote the ids of game version 3835 there.

## Builds

The runner tests the exe of the mode: `headless_exe` in headless mode (default `C:/ProgramData/FAForever/bin_x64/headless_x64.exe`), `exe` in gui mode (default `.../bin_x64/main_x64.exe`); `build.ps1` puts both there from the x64 Release build. It copies it to `<name>_parity_<hash>.exe` next to it and labels results with that hash and the git HEAD at the time. With `follow_exe` on, a rebuilt exe (unchanged for a minute) becomes the new build for the next launches, and the whole pool is queued again for it. Games already running finish on the old build.

## Pool

A replay is ready when its featured mod is `faf`, its engine version equals the local game version (`GameVersion` in `C:/ProgramData/FAForever/fa_path.lua`, 3841 now), it is at least `min_minutes` long, it needs no sim mod other than M28AI, and its map is available or downloadable. Generated maps (`neroxis_map_generator_*`) are not on the content server and stay unsupported.

Order: the core set of `docs/development/PR_REPLAY_CHECK.md`, then its extended set, then everything else; within each, games with 2+ players before 1-player ones, then by id.

`fetch` looks at ids by chance in `scan_range`. Without one it takes the range of the game version's list in [tools/parity-data/corpus](../parity-data/corpus). Only the first 4 KB of a recording are requested until it qualifies.

The console sets the window's QuickEdit mode off while it runs: with it on, a mouse click in a console window starts a selection that blocks the program's output until Esc, which looks like a frozen screen.

## Config (`tmp/parity/config.json`)

| Key | Default | |
|---|---|---|
| `mode` | `headless` | `headless` or `gui` |
| `exe` | `C:/ProgramData/FAForever/bin_x64/main_x64.exe` | Build under test in gui mode |
| `headless_exe` | `C:/ProgramData/FAForever/bin_x64/headless_x64.exe` | Build under test in headless mode |
| `follow_exe` | `true` | Switch to a rebuilt exe automatically |
| `args` | `["/simworkers", "8"]` | Extra game arguments (gui) |
| `headless_args` | `["/simworkers", "8"]` | Extra headless arguments ([its switches](../../docs/reference/SWITCHES.md#headless)) |
| `window`, `window_mode` | `[1024, 576]`, `hidden` | gui: `hidden`, `minimized` or `normal` |
| `stall_seconds` | 45 | No new beat for this long: the replay is over |
| `startup_seconds`, `max_wall_minutes` | 240, 120 | |
| `min_minutes` | 5 | |
| `min_players` | 2 | `fetch` takes only games with at least this many players (people, not AI armies); 1-player games already in the pool play after the others |
| `game_version` | `null` | `null`: the one of the local game |
| `scan_range`, `request_delay` | `null`, 0.25 | `fetch`: the first and the last id, `null` for those of the game version's list; seconds between two requests |
| `auto_fetch` | 10 | Fetch this many new replays whenever the pool is done for the build (`a` in the console turns it off) |
| `extra_map_dirs` | none | More folders with maps |
| `launch_gap_seconds` | 8 | Spacing between launches |
