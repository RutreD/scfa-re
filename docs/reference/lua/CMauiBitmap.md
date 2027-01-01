<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CMauiBitmap

4 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CMauiBitmap:SetBars

```lua
CMauiBitmap:SetBars( table | nil bars )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiBitmap.cpp)*

Filled rectangles drawn as GPU shapes where the GPU can, five values each: left, top, width, height in screen pixels from the bitmap's top-left, and a colour; replaces a SetPlot graph

**Arguments**

1. `table | nil` **bars**: a flat list with five values for each bar: left, top, width, height and a colour string; nil removes the bars

## CMauiBitmap:SetPicture

```lua
boolean CMauiBitmap:SetPicture( string | nil name, [string color], [number strokeScale] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiBitmap.cpp)*

A picture of the interface's vector pack drawn by the GPU in place of the texture, `color` its currentColor, its strokes `strokeScale` times as wide; false when it can't be (no pack, no such picture, no GPU path): the texture stays

**Arguments**

1. `string | nil` **name**: the picture's name in the interface's vector pack; nil goes back to the texture
2. `string` **color** (optional): the colour the picture's `currentColor` parts are drawn in
3. `number` **strokeScale** (optional): how many times as wide the strokes are drawn, above 0 and at most 8

**Returns**

1. `boolean`: false when the picture can't be drawn (no pack, no such picture, no GPU path): the bitmap keeps its texture

**Example**

```lua
local icon = Bitmap(parent)
if not icon:SetPicture('close', 'ffe6edf3') then
    icon:SetTexture(UIUtil.UIFile('/widgets/close.dds'))
end
```

## CMauiBitmap:SetPlot

```lua
CMauiBitmap:SetPlot(
    table | nil values,
    number top,
    string lineColor,
    number lineWidth,
    [string fillColor],
    [number slots]
)
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiBitmap.cpp)*

A line graph across the bitmap drawn as GPU shapes where the GPU can: values spread evenly, the last at the right edge over `slots` places, `top` at the top; widths in design units

**Arguments**

1. `table | nil` **values**: the graph's values, spread evenly across the bitmap; nil removes the graph
2. `number` **top**: the value drawn at the bitmap's top edge
3. `string` **lineColor**: the line's colour
4. `number` **lineWidth**: the line's width in design units
5. `string` **fillColor** (optional): the colour under the line
6. `number` **slots** (optional): how many places the width is divided into; the last value sits at the right edge

**Example**

```lua
local graph = Bitmap(panel)
graph:SetPlot({ 12, 18, 9, 30, 22 }, 40, 'ff8fd3ff', 1.5, '408fd3ff', 60)
```

## CMauiBitmap:SetShapes

```lua
CMauiBitmap:SetShapes( table | nil layers, [number scale] )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiBitmap.cpp)*

Vector layers drawn in place of the texture where the GPU can, each { kind = 'box'|'line'|'circle', l, t, r, b, w, h, cut, round, notch, fill, scan, line, core, glow, halo, haloBlur, intensity, wash, washColor, washAlpha, washBlur, edge, edgeColor, shadow, shadowAlpha, shadowDrop, alpha, points, anchor }, lengths in design units times scale

**Arguments**

1. `table | nil` **layers**: a list of layers, each a table with `kind` (`'box'`, `'line'` or `'circle'`) and the fields the description names; nil goes back to the texture
2. `number` **scale** (optional): by which every length of the layers is multiplied
