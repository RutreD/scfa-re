<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches by area

A switch is a setting of the engine that has no row in the Options window, or that an option sets for you: a console variable (typed in the game's console as `name value`, or given at start as `/con name=value`), a start-up flag (`/name` on the command line), an environment variable or a build option. [SWITCHES.md](SWITCHES.md) explains them in full; these pages list the same rows by area, one sentence each.

| Area | What is in it |
|---|---|
| [Graphics](switches-graphics.md) | ambient occlusion, interface drawing, light, hdr and colour, particles and effects, renderer and graphics card, shadows, sharpness and frame rate, sky, fog and weather, terrain and props, water |
| [Simulation](switches-simulation.md) | `path_AssistSpread`, `path_FlowField`, `path_FlowFieldMinGroup`, `path_FlowFieldMode` ... |
| [Network](switches-network.md) | `/desyncdump`, `/desynctestbeat`, `/gpgnetfeatures`, `/loadsavepress` ... |
| [Server](switches-server.md) | `/connectserver host:port`, `/fallbackserver address:port`, `/gpgnet 127.0.0.1:port`, `/loopback` ... |
| [Interface](switches-interface.md) | `ui_AssistConstructionOrders`, `ui_BatcherWho`, `ui_BulkReplay`, `ui_BusyIndicator` ... |
| [Lua](switches-lua.md) | `/nofaflua`, `lua_AllowPrecompiledChunks`, `lua_ArenaHugePages`, `lua_ArenaPrefetch` ... |
| [Frame clock and world](switches-frame-clock-and-world.md) | `wld_BeatAhead`, `wld_EarlyCommandLineSession`, `wld_FrameClock`, `wld_FrameClockNetwork` ... |
| [Loading and memory](switches-loading-and-memory.md) | `map_FieldRevisions`, `map_HeightErrorWide`, `mem_InlineTransformCopy`, `mem_SmallBlockIndexTable` ... |
| [Sound](switches-sound.md) | `snd_CreateEarly`, `snd_DistantSounds`, `snd_GameOverFade`, `snd_ReadAhead` ... |
| [Replays and saves](switches-replays-and-saves.md) | `replay_KeyframeEvery`, `replay_KeyframeMaxMB`, `replay_KeyframeQuietDisk`, `replay_PrepareKeyframes` ... |
| [Diagnostics](switches-diagnostics.md) | `dbg_FrameSampler`, `dbg_RulesTraceAlways`, `log_Background`, `sys_FastCores` ... |
| [Start-up flags and other switches](switches-start-up-flags-and-other-switches.md) | `/benchmark`, `/borderless`, `/monitor <n>`, `/movies` ... |
| [Headless program](switches-headless-program.md) | `--any-mod-version`, `--blueprint-order file`, `--bone-stats file`, `--bot-obs file` ... |
| [Server program](switches-server-program.md) | `--allow-sim-mods`, `--away-pause-seconds <n>`, `--checksum-events`, `--checksum-period <beats>` ... |

Data: [data/switches.json](data/switches.json) holds every row whole (names, kind, area, default, how to set it at start, when a change applies, the text). Tool: `python tools/docs/switches.py render` after changing SWITCHES.md; `python tools/docs/switches.py check` compares the rows with the console variables the source declares.
