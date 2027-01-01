<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CUIWorldView

2 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CUIWorldView:IsInView

```lua
boolean CUIWorldView:IsInView( Vector position )
```

*Interface · since 2026.11.016 · [source](../../../src/moho/ui/CUIWorldViewEvents.cpp)*

Whether a point of the map is inside what this view's camera sees. A point behind the camera projects onto the screen mirrored, so check this before using a projected position.

**Arguments**

1. `Vector` **position**: a point on the map

**Returns**

1. `boolean`: true when the point is in the camera's view

**Example**

```lua
local view = import('/lua/ui/game/worldview.lua').viewLeft
if view:IsInView(position) then
    local screen = view:Project(position)
end
```

## CUIWorldView:SetIgnoreUnits

```lua
CUIWorldView:SetIgnoreUnits( boolean ignore )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/ui/CUIWorldViewEvents.cpp)*

While it is on, no unit counts as under the cursor in this view, so orders go to the ground. Engine addition.

For orders that go to the ground on purpose, such as a forced move, in place of a small `ui_SelectTolerance`.

**Arguments**

1. `boolean` **ignore**: true while units under the cursor don't count
