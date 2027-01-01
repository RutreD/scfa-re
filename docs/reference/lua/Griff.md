<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `Griff_` functions

21 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## Griff_Answer

```lua
Griff_Answer( number answer )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

griff.lua's answer to the engine's question

**Arguments**

1. `number` **answer**: the answer's number

## Griff_Attack

```lua
Griff_Attack( line, targets )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/ui/Griff.cpp)*

What a route along these world places (x and z of each, from where it began to its end under the cursor) attacks: how many of its waypoints are walked, how many targets, whose x, y, z come into targets, and whether an attack-move to its end follows; nothing where it goes as drawn

**Arguments**

1. **line**
2. **targets**

## Griff_Box

```lua
Griff_Box(
    number count,
    number middleX,
    number middleY,
    number left,
    number top,
    number right,
    number bottom,
    number viewLeft,
    number viewTop,
    number viewRight,
    number viewBottom
)
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

The selection's units on the screen, for Griff's handle, and the map's view; count 0: nothing is selected

**Arguments**

1. `number` **count**: how many units are selected; 0 when none
2. `number` **middleX**: the selection's middle on the screen, x
3. `number` **middleY**: the selection's middle, y
4. `number` **left**: the left edge of the selection's units on the screen
5. `number` **top**: their top edge
6. `number` **right**: their right edge
7. `number` **bottom**: their bottom edge
8. `number` **viewLeft**: the left edge of the map's view
9. `number` **viewTop**: its top edge
10. `number` **viewRight**: its right edge
11. `number` **viewBottom**: its bottom edge

## Griff_Draft

```lua
Griff_Draft( string blueprintId )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Griff's draft opens with this building, or takes it for its next plans

**Arguments**

1. `string` **blueprintId**: the building's blueprint id

## Griff_DraftEnd

```lua
Griff_DraftEnd()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Griff's empty draft ends, as an order mode is armed

## Griff_DraftPlans

```lua
number Griff_DraftPlans()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

How many plans Griff's draft holds; -1 without a draft

**Returns**

1. `number`: how many plans the draft holds; -1 without a draft

## Griff_DraftRefused

```lua
Griff_DraftRefused()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

An order mode was refused while the draft has plans: a hint asks for its tick or cross first

## Griff_Ended

```lua
Griff_Ended()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Griff's game is over: what it set of FAF's goes back

## Griff_Escapes

```lua
boolean Griff_Escapes()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Whether Griff's Esc, the cross, shows: the draft, an armed command mode or the selection to put away

**Returns**

1. `boolean`: whether the cross shows

## Griff_Ghost

```lua
string, number Griff_Ghost( string blueprintId )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

The mesh of a building of Griff's draft and its scale, for its ghost

**Arguments**

1. `string` **blueprintId**: the building's blueprint id

**Returns**

1. `string` **mesh**: the building's mesh
2. `number` **scale**: the blueprint's uniform scale

## Griff_Groups

```lua
Griff_Groups( [table places] )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Each frame: Griff's groups kept, and with `places` their icons, four numbers each into it (x, y, count, all selected); answers how many, their side in the picture's pixels and the colour of one's own strategic icons

**Arguments**

1. `table` **places** (optional): takes four numbers for each group's icon: x, y, count, all selected

## Griff_GroupStored

```lua
Griff_GroupStored( number group, number appended, string before, string after )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

A group of Griff's control groups was stored, by Plus's append (or while FAF's option to steal from other control groups is On) or not: the ids of the units it held before and of those now

**Arguments**

1. `number` **group**: the control group's number
2. `number` **appended**: 1 when the units were added to the group, 0 when they replaced it
3. `string` **before**: the ids of the units the group held before, with commas between them
4. `string` **after**: the ids of the units it holds now

## Griff_Hud

```lua
number, number, number Griff_Hud()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

How the touch layer has Griff's rail, undo button and draft's tick and cross: looks, undo, undoLeft

**Returns**

1. `number` **looks**: how the rail's two buttons look (idle, held or lit) and which other buttons a finger is on, as bits
2. `number` **undo**: the undo button's state: none, offered, or waiting for its undo
3. `number` **undoLeft**: the part of the undo's time that is left

## Griff_HudPlaces

```lua
Griff_HudPlaces( number left, number top, number right, number bottom, number aside, number ... )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Where griffhud.lua drew Box, Plus, the undo's button, the draft's tick and cross and the tick with Plus's +

**Arguments**

1. `number` **left**: the left edge of a piece `griffhud.lua` drew
2. `number` **top**: its top edge
3. `number` **right**: its right edge
4. `number` **bottom**: its bottom edge
5. `number` **aside**: whether the piece stepped aside because something the player opened lies over it
6. `number` **...**: the same five numbers for each further piece

## Griff_Marked

```lua
number, number, number, boolean Griff_Marked()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

The waypoint a resting finger marked for deletion: x, y, z where FAF draws it, and whether FAF's cursor hovers it

**Returns**

1. `number` **x**: where FAF draws the waypoint, x
2. `number` **y**: its height
3. `number` **z**: its z
4. `boolean` **hovered**: whether FAF's cursor hovers it

## Griff_Opened

```lua
Griff_Opened( number left, number top, number right, number bottom, number ... )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

What the player opened of FAF's that shows, which Griff's pieces step aside from

**Arguments**

1. `number` **left**: the left edge of something the player opened
2. `number` **top**: its top edge
3. `number` **right**: its right edge
4. `number` **bottom**: its bottom edge
5. `number` **...**: the same four numbers for each further one

## Griff_Ordered

```lua
Griff_Ordered(
    string commandType,
    number attackMove,
    number clear,
    string unitIds,
    string targetId
)
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

FAF's UI gave an order: a watched gesture's is its record's, any other ends that

**Arguments**

1. `string` **commandType**: the order's kind
2. `number` **attackMove**: 1 for an attack move, 0 otherwise
3. `number` **clear**: 1 when the order replaced the units' queue
4. `string` **unitIds**: the ids of the units that got the order, with commas between them
5. `string` **targetId**: the id of the order's target unit; empty without one

## Griff_Plans

```lua
number Griff_Plans( table places, table ids )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Griff's draft for its ghosts: x, y, z and flags of each plan, line place and aim into places, their buildings' ids into ids; how many

**Arguments**

1. `table` **places**: takes x, y, z and flags for each plan, then the line's place and aim
2. `table` **ids**: takes the plans' blueprint ids

**Returns**

1. `number`: how many plans

## Griff_Shown

```lua
number Griff_Shown( number piece, table values )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/GriffShown.cpp)*

What Griff shows of the touch layer's and the game's (GriffShown.h): the piece's numbers into values; how many

**Arguments**

1. `number` **piece**: which piece
2. `table` **values**: takes the piece's numbers

**Returns**

1. `number`: how many numbers were written

## Griff_Wanted

```lua
boolean Griff_Wanted()
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

Whether the touch scheme Griff is on (Touch_SetScheme), so that it wants Griff_Box

**Returns**

1. `boolean`: true while the touch scheme Griff is on

## Griff_Waypoint

```lua
number, number Griff_Waypoint( number x, number y, number z, number units )
```

*Interface · since 2026.12.004 · [source](../../../src/moho/ui/Griff.cpp)*

As FAF's command graph draws an order of so many units at this world place on the main map: its waypoint's half side and its order line's width, in world units

**Arguments**

1. `number` **x**: the order's place on the map, x
2. `number` **y**: its height
3. `number` **z**: its z
4. `number` **units**: how many units have the order

**Returns**

1. `number` **halfSide**: half the side of the waypoint, in world units
2. `number` **lineWidth**: the order line's width, in world units
