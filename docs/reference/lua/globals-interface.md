<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: Global functions (interface)

28 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CopyCurrentReplay

```lua
boolean, string CopyCurrentReplay( string profile, FileName newFilename )
```

*Interface · in the original game · [source](../../../src/moho/sim/UserLuaFiles.cpp)*

Copy the current replay to another file

**Changed in 2026.12.008:** copies the match that played last from the file it was recorded to, also when `/savereplay` chose that file. Before, it copied the profile's LastGame file, which could be an older match. It returns false when that match has no file on this computer or is still being recorded.

**Arguments**

1. `string` **profile**
2. `FileName` **newFilename**

**Returns**

1. `boolean` **saved**
2. `string` **why** (optional): a sentence for the player when `saved` is false

**Example**

```lua
local saved, why = CopyCurrentReplay(profile, 'my best game')
if saved == false then
    WARN(why)
end
```

## GetConsoleVariable

```lua
value GetConsoleVariable( string name )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserLuaQueries.cpp)*

A console variable's value, a number or a boolean; nil when there is none of that name. Engine addition.

**Arguments**

1. `string` **name**: the variable's name, as in the console

**Returns**

1. **value**

## GetDisplayScale

```lua
number GetDisplayScale()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

The system's scale of the display the game window is on: 1.0 at 100 %, 1.5 at 150 %. Absent on the original executable.

**Returns**

1. `number`: 1.0 at 100 %, 1.5 at 150 %

## GetEngineInfo

```lua
table GetEngineInfo()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

The engine running the UI: Name 'faf-re', Version (release or nightly tag), Commit, TestedGameVersions (the FAF game versions its replay checks play), OldestGameVersion and LatestGameVersion (the FAF game versions whose engine patches it carries), CanReturnToLauncher (active launcher match), FafClientStart (FAF's client started this game or replay). Absent on the original executable.

**Returns**

1. `table`: `Name`, `Version`, `Commit`, `TestedGameVersions`, `OldestGameVersion`, `LatestGameVersion` and `FafClientStart`

**Example**

The function does not exist on the original executable, so a mod that runs on both looks it up first.

```lua
local info = rawget(_G, 'GetEngineInfo') and GetEngineInfo()
if info then
    LOG('running on ' .. info.Name .. ' ' .. info.Version)
end
```

## GetEnvironment

```lua
table GetEnvironment()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/render/environment/EnvironmentUserLua.cpp)*

The hour, daylight, weather, fog and exposure being drawn now, whether the map has an environment file, and what the map and the scripts ask (asked).

Describes what is drawn now: the hour, the light, the weather, and the factors on the player's fog, haze and exposure.

**Returns**

