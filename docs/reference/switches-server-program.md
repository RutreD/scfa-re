<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: server program

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `--allow-sim-mods` | Runs the sim mods the match's `GameMods` names, and lets a player-hosted lobby launch with sim mods<br><sub>Default: off</sub> |
| `--away-pause-seconds <n>` | With `--listen`: when a player loses the connection the game pauses for them, from a budget of this many seconds each player has for the whole game, and resumes when they're back or their budget is spent<br><sub>Default: 0</sub> |
| `--checksum-events` | Each checksummed beat's MD5 (as `--digests` writes it) also goes out as a `checksum` control event (`beat`, `md5`), to `--control` and `--rest` watchers, for a verifier: `scfa_replays server-watch` plays the game live ...<br><sub>Default: off</sub> |
| `--checksum-period <beats>` | How often the sim takes its checksum<br><sub>Default: 50 (`sim_ChecksumPeriod`)</sub> |
| `--control <ip:port>` | The control API, for the control service only: TCP, up to 4 connections at once (an event stream beside requests), each proving the key<br><sub>Default: off</sub> |
| `--control-key <file>` | With `--control`: the control key, 64 hex digits |
| `--cpus <list>` | The server runs on these CPUs only (`8-15`, `0,2,4,6`), as headless's `--cpus`<br><sub>Default: all</sub> |
| `--data <dir>` | The game data in one folder, laid out as the server's images have it (`fa/`, `faf/` with `faf/fa_path.lua` naming the `fa` folder, `vault/`): without `/init`, `<dir>/faf/bin/init_replay.lua` is the init file<br><sub>Default: off</sub> |
| `--defeated-view observe\|disconnect` | What a defeated player gets<br><sub>Default: observe</sub> |
| `--describe-settings <file.json>` | Writes the settings a lobby can set, as FAF's own Lua defines them, and exits (no match): `game_version` FAF's version of the game data, `lobby` the tables of `/lua/ui/lobby/lobbyOptions.lua` (`globalOpts`, ... |
| `--digests <file>`<br>`--state-digests <file>` | Per-beat digests beside the replay, in headless's formats (`beat md5` of the sim's checksum on each checksummed beat; `beat digest` of what the sim published, `src/headless/StateDigest.h`)<br><sub>Default: off</sub> |
| `--effect-ops-all` | With `--listen` and the effects lane: every player's view gets every effect op, as before routing, to compare<br><sub>Default: off (routed)</sub> |
| `--full-effects` | Without it the server's effects only run out their lifetime, as headless's (`EFFECT_SetLifetimeOnly`): no particles, no emitter curves<br><sub>Default: off</sub> |
| `--host-maps <dir>` | With `--lobby-seconds`, in a player-hosted lobby (`MatchLobbyControl = "player"`): the lobby's host may change the map, and the game starts on the one it launches with<br><sub>Default: off</sub> |
| `--join-seconds <n>` | With `--listen`: how long to wait for players<br><sub>Default: 120, or `--lobby-seconds` when longer</sub> |
| `--lead-ms <n>` | How far ahead of its schedule the sim works, which a player's command waits for<br><sub>Default: 150</sub> |
| `--listen <ip:port>` | Take players over UDP<br><sub>Default: off</sub> |
| `--live-replay gpgnet://host[:port]/path` | The game's live replay to a replay service, as a game client sends its own (`'P'`, the path, then the replay; port 15000 without one), each byte the spectators' delay (as `--observe`) after the server wrote it, and the ...<br><sub>Default: off</sub> |
| `--lobby-away-seconds <n>` | In the lobby: a participant heard nothing from for this long counts as away<br><sub>Default: 6</sub> |
| `--lobby-only` | This server runs the lobby alone, and the game is played on another one<br><sub>Default: off</sub> |
| `--lobby-seconds <n>` | With `--listen`: a lobby before the game, open at most this long<br><sub>Default: 0</sub> |
| `--match <file>` | The match to play<br><sub>Default: required</sub> |
| `--meeting-folder <dir>` | With `--listen`: the game that started this server leaves STUN servers and the addresses of joining players in this folder, and the server leaves the outside address of its port there<br><sub>Default: off</sub> |
| `--nftables-out <file>` | Writes an nftables ruleset for the `--listen` port from the match's `MatchAddresses` (IPv4 and IPv6 addresses; an IPv6 one lists its /64, as an IPv6 host picks new addresses inside it) (`src/server/Nftables.h`), for the ...<br><sub>Default: off</sub> |
| `--no-command-records` | With `--listen`, each player's view carries the command records of their army's units as its eighth lane (`src/remote/wire/CommandLane.h`): the records a lockstep client focused on that army gets in its beat (each ...<br><sub>Default: off (the lane goes)</sub> |
| `--no-congestion-control`<br>`--congestion-delay-ms <ms>` | Each player's channel keeps a congestion window on its reliable stream (`ChannelConfig::congestionControl`) with a queue target (`congestionDelayTargetUs`): it grows fast while the round trip stays within the target (or ...<br><sub>Default: on, 50</sub> |
| `--no-effect-ops` | With `--listen`, the sim's effect operations (`src/moho/effects/rendering/EffectOps.h`) are recorded and each beat's go in every player's view as its seventh lane, the effects lane (`src/remote/wire/EffectLane.h`), ...<br><sub>Default: off (the effects lane goes)</sub> |
| `--observe <ip:port>` | Observers watch the game as a live replay: a game opened with `/replay gpgnet://<server>:<port>/<token>` gets the server's replay, each byte the spectators' delay after the server wrote it: ...<br><sub>Default: off</sub> |
| `--out <dir>` | Where `game.scfareplay`, `result.json` and `server.log` go<br><sub>Default: required</sub> |
| `--parent <process id>` | Linux and macOS: end when that process, which started this one, is gone, also after a crash (#977)<br><sub>Default: none</sub> |
| `--per-player-views` | With `--listen`: every player gets a view of their own, even with `TeamLock` locked<br><sub>Default: off</sub> |
| `--pose-budget-kbps <n>` | Each player's pose lane within n KB/s (n × 1024 / 10 bytes a beat)<br><sub>Default: 0 (none)</sub> |
| `--pose-tracks <0\|1>` | 1, the players' clients play the units' animations from the pose lane's tracks and the lane carries only the bones that playback gets wrong<br><sub>Default: 1 (`srv_PoseTracks`)</sub> |
| `--reconnect-seconds <n>` | With `--listen`: how long a player may be away from the match in all<br><sub>Default: 300</sub> |
| `--rest <ip:port>` | The control API over plain HTTP/1.1 and JSON, for a dashboard (`src/server/RestListener.h`)<br><sub>Default: off</sub> |
| `--rest-cors-origin <origin>` | With `--rest`: the one web origin (e.g. `https://dash.example`) whose browser pages may call the API<br><sub>Default: none</sub> |
| `--rest-token-file <file>` | With `--rest`: the admin token, at least 16 characters (trailing whitespace dropped) |
| `--speed <n>` | The requested game speed<br><sub>Default: the match's `GameSpeed` (`normal` +0, `fast` +4)</sub> |
| `--start-when-ready <seconds>` | With `--lobby-seconds`: once every human player of the match other than the lobby's host is in the lobby and ready (FAF's lobby gives its host no Ready: the host launches), a countdown of this many seconds starts, and ...<br><sub>Default: 0 (off)</sub> |
| `--stats-every <beats>` | With `--listen`: how often each unit's stats (what the UI reads from the session tables) are read<br><sub>Default: 4</sub> |
| `--status-minutes <n>` | A status line this often<br><sub>Default: 10</sub> |
| `--stop-beat <n>` | Stop at this beat (a beat is a tenth of a second of game time)<br><sub>Default: none</sub> |
| `--sync-policy <file>` | The Lua `Sync` routing policy from this file (`tools/sync-routing/policy/<version>.tsv` is the accepted one of each FAF version, `scfa_replays sync-rules generate` writes them) instead of the compiled table<br><sub>Default: the compiled table</sub> |
| `--team-views` | With `--listen`: allies share one team view<br><sub>Default: off</sub> |
| `--timeout <minutes>` | Give up after this much real time<br><sub>Default: 240</sub> |
| `--timeout-copy-ms <ms>` | Issue #529: each reliable range a player's channel resends after a resend timeout goes once more this long after the resend, unless acked by then (`ChannelConfig::timeoutCopyUs`)<br><sub>Default: 20</sub> |
| `--unvalidated-policy` | Hosts on game data of a FAF version the Sync routing policy is not validated on (`kSyncPolicyGameVersions` in `src/remote/SyncPolicy.h`: 3835, 3840, 3841)<br><sub>Default: off</sub> |
| `--view-audit` | With `--listen`: `srv_ViewAudit 1` (Server mode, above): every player's view is checked against the rules for it as it is sent<br><sub>Default: off</sub> |
| `--view-compression <level>` | With `--listen`, everything the server sends a player on the reliable stream (views, Lua sync, session tables, the rest) goes through one zstd stream per player channel at this level, flushed after each message, on the ...<br><sub>Default: 3 (`srv_ViewCompression`)</sub> |
| `--view-repeat-max-loss-rise <percent>`<br>`--view-repeat-stop-ms <ms>`<br>`--view-repeat-stop-max-ms <ms>` | Issue #529: the view repeats stop when the share of a player's last 256 datagrams lost (over those resolved two of the link's shortest round trips ago, 250 ms at least, without the ones a late acknowledgement showed ...<br><sub>Default: 20, 60000, 960000</sub> |
| `--view-repeats <n>` | Issue #529: each new range of a player's view stream goes again up to n times while unacked, 30 ms after it was sent, then 60 ms later, 120 ..., as native ICE's game channel repeats its beats ...<br><sub>Default: 2</sub> |
| `--view-threads <n>` | With `--listen`: threads of their own for the players' views, so the sim goes on meanwhile<br><sub>Default: 1</sub> |
| `--warn-beat-ms <n>` | Warn when the sim's median beat takes this long<br><sub>Default: 90</sub> |
| `--window <process id>` | With `--window-start <file>`, from the game of the player who hosts this server: when that process crashes after the launch, the server goes on and starts a new window by the file (one word a line: the program, then its ...<br><sub>Default: off</sub> |
