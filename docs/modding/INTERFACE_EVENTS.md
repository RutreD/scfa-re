# Interface events

The engine calls these functions of `/lua/ui/game/gamemain.lua` when a script has defined them. The original game has none of them, so a script that also runs there keeps its own way of finding out and treats a call as the faster answer.

A mod can hook `gamemain.lua` to add a function, or wrap one that is there already and call it too.

| Function | When | Arguments |
|---|---|---|
| `OnFocusArmyChanged(old, new)` | The player looks at the game as another army: an observer or a replay viewer changes the army, or a defeated player becomes an observer. It runs before that beat's `OnSync`. | The armies count from 1, as in `ArmyBrains`. -1 is the view of all armies. |
| `OnModifierKeysChanged(shift, ctrl, alt)` | Shift, Ctrl or Alt goes down or up while a game is running. | True for each key that is down now. While the window has no focus or the player types into a text box, none counts as down. |
| `OnOrdersChanged(units)` | The orders of selected units have changed since the last beat: added, removed, moved, finished or, for a factory, another count. A change of the selection alone doesn't count. | The selected units whose orders are different now. |
| `FilterBoxSelection(units)` | The player has boxed units, before the selection changes. | The units that would be selected, with those already selected when Shift is held. Return a list of the ones to select; units that weren't in the list are ignored. Nothing returned: all of them. |
| `OnGameClosing()` | The game is about to close, whatever the reason: the menu, a restart, the end of a replay, the program closing. Units and controls still exist. Orders given here no longer reach the game. | None. |

An error in one of them is written to the log and doesn't stop the game.

```lua
-- hook/lua/ui/game/gamemain.lua of a mod
local previous = rawget(getfenv(), 'OnModifierKeysChanged')

function OnModifierKeysChanged(shift, ctrl, alt)
    if previous then previous(shift, ctrl, alt) end
    if not shift then
        -- leave a mode that lasts as long as Shift is held
    end
end
```