1. `table` **environment**: `hour` (the hour of the day, 12 while no day runs), `timeRuns`, `daylight` (1 in full day, 0 in full night), `night`, `weather` (`'clear'`, `'rain'`, `'snow'` or `'storm'`, after the player's option), `weatherAmount`, `fogDensity`, `haze`, `exposureGain`, `exposureKey`, `mapFile` (the map has an environment file) and `asked` (what the map and the scripts ask together, as an environment table)

**Example**

```lua
local now = GetEnvironment()
if now.night and now.weather == 'storm' then
    LOG('a stormy night, hour ' .. now.hour)
end
```

## GetFactoryQueue

```lua
queue GetFactoryQueue( UserUnit unit )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserLuaQueries.cpp)*

What a factory has queued, as a list of { id, count }, without showing it; empty when it has nothing. Engine addition.

`GetCurrentFactoryForQueueDisplay` and `SetCurrentFactoryForQueueDisplay` keep answering for the factory on show.

**Arguments**

1. `UserUnit` **unit**: the factory

**Returns**

1. **queue**

## GetReclaimZoomThreshold

```lua
number GetReclaimZoomThreshold()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

Camera zoom threshold below which props (trees, rocks, wrecks) can be picked for reclaim. Absent on the original executable.

**Returns**

1. `number`: camera zoom threshold below which props can be picked for reclaim (default 150)

## GetRenderFeatures

```lua
GetRenderFeatures()
```

*Interface · since 2026.12.001 · [source](../../../src/moho/render/RenderFeatures.cpp)*

The renderer features of the active graphics API, for the Options screen

## GetReplayKeyframeTicks

```lua
table GetReplayKeyframeTicks()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

The ticks with a keyframe to move back to, in order.

**Returns**

1. `table`: a list of ticks, in order

## GetReplayMomentLines

```lua
table, boolean GetReplayMomentLines( [number from] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

The replay's key moments found ahead of the viewer, as lines of text, from line `from` (1 if not given) on, empty when nothing prepares the replay ahead; and whether more can come (the hidden process still runs). Absent on the original executable.

**Arguments**

1. `number` **from** (optional): the first line wanted; 1 without it

**Returns**

1. `table` **lines**: a list of strings; empty when nothing prepares the replay ahead
2. `boolean` **more**: true while more lines can still come

## GetReplayTotalTicks

```lua
number GetReplayTotalTicks()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

The replay's length in ticks; 0 when not known.

**Returns**

1. `number`: the replay's length in ticks; 0 when not known

## GetSpecialFiles

```lua
{ extension: string, directory: string, files: table<string, string[]> } GetSpecialFiles(
    string type
)
```

*Interface · in the original game · [source](../../../src/moho/sim/UserLuaFiles.cpp)*

Returns a table of strings which are the names of files in special locations (currently SaveFile, Replay)

**Changed in 2026.12.007:** the table also has `info`: by profile, at each name's place in `files`, the record that `GetSpecialFileInfo` returns for that file. A window that shows dates needs no call for each file.

**Arguments**

1. `string` **type**

**Returns**

1. `{ extension: string, directory: string, files: table<string, string[]> }`

**Example**

```lua
local data = GetSpecialFiles('Replay')
for profile, names in data.files do
    for i, name in names do
        LOG(profile, name, data.info[profile][i].SizeBytes)
    end
end
```

## GetSurfaceHeight

```lua
number GetSurfaceHeight( number x, number z )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserLuaQueries.cpp)*

The height of the ground or of the water above it; nil outside a game. Engine addition.

**Arguments**

1. `number` **x**: the place's x on the map
2. `number` **z**: the place's z on the map

**Returns**

1. `number`

## GetTerrainHeight

```lua
number GetTerrainHeight( number x, number z )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserLuaQueries.cpp)*

The ground's height at a place of the map, under any water; nil outside a game. Engine addition.

**Arguments**

1. `number` **x**: the place's x on the map
2. `number` **z**: the place's z on the map

**Returns**

1. `number`

## GetUnitsByCategory

```lua
units GetUnitsByCategory( string expression, boolean onlyIdle, boolean onlyInView )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserCommandLuaFunctions.cpp)*

The player's own units of a category, without selecting them; an empty table when there are none. Engine addition.

The units are those `UISelectionByCategory` would select; the selection stays as it is.

**Arguments**

1. `string` **expression**: category names: a space between two asks for both, a comma for either, such as `LAND MOBILE, NAVAL`
2. `boolean` **onlyIdle**: true for units without orders only
3. `boolean` **onlyInView**: true for units on the screen only

**Returns**

1. **units**

## IssueBlueprintCommandToUnits

```lua
IssueBlueprintCommandToUnits(
    UserUnit[] units,
    string command,
    string blueprintId,
    number count,
    boolean clear
)
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserCommandLuaFunctions.cpp)*

IssueBlueprintCommand for these units of the player; the selection stays as it is. Engine addition.

FAF's Lua has a function of the same name that selects the units for a moment; it can keep the engine's when there is one.

**Arguments**

1. `UserUnit[]` **units**: units of the player's army; others are left out
2. `string` **command**: the order, such as `UNITCOMMAND_BuildFactory`
3. `string` **blueprintId**: what to build
4. `number` **count**: how many
5. `boolean` **clear**: true to drop the orders they have

## LoadFont

```lua
string LoadFont( string path )
```

*Interface · since 2026.11.014 · [source](../../../src/moho/ui/CMauiText.cpp)*

Load a .ttf or .otf under /mods/<mod>/fonts/ and return the family to pass to SetFont, or nil when it is refused

**Arguments**

1. `string` **path**: a `.ttf` or `.otf` file under `/mods/<mod>/fonts/`

**Returns**

1. `string`: the font's family name, to pass to `Text:SetFont`; nil when the file is refused

**Example**

```lua
local family = LoadFont('/mods/mymod/fonts/Orbitron-Bold.ttf')
if family then
    title:SetFont(family, 18)
end
```

## MoveItemInBuildQueue

```lua
boolean MoveItemInBuildQueue( integer from, integer to, UserUnit factory )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/sim/UserLuaUnits.cpp)*

