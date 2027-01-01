<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaSimSpeed_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaSimSpeed_Busy

```lua
boolean, boolean ScfaSimSpeed_Busy()
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

A sim-speed prediction is being made; and one is being made or finished. Ask ScfaSimSpeed_Predict again when it is done.

**Returns**

1. `boolean`: true while a prediction is still to come, but not while only its estimates are being replaced
2. `boolean`: true while anything is being worked out, the exact figures included

## ScfaSimSpeed_NoteGame

```lua
ScfaSimSpeed_NoteGame( table game )
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

The game now starting (players, ai, mapSize, map, simMods), so its end refines this PC's curve.

**Arguments**

1. `table` **game**: `players`, `ai`, `mapSize`, `map` (the map's file) and `simMods` (how many active mods change the sim) of the game that starts

## ScfaSimSpeed_Predict

```lua
table ScfaSimSpeed_Predict( table game )
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

The sim speed the players' probe curves predict for a game (count, curves, players, ai, mapSize, requested, lag), from similar reference games; nil without them.

**Arguments**

1. `table` **game**: `count`, `curves`, `players`, `ai`, `mapSize`, `requested` and `lag`

**Returns**

1. `table`: the prediction, or `pending` while it is being made; `estimates` is true while its `throughput` and `p99` are only near the exact ones (`ui_SimSpeedCompact`), and `finishing` while those are still to come; `refused` is true when the system gave no thread for what is still to come, so ask again a little later; nil without reference games
