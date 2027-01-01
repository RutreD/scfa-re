<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: loading and memory

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `map_FieldRevisions` | What the renderer keeps from the terrain's heights (terrain shadows, water land mask, fog, weather, the shadow volume) is rebuilt when the drawn heights change, not when the simulation's own copy does<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `map_HeightErrorWide` | x64: after a crater or a building flattens the ground, the terrain's detail levels are recomputed four samples at a time instead of one<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `mem_InlineTransformCopy` | Transform copies inline instead of through the binary's out-of-line `memcpy_s`<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `mem_SmallBlockIndexTable` | x86 allocator: size class by table instead of a binary search<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `res_CacheFileLookups` | Remembers where the mounted file system found each file (cleared on disk-watch events, mount changes and the engine's own deletes and moves; "not found" kept only for archive-only lookups)<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `res_EnumOrderFuzz` | Test switch: every directory listing (mount wildcards, mounted-folder walks, Lua `io.dir`) is shuffled with seed N before the engine sorts it<br><sub>Default: 0 · At start: `/enumorderfuzz N` or `/con res_EnumOrderFuzz=N` · Applies: live</sub> |
| `res_KeepSeconds` | Seconds a loaded texture, mesh or animation stays in memory after its last use, so the next missile of a kind doesn't unpack what the last one gave up<br><sub>Default: 120 (64-bit), 0 (32-bit) · At start: `/con` · Applies: live</sub> |
| `res_LowerInPlace` | `STR_ToLower` and `STR_CanonizeFilename` copy a name once and edit it in place instead of appending a character at a time (through a temporary for canonizing)<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `res_PrecompileScripts` | With `res_ScriptChunkCache`: the blueprints and scripts a load's `DiskFindFiles` lists are compiled ahead of their `doscript` by up to eight helper threads, each in a Lua state of its own, into the load's script chunks, ...<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `res_ScriptChunkCache` | During a session load (`ScriptChunkCacheBatch`, the loader thread), every script loaded (`doscript`, `import`, each blueprint) is taken as the chunk the compiler built from the same source before, kept in the shader ...<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `res_UiScriptChunkCache` | The scripts the user interface runs on the main thread (menus, lobby, in-game UI) are taken from compiled chunks kept in `ui-script-chunks.bin`, a file of their own, by the same rule as `res_ScriptChunkCache` (exact ...<br><sub>Default: 1 · At start: `/nouichunkcache` sets 0 (`/con` comes too late) · Applies: startup</sub> |
| `res_ZipKeepData` | Keep every file decompressed from an archive for the whole session, as the original game does<br><sub>Default: x64 0, x86 1 · At start: `/con` · Applies: at each read</sub> |
| `res_ZipKeepOpen` | The session's load task and sim creation each keep every archive open between file reads, and close them when they end, as an open archive can't be replaced<br><sub>Default: 1 · At start: `/nozipkeepopen` turns it off at startup; `/con` · Applies: when a load starts</sub> |
| `res_ZipNameCache` | Each mounted archive's entry names are lowered once, not on every file search (about 0.37 s from process start to a map)<br><sub>Default: 1 · At start: `/nozipnamecache` turns it off at startup · Applies: live</sub> |
| `sc_AskForSpeed` | While a match or a replay loads or runs, and the player is in its window or other computers wait for this one, the game asks the system for what it gives a game<br><sub>Default: 1 · At start: `/askforspeed 0` or `/con` · Applies: live</sub> |
| `SC_Display <n>` | Full screen on display `n`, at once<br><sub>Default: 0 (the display the window is on) · At start: console, Options > Video > Display · Applies: live</sub> |
| `sc_FrameTimeCarry` | A frame that `sc_FrameTimeClamp` released late gives that time back to the next frame, at most half the cap, so the cap's rate holds on average<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `sc_FrameTimeClamp` | The main loop's shortest frame in ms where `ren_FpsLimit` sets none (0, or a display whose rate is not known), so 250 FPS at most<br><sub>Default: 4 · At start: `/con` · Applies: live</sub> |