Moves an item of the queue of the factory on show, or of the given one, to another item's place; the unit in production stays first. False when nothing was sent. Engine addition.

An item is a run of orders for one unit type, a row of `GetFactoryQueue`. The unit in production keeps its progress and stays first: an item moved to row 1 comes right behind it, and when row 1 is moved, only the orders after that unit go. The move is sent as orders that the original game knows, so it works in games with other players on it. False in a replay, for a factory of another army, for rows that hold an upgrade, and when nothing would change.

**Arguments**

1. `integer` **from**: the item to move, from 1
2. `integer` **to**: the item whose place it takes, from 1
3. `UserUnit` **factory**: a factory in place of the one on show

**Returns**

1. `boolean`

## QueueMoveCommand

```lua
boolean QueueMoveCommand( number commandId, number targetCommandId )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/ui/UserQueueReorder.cpp)*

**Arguments**

1. `number` **commandId**: the id of the queued order to move
2. `number` **targetCommandId**: the id of the order it is put before

**Returns**

1. `boolean`: true when the request was sent to the simulation

## QueueTakeFirst

```lua
boolean QueueTakeFirst( number commandId )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/ui/UserQueueReorder.cpp)*

**Arguments**

1. `number` **commandId**: the id of the queued order to do first

**Returns**

1. `boolean`: true when the request was sent to the simulation

## ReplayCancelSeek

```lua
ReplayCancelSeek()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

Stops a seek where it is.

## ReplaySeek

```lua
ReplaySeek( number tick )
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

Moves the replay to a tick, either way, keeping the view.

**Arguments**

1. `number` **tick**: the tick to move to; an earlier one loads a keyframe and plays forward from it

**Example**

```lua
local total = GetReplayTotalTicks()
if total > 0 then
    ReplaySeek(math.floor(total / 2))
end
```

## ReplaySeekKind

```lua
string ReplaySeekKind( number tick )
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

What ReplaySeek(tick) would do now: 'load' a keyframe or 'play' forward; nil when nothing or not known yet.

**Arguments**

1. `number` **tick**: a tick of the replay

**Returns**

1. `string`: `'load'` when a keyframe would be loaded, `'play'` when the replay would play forward; nil when nothing would happen or it is not known yet

## ReplaySeekProgress

```lua
table ReplaySeekProgress()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

targetTick, currentTick, progress, restarting; nil when not seeking.

**Returns**

1. `table`: `targetTick`, `currentTick`, `progress` and `restarting`; nil when the replay is not seeking

## ResetEnvironment

```lua
ResetEnvironment()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/render/environment/EnvironmentUserLua.cpp)*

Takes back everything SetEnvironment asked on this side.

Takes back everything the interface's scripts asked with `SetEnvironment`.

## ScfaRenderers

```lua
table ScfaRenderers()
```

*Interface · since 2026.12.006 · [source](../../../src/moho/app/RendererChoice.cpp)*

The graphics_api values this build can start, such as {'d3d9', 'd3d11', 'd3d12', 'vulkan'}.

**Returns**

1. `table`

## SelectCargoUnits

```lua
SelectCargoUnits( table unitList, [boolean addToCurSel] )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/sim/UserLuaUnits.cpp)*

**Arguments**

1. `table` **unitList**: the units to select, such as a transport's cargo; only living units of the player's own army are taken
2. `boolean` **addToCurSel** (optional): true to add to the selection in place of replacing it

## SetEnvironment

```lua
SetEnvironment( table environment )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/render/environment/EnvironmentUserLua.cpp)*

Asks for a time of day, weather, fog and exposure, laid over what was asked before: { time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }, weather = { kind, amount, ramp, programme, loopMinutes }, fog = { density, height, color, dawn, haze }, exposure = { bias, key } }. Visual only; the player's options decide what of it shows.

Asks for a time of day, weather, fog and exposure for this player only, laid over the map's environment file, the sim's calls and what the interface's scripts asked before.

**Arguments**

1. `table` **environment**: an environment table; every section and field is optional: `time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }`, `weather = { kind, amount, ramp, programme, loopMinutes }`, `fog = { density, height, color, dawn, haze }`, `exposure = { bias, key }`. The fields are described in [Map environment](../../modding/MAP_ENVIRONMENT.md)

**Example**

```lua
-- A photo mode: hold the light at sunset and clear the sky.
SetEnvironment({ time = { cycle = false, hour = 19 }, weather = { kind = 'clear' } })
```
