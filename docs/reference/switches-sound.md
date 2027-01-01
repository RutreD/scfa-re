<!-- Made by tools/docs/switches.py from docs/reference/SWITCHES.md: run its `render`, don't edit. -->

# Switches: sound

Each switch with the first sentence of its row. The whole row, with its measurements and the reason for its default, is in [SWITCHES.md](SWITCHES.md) (search for the name) and in [data/switches.json](data/switches.json). [All areas](switches-by-area.md).

| Switch | What it does |
|---|---|
| `snd_CreateEarly` | The user sound manager and its audio engines (XACT, the banks, the language's voice engines) are built on a helper thread while the main thread runs `userInit.lua` and creates the window and graphics device<br><sub>Default: 1 · At start: `/nosndearly` sets 0 (the console comes too late) · Applies: startup</sub> |
| `snd_DistantSounds` | Keeps 3D sounds audible at any distance and zoom, still only where the player's army has explored or sees (`snd_CheckLOS`)<br><sub>Default: 0 · At start: `/con`; `F10 -> Options -> Sound`, "Distant 3D Sounds Min Volume" (percent) · Applies: live</sub> |
| `snd_GameOverFade` | Seconds the world's sounds (units, weapons, explosions, and ambience) take to fade out once a game or replay is over<br><sub>Default: 2 · At start: `/con` · Applies: live</sub> |
| `snd_ReadAhead` | Loading sound banks first reads the start of each file with 8 threads, so the loader finds them in the system's file cache<br><sub>Default: 1 · At start: `/nosndreadahead` turns it off at startup; `/con` · Applies: when banks load</sub> |
| `snd_RetailSpatial` | 3D sound as the original game played it, on the X3DAudio of Windows' `xaudio2_9.dll` (the original imports `X3DAudio1_2.dll`)<br><sub>Default: 1 · At start: `/nosndretailspatial` sets 0 at startup; `/con` · Applies: live</sub> |
