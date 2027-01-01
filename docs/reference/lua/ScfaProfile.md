<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaProfile_` functions

4 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaProfile_Answer

```lua
table ScfaProfile_Answer()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherProfile.cpp)*

What became of the last file dialog, once: {chosen=, why=, data=}; nil until then.

**Returns**

1. `table`: `chosen`, `why` and `data` (an imported profile's table); nil until the dialog closed, and after it was read once

**Example**

```lua
ScfaProfile_Import()
-- later, from the frame function:
local answer = ScfaProfile_Answer()
if answer and answer.data then
    ApplyProfile(answer.data)
end
```

## ScfaProfile_Export

```lua
boolean, string ScfaProfile_Export( string name, table table )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherProfile.cpp)*

Asks where to save a profile; ScfaProfile_Answer() says when it is.

**Arguments**

1. `string` **name**: the file name the dialog proposes
2. `table` **table**: the profile to save

**Returns**

1. `boolean` **ok**: true when the dialog opened
2. `string` **why**: the reason when it did not

## ScfaProfile_Import

```lua
boolean, string ScfaProfile_Import()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherProfile.cpp)*

Asks for a saved profile; ScfaProfile_Answer() has it then.

**Returns**

1. `boolean` **ok**: true when the dialog opened
2. `string` **why**: the reason when it did not

## ScfaProfile_Platform

```lua
string ScfaProfile_Platform()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/app/LauncherProfile.cpp)*

'windows', 'linux', 'macos' or 'android'.

**Returns**

1. `string`: `'windows'`, `'linux'`, `'macos'` or `'android'`
