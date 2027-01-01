<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaBenchmark_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaBenchmark_Measure

```lua
table ScfaBenchmark_Measure( boolean on )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/render/Benchmark.cpp)*

True begins to count frames; false ends that and returns { frames, seconds, fps, lowFps (what 99 % of the frames reach), longestMs, cardWait (the share of the time spent waiting for the graphics card, below 0 when not measured), worldShare, limit = 'card', 'processor', 'display' or 'unknown', hidden (the window was minimized or the game held meanwhile, so the numbers say nothing), renderer, card }, or nothing when no frames were being counted.

**Arguments**

1. `boolean` **on**

**Returns**

1. `table`

## ScfaBenchmark_Start

```lua
bool ScfaBenchmark_Start()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/render/Benchmark.cpp)*

A benchmark begins: until ScfaBenchmark_Stop or the game's end there is no frame rate limit and no vertical sync, and the render resolution doesn't follow the frame rate. False without a renderer.

**Returns**

1. `bool`

## ScfaBenchmark_Stop

```lua
ScfaBenchmark_Stop()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/render/Benchmark.cpp)*

The benchmark ends: the player's frame rate limit and vertical sync are back.
