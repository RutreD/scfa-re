<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: Global functions (simulation)

10 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CreateLight

```lua
number CreateLight(
    Entity | nil entity,
    string | number | nil bone,
    number r,
    number g,
    number b,
    number radius,
    number intensity
)
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

The light follows the bone until the entity dies or `DestroyLight` is called. With no entity the light stands at a point of the map; place it with `SetLightPosition`. Lights are drawing only: nothing in the simulation reads them back, they are not part of the checksum, and a handle comes back whatever Dynamic Lights is set to, so the same script runs for every player.

**Arguments**

1. `Entity | nil` **entity**: the unit, projectile or prop that carries the light; nil for a light at a point of the map
2. `string | number | nil` **bone**: the bone the light sits on, by name or index; read only when an entity is given
3. `number` **r**: red, 0 to 1
4. `number` **g**: green, 0 to 1
5. `number` **b**: blue, 0 to 1
6. `number` **radius**: how far the light reaches, in world units
7. `number` **intensity**: brightness, 0 to 100

**Returns**

1. `number` **id**: the light's handle for the other light functions; 0 when no light was made

**Example**

A warm light above a unit's turret that goes out after three seconds.

```lua
local id = CreateLight(unit, 'Turret', 1.0, 0.7, 0.3, 12, 40)
if id ~= 0 then
    SetLightOffset(id, 0, 0.5, 0)
    ForkThread(function()
        WaitSeconds(3)
        DestroyLight(id)
    end)
end
```

## DestroyLight

```lua
boolean DestroyLight( number id )
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

Removes a light. A light on an entity also ends by itself when the entity dies.

**Arguments**

1. `number` **id**: the handle `CreateLight` returned

**Returns**

1. `boolean` **ok**: true when the light existed

## DrawScreenTable

```lua
DrawScreenTable( number x, number y, table rows, [Color color], [number size] )
```

*Simulation · since 2026.12.005 · [source](../../../src/moho/sim/SimDebugTextLua.cpp)*

Debug lines pinned at screen pixels x, y, drawn this tick; each row a string or { label, value }

**Arguments**

1. `number` **x**: the first line's left edge, in screen pixels
2. `number` **y**: the first line's top, in screen pixels
3. `table` **rows**: the lines, at most 64: each a string, or `{ label, value }`, written as `label: value`
4. `Color` **color** (optional): the text's colour; white without it
5. `number` **size** (optional): the text's size, 6 to 64

**Example**

```lua
DrawScreenTable(40, 200, {
    'Army 1',
    { 'mass', brain:GetEconomyStored('MASS') },
    { 'units', brain:GetCurrentUnits(categories.ALLUNITS) },
}, 'ff80ff80')
```

## DrawWorldText

```lua
DrawWorldText( Vector position, string | number | boolean text, Color color, [number size] )
```

*Simulation · since 2026.12.005 · [source](../../../src/moho/sim/SimDebugTextLua.cpp)*

A debug label at a point on the map, drawn this tick

A debugging aid: the label shows for the tick it was drawn in, so draw it every tick while it should stay.

**Arguments**

1. `Vector` **position**: the point on the map the label stands at
2. `string | number | boolean` **text**: what to write; numbers and booleans are written as Lua prints them
3. `Color` **color**: a colour as the game's Lua writes it, such as `'ffff8000'`
4. `number` **size** (optional): the text's size, 6 to 64

**Example**

```lua
ForkThread(function()
    while not unit.Dead do
        DrawWorldText(unit:GetPosition(), unit:GetHealth(), 'ffffff00', 14)
        WaitTicks(1)
    end
end)
```

## ResetEnvironment

```lua
ResetEnvironment()
```

*Simulation · since 2026.12.005 · [source](../../../src/moho/render/environment/EnvironmentLua.cpp)*

Takes back everything SetEnvironment asked on this side.

Takes back everything the sim's scripts asked with `SetEnvironment`: the map's environment file and the defaults show again.

