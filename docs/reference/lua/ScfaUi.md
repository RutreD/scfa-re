<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: `ScfaUi_` functions

17 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## ScfaUi_Backdrop

```lua
boolean ScfaUi_Backdrop( table areas )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

The glass panels whose world is drawn blurred, each { left, top, right, bottom, cutTopLeft, cutTopRight, cutBottomRight, cutBottomLeft, gentle } in units of the interface (gentle 1: a weaker blur, for all of them), and the control of each, whose transitions the blur follows; returns whether the last frame drew a world behind the interface.

**Arguments**

1. `table` **areas**: a list of `{ left, top, right, bottom, cutTopLeft, cutTopRight, cutBottomRight, cutBottomLeft }` in units of the interface, one for each glass panel

**Returns**

1. `boolean`: whether the last frame drew a world behind the interface

## ScfaUi_Box

```lua
string ScfaUi_Box(
    number widthPixels,
    number heightPixels,
    number radiusPixels,
    string fill,
    [string border],
    [number borderWidth]
)
```

*Interface · since 2026.12.001 · [source](../../../src/moho/ui/UiArtLua.cpp)*

A rounded box, as a texture path.

The picture is drawn once and kept: the same arguments give the same path again.

**Arguments**

1. `number` **widthPixels**: the box's width in units of the interface, 1 to 4096
2. `number` **heightPixels**: its height, 1 to 4096
3. `number` **radiusPixels**: the corners' radius
4. `string` **fill**: the inside's colour: 6 or 8 hex digits, such as `'e0101820'`
5. `string` **border** (optional): the border's colour
6. `number` **borderWidth** (optional): the border's width in units

**Returns**

1. `string`: the path of a texture the engine drew, for `Bitmap:SetTexture`; nil and a message when the arguments are wrong

**Example**

```lua
local panel = Bitmap(parent)
panel:SetTexture(ScfaUi_Box(320, 120, 8, 'e0101820', 'ff2a3a4a', 1))
```

## ScfaUi_BusyBox

```lua
ScfaUi_BusyBox( Control | nil control, string text, boolean remastered, number lightArgb )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiBusyDraw.cpp)*

Where the box the engine shows while the window stalls hangs (under control; the screen's top middle when nil), its words and its look.

**Arguments**

1. `Control | nil` **control**: the control the box hangs under; nil for the top middle of the screen
2. `string` **text**: the box's words
3. `boolean` **remastered**: true for the look of the updated interface
4. `number` **lightArgb**: the colour of the box's light, as one number

## ScfaUi_Corner

```lua
string ScfaUi_Corner(
    number corner,
    number radiusPixels,
    string fill,
    [string border],
    [number borderWidth]
)
```

*Interface · since 2026.12.001 · [source](../../../src/moho/ui/UiArtLua.cpp)*

One rounded corner (0 top left, clockwise), as a texture path.

**Arguments**

1. `number` **corner**: which corner: 0 top left, then clockwise to 3 bottom left
2. `number` **radiusPixels**: the corner's radius, at least 1
3. `string` **fill**: the inside's colour: 6 or 8 hex digits, such as `'e0101820'`
4. `string` **border** (optional): the border's colour
5. `number` **borderWidth** (optional): the border's width in units

**Returns**

1. `string`: the path of a texture the engine drew, for `Bitmap:SetTexture`; nil and a message when the arguments are wrong

## ScfaUi_Edges

```lua
boolean, number, number ScfaUi_Edges( table controls, table out, [string ownerKey], [any owner] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

For each shown control whose layout reads, seven entries in out (control, left, top, right, bottom, depth, alpha); changed when out held other values; gone counts destroyed controls and, with ownerKey, those whose field ownerKey is no longer owner.

**Arguments**

1. `table` **controls**: the list of controls to read
2. `table` **out**: the list that takes seven entries for each shown control: control, left, top, right, bottom, depth, alpha
3. `string` **ownerKey** (optional): a field of each control to compare with `owner`
4. `any` **owner** (optional): what that field must still be for a control to count

**Returns**

1. `boolean` **changed**: true when `out` held other values before
2. `number` **shown**: how many controls were written to `out`
3. `number` **gone**: how many controls were destroyed, or no longer belong to `owner`

## ScfaUi_FrameOnChange

```lua
ScfaUi_FrameOnChange( Control control, number most )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

Calls control's OnFrame only when a control ScfaUi_Edges read changed or was shown or hidden, at least once in most + 1 frames, and in the next frame; 0 calls it every frame again.

**Arguments**

1. `Control` **control**: a control with an `OnFrame` function
2. `number` **most**: the most frames in a row that may pass without a call, 0 to 1000; 0 calls it every frame again

## ScfaUi_GraphBars

```lua
boolean ScfaUi_GraphBars()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

Whether ui_GraphBars is on: Bitmap:SetBars bars are drawn as one GPU shape list per lane.

**Returns**

1. `boolean`: true when `ui_GraphBars` is on

## ScfaUi_Icon

```lua
string ScfaUi_Icon(
    string svgElements,
    number sizePixels,
    string color,
    [number strokeWidth],
    [number viewBox]
)
```

*Interface · since 2026.12.001 · [source](../../../src/moho/ui/UiArtLua.cpp)*

An icon drawn from SVG elements, as a texture path.

**Arguments**

1. `string` **svgElements**: the icon's SVG elements, such as `<path d="..."/>`, without the `<svg>` around them
2. `number` **sizePixels**: the picture's width and height in units of the interface
3. `string` **color**: the colour the strokes are drawn in: 6 or 8 hex digits
4. `number` **strokeWidth** (optional): the strokes' width in the icon's own units; 2 without it
5. `number` **viewBox** (optional): the size of the square the elements are drawn in; 24 without it

**Returns**

1. `string`: the path of a texture the engine drew, for `Bitmap:SetTexture`; nil and a message when the arguments are wrong

**Example**

```lua
local check = '<path d="M5 12l5 5L20 7"/>'
icon:SetTexture(ScfaUi_Icon(check, 24, 'ff8fd3ff', 1.8))
```

## ScfaUi_InterfaceSize

```lua
number, boolean ScfaUi_InterfaceSize( [number pixels] )
```

*Interface · since 2027.01.001 · [source](../../../src/moho/sim/UserLuaSession.cpp)*

A unit of the interface is so many pixels of the picture from here on, 1 by default: root frames, layouts, events and the world view's functions count in units. Nil where Lua enlarges the interface itself (ui_EngineUnits 0). Absent on the original executable.

**Arguments**

1. `number` **pixels** (optional): the pixels of a unit from here on, 0.25 to 10; only asks without it

**Returns**

1. `number`: the pixels of a unit now; nil while `ui_EngineUnits` is off
2. `boolean`: false when the switch went off and the size is still the engine's

## ScfaUi_LoadingInfo

```lua
table ScfaUi_LoadingInfo()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/LoadingInfoLua.cpp)*

