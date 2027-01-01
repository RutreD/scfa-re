<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaLanShare_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaLanShare_Give

```lua
ScfaLanShare_Give( string kind, table files )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LanShare.cpp)*

Gives players on this network the map ('map') or sim mods ('mods') whose folders hold these files, {id = file}, instead of what was given of that kind (ScfaLanShare_State).

**Arguments**

1. `string` **kind**: `'map'` or `'mods'`
2. `table` **files**: a file in each folder to give, by the name it gets: `{ map = '/maps/x/x_scenario.lua' }`

## ScfaLanShare_State

```lua
table | nil ScfaLanShare_State( string kind )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LanShare.cpp)*

{state = 'packing', 'ready' or 'stopped', why, port, key, kib = {id = its files' KiB}, names = {id = a mod's name}, refused = {id = why}}; nil while nothing of that kind is given.

**Arguments**

1. `string` **kind**: `'map'` or `'mods'`

**Returns**

1. `table | nil`: `state` (`'packing'`, `'ready'` or `'stopped'`), `why`, `port`, `key`, `kib`, `names` and `refused`; nil while nothing of that kind is given

## ScfaLanShare_Stop

```lua
ScfaLanShare_Stop()
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/LanShare.cpp)*

Gives nothing any more; a transfer under way ends.
