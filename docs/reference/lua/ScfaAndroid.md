<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaAndroid_` functions

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaAndroid_OpenGameFiles

```lua
boolean, string ScfaAndroid_OpenGameFiles()
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/NetworkTray.cpp)*

Requests reopening Android's Game files setup screen after the game exits.

**Returns**

1. `boolean` **ok**: true when the app accepted the restart request
2. `string` **why**: the reason when it did not; nil otherwise

## ScfaAndroid_SetAppLanguage

```lua
bool, string ScfaAndroid_SetAppLanguage( string code )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/NetworkTray.cpp)*

Updates Android's per-app locale to match the game language.

**Arguments**

1. `string` **code**

**Returns**

1. `bool`
2. `string`

## ScfaAndroid_StartupLanguage

```lua
string, bool ScfaAndroid_StartupLanguage()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/app/NetworkTray.cpp)*

Returns Android UI language code and whether setup explicitly overrode it.

**Returns**

1. `string`
2. `bool`
