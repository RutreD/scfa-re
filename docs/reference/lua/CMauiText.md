<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CMauiText

3 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CMauiText:GetTextScale

```lua
number CMauiText:GetTextScale()
```

*Interface · since 2026.11.014 · [source](../../../src/moho/ui/CMauiText.cpp)*

**Returns**

1. `number`: the text's scale

## CMauiText:SetEllipsis

```lua
CMauiText:SetEllipsis( boolean on )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiText.cpp)*

With SetClipToWidth, a text wider than the control ends in '...' at the last whole character that fits, instead of being cut through a letter

**Arguments**

1. `boolean` **on**: true to end a text that does not fit in '...'

## CMauiText:SetTextScale

```lua
CMauiText:SetTextScale( number scale, [number pivotX], [number pivotY] )
```

*Interface · since 2026.11.014 · [source](../../../src/moho/ui/CMauiText.cpp)*

Draw the text larger or smaller without moving the layout. The pivots say which point of the control stays put, 0 to 1 across it; the middle by default

**Arguments**

1. `number` **scale**: 1 draws the text at its own size
2. `number` **pivotX** (optional): the point that stays in place, 0 (left) to 1 (right); given together with pivotY
3. `number` **pivotY** (optional): 0 (top) to 1 (bottom)
