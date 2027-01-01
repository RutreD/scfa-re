<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: headless program

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `--any-mod-version` | A replay's header names each sim mod by uid and by folder, and the game loads whatever that folder holds<br><sub>Default: off</sub> |
| `--blueprint-order file` | Writes `ordinal blueprint-id` for every blueprint in the order the game rules loaded them, to compare the load order between platforms |
| `--bone-stats file` | For every unit the sim publishes a pose for, counts the bones whose local transform changed since the unit's previous beat (exactly, and beyond 0.001 units / 0.0001 in a quaternion component) |
| `--bot-obs file`<br>`--bot-obs-every n` | Server-mode build, with `--focus <army>`: training data for a bot that plays as that army's player (`src/headless/BotObservation.h`)<br><sub>Default: —, 10</sub> |
| `--changeset-check` | Server-mode build; not with `--oracle-check` (both observe the sync walk)<br><sub>Default: off</sub> |
| `--checksum-period n` | `sim_ChecksumPeriod` for this run<br><sub>Default: the game's (50)</sub> |
| `--command-check` | Server-mode build. Every command message the sim's decoder receives is also decoded by a second decoder into a `CMarshaller` (the sending half a remote client uses) and the message it builds is compared with the ...<br><sub>Default: off</sub> |
| `--command-dump <file>` | With `--view-commands` (no `--view-pipeline`): per beat and unit, one army's command queues as its client holds them (`src/headless/ReplayCommandDump.h`): each id of a unit's command and build queues with its helper's ... |
| `--command-dump-army <army>` | With `--command-dump`, unfocused: the army whose view's client is dumped |
| `--cpus <list>` | A server sharing a machine runs on these CPUs only, for example `8-15` or `0,2,4,6`<br><sub>Default: all</sub> |
| `--digests file` | Writes `beat md5` for every beat the sim checksums |
| `--disk-trace file` | Writes one line for every file the engine finds (`stat`), opens (`open`), reads (`read`) or maps (`map`), with its full path inside the archive or folder it came from, and for every directory listing: `list <prefix> ... |
| `--effect-dump <prefix>` | With `--view-bench --view-effects --view-poses --keep-client-data --focus <army>` (serial views): one replay, two runtimes of that army's effects, compared effect by effect (`src/headless/ReplayEffectDump.h`) |
| `--effect-dump-centred` | With `--effect-dump`: an effect curve's random spread (each key's Z, `SEfxCurve::GetValue`) is held at its centre in both runtimes, so an emitter's particle counts compare one for one<br><sub>Default: off</sub> |
| `--effect-ops file` | Counts the sim's effect operations per beat (`src/moho/effects/rendering/EffectOps.h`: the effect manager's creates and destroys, and every call that changes an effect after it was made: the Lua bindings, a collision ... |
| `--effect-record file` | Also encodes those operations as the server sends them in each view's effects lane (`src/server/EffectOpEncoder.h`, the lane in `src/remote/wire/EffectLane.h`: op byte, effect id and arguments as varints, floats as 4 ... |
| `--focus army` | The army whose view the sim builds, 0-based<br><sub>Default: −1</sub> |
| `--focus-switch <beat:army>` | At that beat the sim's focus moves to that army, as a lockstep client's does when sim Lua calls `SetFocusArmy` |
| `--fpu-report` | At beat 1, samples every other thread 40 times (suspend, read its floating-point context, resume) and prints each thread's x87 control word and MXCSR values with their counts, busiest thread first |
| `--inbound-check` | With `--view-frames --view-ids` (not with `--command-check`): every command of the replay is decoded once more, its ids rewritten into the view ids of the issuing source's army (only ids that view was given), translated ... |
| `--keep-client-data` | Headless leaves out what only a client reads: a model's vertices and indices once its bounds and skeleton are computed (`RScmResource::DropGeometry`), the blueprint copy in the session's Lua state, the rules' own ...<br><sub>Default: off</sub> |
| `--label text` | Prefix of every printed line<br><sub>Default: `headless`</sub> |
| `--lane-sizes file` | Writes one CSV row per beat with every sync lane's element count (entities, units, deletions, armies, grids, commands, decals, camera, poses, audio, print lines, desyncs), the in-memory bytes of the entity, unit and ... |
| `--launch-check` | Plays nothing: rebuilds the lobby's game config from the replay's header (the launch the original lobby built), builds the launch again with the engine's `BuildLaunchInfo`, once with the participants in the lobby's ... |
| `--launch-expect file` | With `--launch-check`: compare with another client's replay of the same game instead of the replay itself |
| `--lead n` | Beats the sim may compute ahead (`sim_ReplayLead`)<br><sub>Default: 10</sub> |
| `--load-trace file` | With `--tick-times`'s beat order: `L index beat tick units entities lua_kb` every 10 beats, `C index beat tick` for each 70-tick Lua collection and `D index beat dispatch_us`, the driver's time for each dispatched beat ... |
| `--loopback` | Server-mode build. Every packet, after the switches above have seen it, goes through the wire format and the client's rebuild as with the game's `/loopback` (no UI applies it here)<br><sub>Default: off</sub> |
| `--lua-bad-calls plan` | Plays to the plan's beat, then calls every engine function a simulation script can reach with bad values and writes the calls that crash, never end or take all the memory |
| `--lua-move-view <beat:view:army>` | With `--lua-routing`: at that beat the view moves to that army, as when sim Lua calls `SetFocusArmy` or a merge moves its command source |
| `--lua-pairs file` | Writes the sim Lua state's `pairs()` order just before `BeginSession`: one `key type` line per global, and per entry of the tables under `moho` and of the tables in those (`moho.unit_methods.GetBlueprint function`) |
| `--lua-resync <beat:view>` | With `--lua-routing`: at that beat the view gets what a client needs after reconnecting, under its focus: the `OnPostLoad` parts that write only `Sync`, and `NoteFocusArmyChanged` for its units' data, allies' ... |
| `--lua-routing` | Server-mode build, with `--view-bench` |
| `--lua-routing-dump <prefix>` | With `--lua-routing`: each player's `Sync` bytes per beat, to `<prefix>_<army>.bin` |
| `--oracle-check` | Server-mode build. After every `Sim::Sync` the visibility oracle (`src/remote/VisibilityOracle.h`) is asked about every entity for the `--focus` army and compared with what the sim itself just published: whether the ...<br><sub>Default: off</sub> |
| `--oracle-digests <file>` | Server-mode build; turns on `--oracle-check` |
| `--pace <ms>` | One beat per this many ms, as a live game plays (100 is speed 0), to run games side by side<br><sub>Default: off</sub> |
| `--parallel-views` | With `--view-frames` or `--view-bench`: every army's view (its rebuilt packet, then its frame, oracle filter and id map; `src/remote/ViewPackets.h`, `ViewFrames.h`) is built on the sim's workers (`/simworkers`), one ...<br><sub>Default: off</sub> |
| `--path-spelling file` | Linux only. Writes one line, `asked<TAB>on disk`, for each path the shim found on disk only by ignoring case (each pair once) |
| `--play-missing-fixes` | Plays a recording that needs sim fixes or flow-field pathing this build doesn't have |
| `--pose-budget-kbps <n>` | With `--seats-listen` or `--view-bench`: as the server's `--pose-budget-kbps`<br><sub>Default: 0 (none)</sub> |
| `--pose-camera <x,z,half>` | With `--view-bench --focus <army>`: that army's client reports a top-down camera over the square (as `scfa_server_probe --camera-at`), which orders its pose lane under `--pose-budget-kbps`<br><sub>Default: none</sub> |
| `--pose-check` | With `--seats-listen`: each view's pose lane is applied to a copy of what its client holds (a whole unit replaces its bones, a change adds to them), and every held unit the view doesn't owe a pose is compared with the ...<br><sub>Default: off</sub> |
| `--pose-dump <prefix>` | With `--view-bench --view-poses --keep-client-data --focus <army>` (no `--parallel-views`; with `--view-pipeline` and `--view-teams` from its team's view): one replay, two runtimes of what that army's player sees of its ... |
| `--pose-tracks <0\|1>` | With `--seats-listen` or `--view-bench`: as the server's `--pose-tracks` (`srv_PoseTracks`)<br><sub>Default: 1</sub> |
| `--predict-trace file`<br>`--predict-trace-from beat`<br>`--predict-trace-to beat` | Server-mode build, with `--focus <army>`: a recording of that army for testing the client's prediction of its own units (`src/headless/PredictTrace.h`)<br><sub>Default: —, first, last</sub> |
| `--replay file` | The recording to play (required): a `.scfareplay`, or a `.fafreplay` as FAF's vault hands it out |
| `--seats` | Server-mode build. The replay's commands go through the game server's seats, one per command source, as a player's would: the seat's filter takes or refuses each, a source that ended is ejected there, and the server's ...<br><sub>Default: off</sub> |
| `--seats-listen <ip:port>` | With `--seats`, Linux: a whole server's load from a real game<br><sub>Default: off</sub> |
| `--spy` | With `--view-bench --lua-routing`: every player's Lua `Sync` after the wire is checked against the sim each beat<br><sub>Default: off</sub> |
| `--state-digests file` | Writes `beat digest` of what the sim published each beat (creations, entity and unit updates, deletions, army economy, the Lua `Sync` table) |
| `--stats-every <beats>` | With `--view-tables`: as the server's `--stats-every`<br><sub>Default: 4</sub> |
| `--sync-allies <file>` | Each army's allies (`<beat> <army>:<ally>,...;...`, 0-based) on the first beat and on every beat they change |
| `--sync-dump <file>` | Each beat's Lua `Sync` bytes |
| `--sync-keys file` | Writes every top-level key of the sim's Lua `Sync` table seen during the replay, with the number of beats it was present and its first and last beat |
| `--sync-policy <file>` | Server-mode build, with `--lua-routing`: each `Sync` key is routed by this policy file instead of the table compiled into `src/remote/SyncPolicy.cpp`, so a generated policy (`scfa_replays sync-rules generate`) runs ...<br><sub>Default: the compiled table</sub> |
| `--sync-writers file` | Attributes every write to the sim's Lua `Sync` table to the Lua line that made it and writes `key, writes, call site` lines (`lua/sim/score.lua:287`; "C++ (no Lua caller)" for the engine's own keys) |
| `--target-audit` | With `--seats-listen`, Linux: every entity target a recorded player named is looked up as a server's view would (`src/headless/ReplayTargetAudit.h`), counted by kind of entity, with the first few that wouldn't have gone ...<br><sub>Default: off</sub> |
| `--tick-times file` | Writes each beat's time on the sim thread in microseconds, one per line, and prints the mean, p50, p95, p99 and maximum beat time |
| `--timeout minutes` | Gives up after this long<br><sub>Default: 180</sub> |
| `--view-audit` | With `--view-bench`: `srv_ViewAudit 1` (Server mode, above), the server's own audit of each view's Lua `Sync` (with `--lua-routing`), command records (with `--view-commands`) and army records<br><sub>Default: off</sub> |
| `--view-bench <file>` | Server-mode build, run unfocused |
| `--view-bench-check` | With `--view-bench`: every view keeps its frame between beats as always, and each beat its frame is also built whole, with its own id map, and compared record by record and byte by byte (`CViewFrames::EnableHeldFrames`)<br><sub>Default: off</sub> |
| `--view-commands` | With `--view-bench`: each army's view gets its command-records lane as a server sends it (`src/remote/wire/CommandLane.h`, `src/remote/CommandRecords.h`), and each lane is read back as its client reads it<br><sub>Default: off</sub> |
| `--view-frames <file>` | Server-mode build, run unfocused |
| `--view-ids` | With `--view-frames`: every frame carries its view's own ids (`src/remote/ViewIdMap.h`) |
| `--view-loss <percent>`<br>`--view-ack-delay <beats>` | With `--view-frames`: every view's frames also go over a simulated channel (`src/remote/FrameWindow.h`)<br><sub>Default: 0 / 0</sub> |
| `--view-packets <army> <file>` | Server-mode build; one sync-walk check at a time |
| `--view-packets-entries <file>` | With `--view-packets`: one line per record of that army's packet, `beat lane id digest` (lanes `c` creations, `u` unit creations, `e` entity updates, `n` unit updates, `d` deletes, `x` erases), so two runs can be ... |
| `--view-pipeline <n>` | With `--view-bench`, a server's view work: n threads of their own do what's left of each view's beat once its records are applied (which entities it holds, its ids, its bytes) while the sim goes on to its next beat, and ...<br><sub>Default: 0</sub> |
| `--view-poses` | With `--view-bench`: each view's pose lane (the bones a unit's animation moved, `src/remote/wire/PoseLane.h`) is built each beat<br><sub>Default: off</sub> |
| `--view-tables` | With `--view-bench`: the session tables (sounds, names, deposits, terrain edits and unit stats; `src/remote/wire/SessionTables.h`) are built each beat as a server sends them, and their time is a step of its own<br><sub>Default: off</sub> |
| `--view-teams` | With `--view-bench` and `--view-pipeline <n>` (an error without it): allies share one team view, as a server with `--team-views`<br><sub>Default: off</sub> |
| `--wire-stats file` | Server-mode build. Runs the wire format's entities lane on every beat: the entities the sim published to this run's focus become a view frame, encoded against the previous beat's, decoded and compared |
