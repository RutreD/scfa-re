<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaNet_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaNet_Links

```lua
table ScfaNet_Links()
```

*Interface · since 2026.12.001 · [source](../../../src/moho/app/NetDetailsLua.cpp)*

How this game's players are linked: the session's mode, who runs the links, and each link's numbers.

**Returns**

1. `table`: the session's mode, who runs the links, and each link with its numbers

## ScfaNet_PeerStyle

```lua
string ScfaNet_PeerStyle( string id )
```

*Interface · since 2026.12.001 · [source](../../../src/moho/ui/NetLinksLua.cpp)*

A lobby player's own name colour (rrggbb), or nil.

**Arguments**

1. `string` **id**: a lobby player's id

**Returns**

1. `string`: the colour as `rrggbb`; nil when the player set none

## ScfaNet_ReconnectPeer

```lua
boolean ScfaNet_ReconnectPeer( string id )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/NetLinksLua.cpp)*

Request a reconnect for one native link using its text ID from ScfaNet_Links.

**Arguments**

1. `string` **id**: a link's id, as `ScfaNet_Links` gives it

**Returns**

1. `boolean`: true when the reconnect was asked for
