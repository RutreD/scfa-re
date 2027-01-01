<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaAudio_` functions

2 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaAudio_KeepLauncherMusicOnExit

```lua
void ScfaAudio_KeepLauncherMusicOnExit( keep )
```

*Interface · since 2027.01.001 · [source](../../../src/moho/audio/CUserSoundManager.cpp)*

Keeps launcher menu music alive across the next StopAllSounds call.

**Arguments**

1. **keep**

**Returns**

1. **void**

## ScfaAudio_SetLauncherMusic

```lua
bool ScfaAudio_SetLauncherMusic( on )
```

*Interface · since 2027.01.001 · [source](../../../src/moho/audio/CUserSoundManager.cpp)*

Starts (idempotent) or stops the launcher menu music outside Lua VM lifetime.

**Arguments**

1. **on**

**Returns**

1. `bool`
