# Arranging the interface

Every part of the match's interface can get a place and a size of its own: FAF's panels, and on a touch screen the buttons of the [touch controls](TOUCH_CONTROLS.md).

1. Open **Options > Interface > Arrange the interface** and press **Arrange**. In a match or a replay the game goes on behind it. In the menus the parts are shown as boxes over a still map.
2. Drag a part to its place. Pull the square in its corner to make it larger or smaller, 50 to 250 %. The mouse wheel and the buttons **-** and **+** change the size of the chosen part too.
3. Press **Save**. **Cancel** or Esc takes back what was changed since the window opened.

**Reset** puts the chosen part back where FAF has it, **Reset all** every part. A part that comes near its old place and size takes them by itself. The window with the buttons can be dragged away when it lies over something.

| Part | What it is |
|---|---|
| Economy | mass and energy |
| Map buttons | the pings and the overlays, with the lists that open beside them |
| Menu | the game menu, diplomacy and pause at the top |
| Players | the score, also the one of 4z0t's ScoreBoard |
| Commander and idle units | the pictures at the right edge |
| Control groups | the numbers of the groups at the right edge |
| Orders, Construction, Unit view | the panels at the bottom |
| Objectives | a mission's, in the campaign and in co-op |
| Touch buttons, Tick and cross | the rail of Griff and the buttons of a draft |

The minimap and the chat are windows: they are moved and resized by their own edges, as before.

## What to know

- The places belong to the profile. Each of FAF's three layouts of the interface has its own, as they put the parts at different edges.
- A place is measured from the edge of the window that the part stands at, in units of the interface's size. In another window or at another **Interface size** the part keeps its distance from that edge.
- A part is always drawn inside the window. When a list opens beside it and would not fit, the part moves aside until the list closes.
- Only the drawing and the mouse change. FAF's scripts and UI mods lay the panels out as before, and nothing of it reaches the simulation or the other players.
- A window that a UI mod adds by itself is not in the list.

## How it works

`Control:SetPlacement` ([reference](../reference/lua/CMauiControl.md)) draws a control and all under it elsewhere and at another size, and the engine takes the mouse back into the layout (`src/moho/ui/UiPlacement.h`). `data/scfa/modules/lua/ui/hud/places.lua` has the list of parts and keeps their places in the profile's `scfa_hud_places`; `editor.lua` beside it is the window.
