<!-- Made by tools/docs/index.py from docs/index.json: change that file and run `render`, don't edit. -->

# Documentation

The documentation of scfa-re. Each subject has its folder, and each page is listed once below with its file, what it covers and its kind: *guide* (how to use or do something), *reference* (a list to look things up in), *design* (how a part works and why), *report* (measurements taken at a date), *plan* (work that is not finished).

| Subject | Folder | What is in it |
|---|---|---|
| [Start here](#start-here) | the repository's top folder | What the project is and the rules for changing it. Both pages stand at the top of the repository. |
| [Changelog](#changelog) | [`changelog/`](changelog/) | Every release: what is new, changed, faster, fixed and removed. |
| [Reference](#reference) | [`reference/`](reference/) | Lists to look things up in: Lua functions, graphics options, switches, commands. Most are written by a tool from the source. |
| [Playing](#playing) | [`playing/`](playing/) | Features a player meets, and how to use them. |
| [Modding](#modding) | [`modding/`](modding/) | What a mod or a map can use that the original game doesn't have. |
| [Graphics](#graphics) | [`graphics/`](graphics/) | How the renderers and each graphics feature work. The list of features with their settings is reference/graphics.md. |
| [Multiplayer network](#multiplayer-network) | [`network/`](network/) | How players' games connect to each other and to FAF. |
| [Game servers](#game-servers) | [`servers/`](servers/) | Games where one server runs the simulation, and the services around it. |
| [Development](#development) | [`development/`](development/) | Getting a build, how the engine is put together, the commands, and the replay checks a change has to pass. |
| [Platforms](#platforms) | [`platforms/`](platforms/) | Where the system, the processor, the compiler or a library could change a result of the simulation, and the one way to write each such place. |
| [Project rules](#project-rules) | [`rules/`](rules/) | The rules the build, the commands and the checks follow, one page for each. |
| [Measurements and studies](#measurements-and-studies) | [`measurements/`](measurements/) | Numbers taken at a date, and experiments with their results. A report says what was true when it was measured. |

[For agents and tools](#for-agents-and-tools): the same content as JSON.

## Start here

What the project is and the rules for changing it. Both pages stand at the top of the repository.

| Page | File | What it covers |
|---|---|---|
| [scfa-re](../README.md) | `../README.md` | What scfa-re is, what it adds to Forged Alliance, how to install and run it. <sub>guide</sub> |
| [Contributing](../CONTRIBUTING.md) | `../CONTRIBUTING.md` | The project's rules for changes: simulation parity, commit titles, player notes, pull requests. <sub>guide</sub> |

## Changelog

Folder: [`changelog/`](changelog/). Every release: what is new, changed, faster, fixed and removed.

| Page | File | What it covers |
|---|---|---|
| [Changelog](changelog/README.md) | `README.md` | Every release: what is new, changed, faster, fixed and removed, each entry with its commit. <sub>reference</sub> |
| [What scfa-re changes compared with FAF's game](changelog/COMPARED_WITH_FAF.md) | `COMPARED_WITH_FAF.md` | Everything that differs from FAF's own exe, the biggest changes first, written to be posted as an announcement. <sub>report</sub> |

## Reference

Folder: [`reference/`](reference/). Lists to look things up in: Lua functions, graphics options, switches, commands. Most are written by a tool from the source.

| Page | File | What it covers |
|---|---|---|
| [Reference](reference/README.md) | `README.md` | The index of the generated reference: Lua functions, graphics features, switches. <sub>reference</sub> |
| [Lua functions this engine adds](reference/lua-added.md) | `lua-added.md` | The Lua functions this engine adds for mods and FAF's Lua, with arguments, return values and the release each came in. <sub>reference</sub> |
| [Graphics features](reference/graphics.md) | `graphics.md` | Every row the engine adds to Options > Video: choices, default, console variable, renderers, and what each preset sets. <sub>reference</sub> |
| [Switches](reference/SWITCHES.md) | `SWITCHES.md` | Every console variable, start-up flag, environment variable and build option the engine adds, explained in full with measurements. <sub>reference</sub> |
| [Switches by area](reference/switches-by-area.md) | `switches-by-area.md` | The switches by area, one sentence each. <sub>reference</sub> |
| [Each command, with all its arguments](reference/COMMAND-REFERENCE.md) | `COMMAND-REFERENCE.md` | What `scfa help <command>` prints for every command, and the systems each runs on. <sub>reference</sub> |

## Playing

Folder: [`playing/`](playing/). Features a player meets, and how to use them.

| Page | File | What it covers |
|---|---|---|
| [Forged Alliance (scfa-re) on a Mac](playing/MACOS.md) | `MACOS.md` | The Mac app: installing it, what it downloads, building it yourself. <sub>guide</sub> |
| [Display, full screen and graphics card](playing/DISPLAY.md) | `DISPLAY.md` | Where the window goes, the full-screen modes, and which graphics card draws the game. <sub>guide</sub> |
| [Arranging the interface](playing/ARRANGE_INTERFACE.md) | `ARRANGE_INTERFACE.md` | Giving each part of the match's interface a place and a size of its own. <sub>guide</sub> |
| [Keyboard](playing/KEYBOARD.md) | `KEYBOARD.md` | The default keys on a laptop or a small keyboard without number pad and function row, and the rule for a new default key. <sub>guide</sub> |
| [Performance panel](playing/PERFORMANCE_PANEL.md) | `PERFORMANCE_PANEL.md` | How fast the game runs, what it uses of the computer and what holds it back; what each number means, and its reading as JSON. <sub>guide</sub> |
| [Benchmark](playing/BENCHMARK.md) | `BENCHMARK.md` | Measuring the frame rate in two battles that are always the same, and what the result says. <sub>guide</sub> |
| [Touch controls](playing/TOUCH_CONTROLS.md) | `TOUCH_CONTROLS.md` | Playing with fingers on a phone or tablet: the touch schemes and every gesture. <sub>design</sub> |
| [Map and sim mods from the host in a LAN game](playing/LAN_FILES.md) | `LAN_FILES.md` | A player who joins a LAN game gets its map and sim mods from the host's computer. <sub>guide</sub> |
| [Weather and time of day for the whole game](playing/LOBBY_WEATHER.md) | `LOBBY_WEATHER.md` | The host picks the weather and the time of day everyone sees; what each choice means and how a player keeps their own. <sub>guide</sub> |
| [Share to phone](playing/PHONE_SHARE.md) | `PHONE_SHARE.md` | Sending the game's files from a computer to the Android app over the local network. <sub>guide</sub> |
| [Replay viewer](playing/REPLAY_VIEWER.md) | `REPLAY_VIEWER.md` | How the replay timeline moves back and forward through a game. <sub>design</sub> |
| [Multiplayer saves](playing/MULTIPLAYER_SAVES.md) | `MULTIPLAYER_SAVES.md` | Saving a multiplayer game together and continuing it later from a lobby. <sub>design</sub> |
| [Lobby connection test](playing/CONNECTION_TEST.md) | `CONNECTION_TEST.md` | The lobby's Lag Test: what it measures and how to read its rows. <sub>guide</sub> |
| [Map editor](playing/MAP_EDITOR.md) | `MAP_EDITOR.md` | The map editor program: its tools and panels, and the files it reads and writes. <sub>guide</sub> |

## Modding

Folder: [`modding/`](modding/). What a mod or a map can use that the original game doesn't have.

| Page | File | What it covers |
|---|---|---|
| [Fonts and text scale for mods](modding/MOD_FONTS.md) | `MOD_FONTS.md` | Loading a mod's own font and following the interface's text scale. <sub>guide</sub> |
| [Water bodies: lakes at their own levels](modding/WATER_BODIES.md) | `WATER_BODIES.md` | Lakes, pools and rivers at their own water levels, set in a map's scenario file. <sub>guide</sub> |
| [Interface events](modding/INTERFACE_EVENTS.md) | `INTERFACE_EVENTS.md` | Functions the engine calls in the interface's scripts: another army is viewed, a modifier key goes down or up. <sub>guide</sub> |
| [Peer features](modding/PEER_FEATURES.md) | `PEER_FEATURES.md` | Features that need every player on this engine: which they are, how players learn what the others have, how to add one. <sub>design</sub> |
| [Rivers: sloped water, flow and falls](modding/RIVERS.md) | `RIVERS.md` | A map's water body as a river: a surface that follows a centreline downhill, a flow direction, and falls. <sub>design</sub> |
| [Map environment: time of day, weather, fog and exposure](modding/MAP_ENVIRONMENT.md) | `MAP_ENVIRONMENT.md` | The hour of the day, the weather, the fog and the exposure a map's environment file or its scripts set, and what the player's options allow of it. <sub>guide</sub> |

## Graphics

Folder: [`graphics/`](graphics/). How the renderers and each graphics feature work. The list of features with their settings is reference/graphics.md.

| Page | File | What it covers |
|---|---|---|
| [Renderer backends](graphics/RENDERER_BACKENDS.md) | `RENDERER_BACKENDS.md` | The Direct3D 11, Direct3D 12 and Vulkan renderers: how one is chosen, how effects are translated, the feature registry, image quality. <sub>design</sub> |
| [Dynamic lights](graphics/DYNAMIC_LIGHTS.md) | `DYNAMIC_LIGHTS.md` | Light from explosions, weapons, beams and fire on the ground, units and water. <sub>design</sub> |
| [Lighting V2: lights without caps, shadows from every light, cost independent of the light count](graphics/LIGHTING_V2.md) | `LIGHTING_V2.md` | The second version of the dynamic lights: no cap on the number of lights, shadows from every light. <sub>design</sub> |
| [Modern lighting](graphics/MODERN_LIGHTING.md) | `MODERN_LIGHTING.md` | Units and ground lit in linear light with sky light, exposure and a film curve. <sub>design</sub> |
| [Shadow filtering](graphics/SHADOW_FILTERING.md) | `SHADOW_FILTERING.md` | Softer, filtered shadows, a larger shadow map, and shadows cast by hills. <sub>design</sub> |
| [Ambient occlusion](graphics/AMBIENT_OCCLUSION.md) | `AMBIENT_OCCLUSION.md` | Darkening where geometry closes in: under units, at the feet of buildings. <sub>design</sub> |
| [Ray tracing (ambient light, bounce light, water reflections)](graphics/RAY_TRACING.md) | `RAY_TRACING.md` | Ray-traced ambient light, bounce light and water reflections on cards that trace rays. <sub>design</sub> |
| [Water simulation](graphics/WATER_SIMULATION.md) | `WATER_SIMULATION.md` | Water that moves: waves, wakes, splashes, foam, and the reflection quality setting. <sub>design</sub> |
| [What the water shows of the scene around it](graphics/WATER_REFLECTIONS.md) | `WATER_REFLECTIONS.md` | What the water shows of the scene: terrain, buildings and trees in the reflection, depth, caustics. <sub>design</sub> |
| [FAF SFD movies](graphics/SCFA_SFD_COMPATIBILITY.md) | `SCFA_SFD_COMPATIBILITY.md` | The engine's own player for the game's SFD movies, built on FFmpeg, and what it doesn't do yet. <sub>design</sub> |
| [How the graphics are put together](graphics/ARCHITECTURE.md) | `ARCHITECTURE.md` | The core, the ports and the adapters of the drawing code: folders, who may include what, what each build binds and when, what a call costs, and how Metal, FSR, DLSS, XeSS and MetalFX come in. <sub>plan</sub> |
| [Refresh rate](graphics/REFRESH_RATE.md) | `REFRESH_RATE.md` | How the game learns at which rate a display really runs, what macOS, Windows, Linux and Android name instead, and why there is no setting for it <sub>design</sub> |
| [Resolution and size](graphics/RESOLUTION_AND_SIZE.md) | `RESOLUTION_AND_SIZE.md` | What Resolution, 3D resolution, Interface size and Interface resolution mean, how a frame is made from them, how a television is told from a monitor, and the parts in which it is to be built. <sub>plan</sub> |

## Multiplayer network

Folder: [`network/`](network/). How players' games connect to each other and to FAF.

| Page | File | What it covers |
|---|---|---|
| [The game's own network (native mode)](network/LAUNCHER_NATIVE_NETWORK.md) | `LAUNCHER_NATIVE_NETWORK.md` | The game running every peer link itself, with no ICE adapter beside it. <sub>design</sub> |
| [Net channel](network/NET_CHANNEL.md) | `NET_CHANNEL.md` | The transport under server games and links between two of our builds: reliable and unreliable messages over UDP, encryption. <sub>design</sub> |
| [Starting the game from a FAF client (handoff)](network/LAUNCHER_HANDOFF.md) | `LAUNCHER_HANDOFF.md` | How a FAF client hands a match to the game when it starts it. <sub>design</sub> |
| [Starting the game from FAF's Java client (legacy GPGNet launch)](network/LEGACY_GPGNET.md) | `LEGACY_GPGNET.md` | Starting the game from FAF's unchanged Java client over GPGNet, as the original game is started. <sub>design</sub> |
| [GPGNet messages](network/LAUNCHER_LINK_MESSAGES.md) | `LAUNCHER_LINK_MESSAGES.md` | Every message between the game and the FAF client, ICE adapter and lobby server, as a JSON Schema per message. <sub>reference</sub> |
| [Running the engine from FAF's client: a staged plan](network/FAF_CLIENT_INTEGRATION.md) | `FAF_CLIENT_INTEGRATION.md` | The stages from today's FAF client to games where the engine runs its own network. <sub>plan</sub> |
| [Desync diagnostics](network/DESYNC_DIAGNOSTICS.md) | `DESYNC_DIAGNOSTICS.md` | Finding why players' simulations stopped agreeing: the recorder, the reports and the tools that compare them. <sub>guide</sub> |
| [Carried players: a carried player becomes a simulating one](network/CARRIED_PLAYERS_TAKEOVER.md) | `CARRIED_PLAYERS_TAKEOVER.md` | Games where only some players' PCs simulate: how a carried player takes over when a simulating one leaves. <sub>design</sub> |
| [Carried players in a P2P lobby](network/CARRIED_PLAYERS_LOBBY.md) | `CARRIED_PLAYERS_LOBBY.md` | Games where only some players' PCs simulate: how a lobby chooses who simulates and how each PC starts its part of the game. <sub>design</sub> |

## Game servers

Folder: [`servers/`](servers/). Games where one server runs the simulation, and the services around it.

| Page | File | What it covers |
|---|---|---|
| [Client-server games](servers/CLIENT_SERVER.md) | `CLIENT_SERVER.md` | Server games: where the simulation runs, what a player's game receives, and how it stays smooth. <sub>design</sub> |
| [Running dedicated servers with the dashboard](servers/SERVER_DASHBOARD.md) | `SERVER_DASHBOARD.md` | Running dedicated servers on a host and driving them from the web dashboard. <sub>guide</sub> |
| [Control service](servers/CONTROL_SERVICE.md) | `CONTROL_SERVICE.md` | The web side of the servers: sign-in with a FAF account, roles, tournaments, hosts, lobbies. <sub>design</sub> |
| [Working under a master server](servers/MASTER_LINK.md) | `MASTER_LINK.md` | How an operator's control service works under a master server. <sub>design</sub> |
| [Provisioning game hosts](servers/PROVISIONING.md) | `PROVISIONING.md` | Letting a control service make and remove its game hosts' machines at cloud providers. <sub>guide</sub> |
| [Focus gate](servers/FOCUS_GATE.md) | `FOCUS_GATE.md` | The replay check that a server's simulation gives the same game whichever army it watches. <sub>guide</sub> |

## Development

Folder: [`development/`](development/). Getting a build, how the engine is put together, the commands, and the replay checks a change has to pass.

| Page | File | What it covers |
|---|---|---|
| [From nothing to your first pull request, fast](development/DEVELOPING.md) | `DEVELOPING.md` | From an empty machine to a first pull request, with the smallest command that proves each step. <sub>guide</sub> |
| [How to build right](development/BUILDING.md) | `BUILDING.md` | Which build command to use, which settings may change and which may not. <sub>guide</sub> |
| [Architecture](development/ARCHITECTURE.md) | `ARCHITECTURE.md` | How the engine is put together, in diagrams, with links into the detail pages. <sub>design</sub> |
| [Architecture guard: draw the border once](development/architecture-guard/README.md) | `README.md` | Say in one small file what a part of the engine may use, and every include that crosses the border is named before the game is compiled: a look at it, how to join, its speed and its limits. <sub>design</sub> |
| [The rules and the words of a declaration](development/architecture-guard/RULES.md) | `RULES.md` | Every word of a declaration, and every refusal with its cause and its cure. <sub>reference</sub> |
| [A worked declaration: one batch of unit motion](development/architecture-guard/EXAMPLE.md) | `EXAMPLE.md` | All files of a small example module, what each includes, and the declaration that they keep to. <sub>reference</sub> |
| [How the checker grows](development/architecture-guard/GROWTH.md) | `GROWTH.md` | How to add a rule, a language, a kind of check or an output to the checker, each with a whole small example. <sub>design</sub> |
| [Scripted input](development/SCRIPTED_INPUT.md) | `SCRIPTED_INPUT.md` | How to drive a client, detect a refused action and verify its effect. <sub>design</sub> |
| [The room and the launcher's windows: one design](development/ROOM_AND_WINDOWS.md) | `ROOM_AND_WINDOWS.md` | A proposal for the room before a game and for every window of the launcher: which part gets which space at each display size, the five kinds of window with their movements, where each button stands, presets. <sub>plan</sub> |
| [The launch commands: decisions and reasons](development/COMMANDS.md) | `COMMANDS.md` | The launch commands: what was decided about each, why, and what a change needs. <sub>design</sub> |
| [Scripts beside the command](development/SCRIPTS.md) | `SCRIPTS.md` | The scripts that are no command of scfa: what each does, who starts it, and why it stays. <sub>reference</sub> |
| [Toolchains](development/TOOLCHAINS.md) | `TOOLCHAINS.md` | Where every tool's version is set, for each system. <sub>reference</sub> |
| [PR replay check](development/PR_REPLAY_CHECK.md) | `PR_REPLAY_CHECK.md` | The replays to play before a pull request that can change the simulation, and how to read the result. <sub>guide</sub> |
| [Retail replay parity](development/RETAIL_REPLAY_PARITY.md) | `RETAIL_REPLAY_PARITY.md` | How replays are checked bit for bit against the original game, and the latest results. <sub>report</sub> |
| [x87 math](development/X87_MATH.md) | `X87_MATH.md` | How the simulation gets an Intel x87 unit's exact results on every processor, and how that is proved. <sub>design</sub> |

## Platforms

Folder: [`platforms/`](platforms/). Where the system, the processor, the compiler or a library could change a result of the simulation, and the one way to write each such place.

| Page | File | What it covers |
|---|---|---|
| [What differs between platforms](platforms/README.md) | `README.md` | Each difference by class, with its owner in the code, the right result, its test, and the gaps. <sub>reference</sub> |
| [The faster paths of the 64-bit builds](platforms/faster-paths.md) | `faster-paths.md` | What only a 64-bit build does, by the switch that turns it off, with its files and tests. <sub>reference</sub> |

## Project rules

Folder: [`rules/`](rules/). The rules the build, the commands and the checks follow, one page for each.

| Page | File | What it covers |
|---|---|---|
| [rules/](rules/) | `rules/` | The project's build and tooling rules, one short page each. <sub>reference</sub> |

## Measurements and studies

Folder: [`measurements/`](measurements/). Numbers taken at a date, and experiments with their results. A report says what was true when it was measured.

| Page | File | What it covers |
|---|---|---|
| [Performance](measurements/PERFORMANCE.md) | `PERFORMANCE.md` | How fast the engine simulates and draws against the original game, and what each speed-up gave. <sub>report</sub> |
| [Performance audit of the render stack](measurements/PERFORMANCE_AUDIT.md) | `PERFORMANCE_AUDIT.md` | What each render feature cost on three renderers, November 2026. <sub>report</sub> |
| [Will this game slow down? The maths of the lobby's forecast](measurements/SIM_SPEED_FORECAST.md) | `SIM_SPEED_FORECAST.md` | The article behind the sim speed shown in the lobby, in English and Russian: the model, its tests and its limits. <sub>report</sub> |
| [Simulation bottlenecks](measurements/RESEARCH_PERF_BOTTLENECKS.md) | `RESEARCH_PERF_BOTTLENECKS.md` | Where a simulation tick's time goes, and what the speed-up experiments found. <sub>report</sub> |
| [Network: four ways to connect, a model of each, and bench measurements](measurements/NETWORK_MEASUREMENTS.md) | `NETWORK_MEASUREMENTS.md` | The four ways to connect players compared on simulated networks, with a model that predicts each figure. <sub>report</sub> |
| [Four ways to connect: the same games, the same networks](measurements/NETWORK_COMPARISON.md) | `NETWORK_COMPARISON.md` | Whole 4-player games played four ways on the same simulated networks. <sub>report</sub> |
| [Client-server: network measurements](measurements/SERVER_NETWORK_MEASUREMENTS.md) | `SERVER_NETWORK_MEASUREMENTS.md` | The server design measured on its own: one real internet path and simulated links. <sub>report</sub> |
| [Carried players: lab measurements](measurements/CARRIED_PLAYERS_MEASUREMENTS.md) | `CARRIED_PLAYERS_MEASUREMENTS.md` | What a game gains when its slow PC doesn't simulate, measured in the lab. <sub>report</sub> |
| [Virtualized geometry: what was measured, what was kept](measurements/VIRTUAL_GEOMETRY.md) | `VIRTUAL_GEOMETRY.md` | Whether a Nanite-like system would help Forged Alliance: what was measured and what was kept. <sub>report</sub> |

## For agents and tools

The same content as data, so nothing has to be scraped from a page:

- [index.json](index.json): this index, every page with its group, title, kind and one sentence about it.
- [changelog/data/](changelog/data/): one JSON file for each release, every entry with its type, area, commits.
- [reference/data/lua-api.json](reference/data/lua-api.json): every Lua function with its state, class, help, arguments, return values, whether this engine added it and since which release.
- [reference/data/graphics.json](reference/data/graphics.json): every Video option the engine adds with its choices, default, console variable, renderers and preset values.
- [reference/data/switches.json](reference/data/switches.json): every switch with its kind, area, default and full text.

The pages made from data say so in their first line and name the tool that writes them; change the source and run the tool, don't edit the page.
