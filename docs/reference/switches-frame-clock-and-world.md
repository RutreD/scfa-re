<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: frame clock and world

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `wld_BeatAhead` | The particles that a game tick brings are sorted by texture and packed for the graphics card by a thread of their own, as soon as the simulation has made the tick, and freed there after the frame took it<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_EarlyCommandLineSession` | A `/map` (or `/scenario`) or `/replay` launch begins its session, and the session's load, right after `userInit.lua` and the profile (`CScApp::Init`) instead of after the app's first frame, so the rules and the map load ...<br><sub>Default: 1 · At start: `/noearlysession` sets 0 (as does `wld_EarlyCommandLineSession=0` in `/con`) · Applies: startup</sub> |
| `wld_FrameClock` | Replays and single player: game clock from the mean frame time (0: the original median, 2: each frame's own time)<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_FrameClockNetwork` | Network sessions: 1 applies `wld_FrameClock`, 0 keeps the original median frame time<br><sub>Default: 0 · At start: `/con` · Applies: live</sub> |
| `wld_FrameClockNetwork` | [CScApp.cpp](https://github.com/Draiget/scfa-re/blob/a8f1233139e8218eb55f6308c875a6295675b193/src/moho/app/CScApp.cpp#L1592) |
| `wld_FrameClockOpening` | When the clock follows real time (`wld_FrameClock`, and `wld_FrameClockNetwork` in network sessions): drops the long first frame of play from its window once the first tick is on screen<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_GraphicsWait` | Most seconds a load waits for the driver to build the graphics the match is drawn with: the loading screen stays until the pipelines known from earlier games are built (Vulkan), and this client's ready message waits for ...<br><sub>Default: 60 · At start: `/con` · Applies: live</sub> |
| `wld_LoadLimit` | Most seconds a game's rules and map may take to load, and its simulation to give the first beat after that<br><sub>Default: 900 · At start: `/con` · Applies: live</sub> |
| `wld_LoadMapEarly` | The session's Lua state is created before the rules, and the map (`CWldMap::MapLoad`: the map file, terrain, props, and `/lua/TerrainTypes.lua` in a table of its own in the session's state) loads on a helper thread ...<br><sub>Default: 1 · At start: `/con` · Applies: next game</sub> |
| `wld_ParallelSync` | Beat sync apply: pose and data copies on user workers<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_ParallelSyncPrep` | With `wld_ParallelSync`: which entity updates may run on the workers is decided there too, the mesh bounds the main thread needs next are worked out there, and a repeated entity id is found in a table instead of by ...<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_PreciseSharedStart` | In network sessions the divergence is counted from the true game start, which is calculated the moment a peer's ready message arrives minus the one-way trip (half of the round trip minus the acknowledgement delay that ...<br><sub>Default: 1 · At start: `/con` · Applies: next game</sub> |
| `wld_ReadyAfterFirstFrame` | This client's ready message waits for the first frame of the game interface to be drawn, so a game starts when its slowest player can show the first tick<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_SkewCorrection` | Network sessions, when every player announces it (`net_PeerFeatures 1`, see [Peer features](../modding/PEER_FEATURES.md)): feeds `GetSimSpeed` the current beat's lag behind real time, and the display clock runs ...<br><sub>Default: 0 · At start: `/con` · Applies: next game</sub> |
| `wld_SkewLog` | Log the session's drift from real time every this many seconds (`SkewClock:` lines)<br><sub>Default: 0 · At start: `/con` · Applies: live</sub> |
| `wld_SkewMaxLag` | Most real time, in seconds, the skew correction makes up or gives back<br><sub>Default: 2.0 · At start: `/con` · Applies: live</sub> |
| `wld_SkewRateAdjustMax` | Cap on that correction, either way (1.1 in the binary, where it never applied)<br><sub>Default: 1.15 · At start: `/con` · Applies: live</sub> |
| `wld_StartSimEarly` | With `wld_LoadMapEarly`, the sim's Lua state is built as soon as the rules are, before the session's copy, and a single-player game's or a replay's sim driver starts then (`WLD_GetEarlySimInputs`), while the session's ...<br><sub>Default: 1 · At start: `/con` · Applies: next game</sub> |
| `wld_SyncPrefetch` | With `wld_ParallelSync`: the main-thread walks of a beat's unit and entity updates (which updates must run alone, and the finishing part of each) ask for the entity eight records ahead before handling the current one<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_TickPrefetch` | The beat's unit ticks (UserUnit::Tick, about 3000 units in a late game) ask for the cache lines of the unit eight places ahead before ticking the current one<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_VisionChainHints` | Vision-tree chain tails and predecessors from checked hints instead of chain walks<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
| `wld_VisionRepeatInsert` | A vision entry identical to the previous one goes where the tree walk would put it, without the walk<br><sub>Default: 1 · At start: `/con` · Applies: live</sub> |