The game that is loading: { replay, multiplayer, saved, player = this player's name, scenario = its scenario table, armies = { each army's setup, in order } }; nil when no game loads.

**Returns**

1. `table`

## ScfaUi_NativeLayout

```lua
boolean ScfaUi_NativeLayout()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiLayoutLua.cpp)*

Whether ui.lua solves the layout of its builds in the engine (ui_NativeLayout).

**Returns**

1. `boolean`: true when `ui_NativeLayout` is on

## ScfaUi_QuietFrames

```lua
boolean ScfaUi_QuietFrames( [boolean wake] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

Whether ui_QuietFrames leaves out calls now; wake = true counts a change only Lua knows of, so every control that asked (ScfaUi_FrameOnChange) is called in the next frame.

**Arguments**

1. `boolean` **wake** (optional): true to say that something changed which only Lua knows of

**Returns**

1. `boolean`: whether `ui_QuietFrames` is on

## ScfaUi_SetIcons

```lua
ScfaUi_SetIcons( table icons )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/ui/UiArtLua.cpp)*

The launcher's icons, SVG elements by name, for Bitmap:SetPicture('icon_<name>').

**Arguments**

1. `table` **icons**

## ScfaUi_ShapesActive

```lua
boolean ScfaUi_ShapesActive()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

Whether Bitmap:SetShapes layers are drawn on this renderer; without it a bitmap draws its texture instead.

**Returns**

1. `boolean`: true when shape layers are drawn

## ScfaUi_ShapeScale

```lua
number ScfaUi_ShapeScale( [number scale] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

Units of the interface per design unit for every Bitmap:SetShapes layer (the scale that Lua multiplies by), set when given.

**Arguments**

1. `number` **scale** (optional): the new scale

**Returns**

1. `number`: the scale in use

## ScfaUi_SolveLayout

```lua
boolean ScfaUi_SolveLayout( table rules, table inputs, number scale, table out )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiLayoutLua.cpp)*

The edges of a ui.lua build solved in one call: 19 rule numbers per node, the root's 6 and 4 inputs per node, 6 numbers per node into out.

**Arguments**

1. `table` **rules**: 19 numbers for each node
2. `table` **inputs**: 6 numbers for the root, then 4 for each node
3. `number` **scale**: the interface's scale
4. `table` **out**: takes 6 numbers for each node

**Returns**

1. `boolean`: true when the layout was solved

## ScfaUi_Svg

```lua
string ScfaUi_Svg( number widthPixels, number heightPixels, table layers )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiArtLua.cpp)*

SVG documents drawn at that size, each blurred and faded on its own and laid over each other, as a texture path.

**Arguments**

1. `number` **widthPixels**: the picture's width in units of the interface
2. `number` **heightPixels**: its height
3. `table` **layers**: a list of layers, drawn first to last: each an SVG document as a string, or a table with `svg` (the document) or `file`, and its own `blur`, `opacity` and `inset`

**Returns**

1. `string`: the path of a texture the engine drew, for `Bitmap:SetTexture`; nil and a message when the arguments are wrong
