<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaSimProbe_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaSimProbe_Parse

```lua
table ScfaSimProbe_Parse( string text )
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

A probe curve's text as a table (build, cpu, cpus, time, seconds, gcBase, gcPerByte, steps), or nil.

**Arguments**

1. `string` **text**: a probe curve as text

**Returns**

1. `table`: `build`, `cpu`, `cpus`, `time`, `seconds`, `gcBase`, `gcPerByte` and `steps`; nil when the text is no curve

## ScfaSimProbe_Start

```lua
boolean ScfaSimProbe_Start()
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

Measures this PC's sim speed in the background.

**Returns**

1. `boolean`: true when the measurement started

## ScfaSimProbe_State

```lua
table ScfaSimProbe_State()
```

*Interface · since 2026.12.005 · [source](../../../src/headless/SimProbeLua.cpp)*

The sim-speed probe: running, step, steps, elapsed, finished, outcome, curve, cpuScore, stale.

**Returns**

1. `table`: `running`, `step`, `steps`, `elapsed`, `finished`, `outcome`, `curve`, `cpuScore` and `stale`
