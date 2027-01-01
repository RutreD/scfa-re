<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CMauiControl

10 functions this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CMauiControl:GetClip

```lua
boolean CMauiControl:GetClip()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiControl.cpp)*

Return whether child controls are clipped to this control's bounds

**Returns**

1. `boolean`: true when child controls are clipped to this control's bounds

## CMauiControl:GetScreenRect

```lua
number, number, number, number CMauiControl:GetScreenRect()
```

*Interface · since 2026.12.007 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

Where the control is on the screen, in units of the interface, its placement and those of the controls above it included

**Returns**

1. `number` **left**: units of the interface from the window's left edge
2. `number` **top**: units from the window's top edge
3. `number` **right**
4. `number` **bottom**

## CMauiControl:IsTransitioning

```lua
boolean CMauiControl:IsTransitioning()
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

Whether a transition of this control runs

**Returns**

1. `boolean`: true while a transition of this control runs

## CMauiControl:SetClip

```lua
CMauiControl:SetClip( boolean clip )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/CMauiControl.cpp)*

Clip child quads and lines (and axis-aligned glyphs) to this control's bounds

**Arguments**

1. `boolean` **clip**: true to cut what the control's children draw at the control's edges

## CMauiControl:SetDrawApart

```lua
CMauiControl:SetDrawApart( apart )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/ui/CMauiControl.cpp)*

True: a new draw begins with this control. For one that changes often, so that what is drawn before it can stay the last frame's (ui_DrawApart)

**Arguments**

1. **apart**

## CMauiControl:SetHideTransition

```lua
CMauiControl:SetHideTransition( table | nil spec )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

The transition Hide() plays before the control leaves the screen; IsHidden() is true at once

**Arguments**

1. `table | nil` **spec**: a transition as `Transition` takes it; nil hides the control at once again

**Example**

```lua
panel:SetShowTransition({ alpha = { 0, 1 }, seconds = 0.15 })
panel:SetHideTransition({ alpha = { 1, 0 }, seconds = 0.1 })
panel:Hide()  -- fades out; panel:IsHidden() is true at once
```

## CMauiControl:SetKeepHidden

```lua
CMauiControl:SetKeepHidden( boolean keep )
```

*Interface · since 2026.12.006 · [source](../../../src/moho/ui/CMauiControl.cpp)*

True: showing the parent leaves this control hidden when a script hid it, and showing this control while its parent is hidden lets it appear together with the parent

`Show` on a parent shows its children too, also one the script has hidden itself. With this set, such a child stays hidden until `Show` is called on the child.

**Arguments**

1. `boolean` **keep**: true to stay hidden when the parent is shown

## CMauiControl:SetPlacement

```lua
CMauiControl:SetPlacement( number scale, number x, number y )
```

*Interface · since 2026.12.007 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

The control and its children are drawn at their layout times scale plus x, y (units of the interface), and the mouse finds them there, for good; 1, 0, 0 takes it back. Their layout stays: events and drags reach them with points in it

The layout stays as it is: `Left`, `Top` and what hangs on them don't change, so the control's own script goes on as before. The control and everything under it are drawn elsewhere and at another size, and the mouse finds them there. Placements of controls inside each other add up. It lasts until it is set again; `SetPlacement(1, 0, 0)` ends it.

**Arguments**

1. `number` **scale**: the size, 0.1 to 10; 1 is the layout's
2. `number` **x**: units of the interface to the right, added after the scaling from the window's left edge
3. `number` **y**: units down, added after the scaling from the window's top edge

**Example**

The panel at half again its size, with its top left corner where it was.

```lua
panel:SetPlacement(1.5, -0.5 * panel.Left(), -0.5 * panel.Top())
```

## CMauiControl:SetShowTransition

```lua
CMauiControl:SetShowTransition( table | nil spec )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

The transition Show() plays (see Transition)

**Arguments**

1. `table | nil` **spec**: a transition as `Transition` takes it; nil shows the control at once again

## CMauiControl:Transition

```lua
CMauiControl:Transition( table spec )
```

*Interface · since 2026.12.005 · [source](../../../src/moho/ui/UiTransitionLua.cpp)*

Fades, slides or scales the control and its children as drawn, in the engine: { alpha, x, y, scale, scalex, scaley (one side alone; each a target, or { from, to }), seconds = 0.2, delay = 0, ease = 'out' ('linear', 'in', 'inout', 'back'), notify = false (calls OnTransitionDone(self, leaving) at the end) }. Layout and hit test stay.

Only the drawing changes: the control's layout and what the mouse hits stay where they are, so nothing has to be laid out again while it runs.

**Arguments**

1. `table` **spec**: `alpha`, `x`, `y`, `scale` (each a target value, or `{ from, to }`), `seconds` (0.2), `delay` (0), `ease` (`'out'`, `'linear'`, `'in'`, `'inout'` or `'back'`) and `notify` (true calls `OnTransitionDone(self, leaving)` at the end)

**Example**

```lua
dialog:Transition({ alpha = { 0, 1 }, y = { 12, 0 }, seconds = 0.18, ease = 'out' })
```