> [!WARNING]
> Visual only, and not stored in a saved game: a script that needs it after loading asks again. In a game hosted on a dedicated server the sim's scripts run on the server and the call does not reach the players; the map's environment file does.

## SetEnvironment

```lua
SetEnvironment( table environment )
```

*Simulation · since 2026.12.005 · [source](../../../src/moho/render/environment/EnvironmentLua.cpp)*

Asks for a time of day, weather, fog and exposure, laid over what was asked before: { time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }, weather = { kind, amount, ramp, programme, loopMinutes }, fog = { density, height, color, dawn, haze }, exposure = { bias, key } }. Visual only; the player's options decide what of it shows.

Asks for a time of day, weather, fog and exposure for every player, laid over what the map's environment file says and over what the sim's scripts asked before, so a call can change one thing and leave the rest. The player's options decide what of it shows. A value the engine cannot use is named in the log and the rest of the table is used.

> [!WARNING]
> Visual only, and not stored in a saved game: a script that needs it after loading asks again. In a game hosted on a dedicated server the sim's scripts run on the server and the call does not reach the players; the map's environment file does.

**Arguments**

1. `table` **environment**: an environment table; every section and field is optional: `time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }`, `weather = { kind, amount, ramp, programme, loopMinutes }`, `fog = { density, height, color, dawn, haze }`, `exposure = { bias, key }`. The fields are described in [Map environment](../../modding/MAP_ENVIRONMENT.md)

**Example**

```lua
-- Night falls when the mission's second part begins.
SetEnvironment({ time = { cycle = false, hour = 23 }, weather = { kind = 'storm' } })
```

## SetLight

```lua
boolean SetLight( number id, number r, number g, number b, number radius, number intensity )
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

Changes a light's colour, reach and brightness.

**Arguments**

1. `number` **id**: the handle `CreateLight` returned
2. `number` **r**: red, 0 to 1
3. `number` **g**: green, 0 to 1
4. `number` **b**: blue, 0 to 1
5. `number` **radius**: how far the light reaches, in world units
6. `number` **intensity**: brightness, 0 to 100

**Returns**

1. `boolean` **ok**: false when no light has that handle

## SetLightOffset

```lua
boolean SetLightOffset( number id, number x, number y, number z )
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

Moves a light away from its bone. The offset is in the bone's own space, so it turns with the bone.

**Arguments**

1. `number` **id**: the handle `CreateLight` returned
2. `number` **x**: offset from the bone along its x axis, in world units
3. `number` **y**: offset along the bone's y axis
4. `number` **z**: offset along the bone's z axis

**Returns**

1. `boolean` **ok**: false when no light has that handle

## SetLightPosition

```lua
boolean SetLightPosition( number id, number x, number y, number z )
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

Places a light that was made without an entity at a point of the map.

**Arguments**

1. `number` **id**: the handle `CreateLight` returned
2. `number` **x**: position on the map
3. `number` **y**: height
4. `number` **z**: position on the map

**Returns**

1. `boolean` **ok**: false when no light has that handle

**Example**

```lua
local id = CreateLight(nil, nil, 0.4, 0.6, 1.0, 20, 60)
local pos = unit:GetPosition()
SetLightPosition(id, pos[1], pos[2] + 2, pos[3])
```

## SetLightSpot

```lua
boolean SetLightSpot( number id, number dx, number dy, number dz, number coneDegrees )
```

*Simulation · since 2026.12.001 · [source](../../../src/moho/effects/rendering/EffectLuaStartupRegistrations.cpp)*

Turns a light into a spotlight that shines along a direction.

**Arguments**

1. `number` **id**: the handle `CreateLight` returned
2. `number` **dx**: the direction the spotlight points, in the bone's own space
3. `number` **dy**: the direction's y part
4. `number` **dz**: the direction's z part
5. `number` **coneDegrees**: the cone's angle in degrees; 0 or less makes it a point light again

**Returns**

1. `boolean` **ok**: false when no light has that handle
