# Keyboard

**Every action that has a default key has one that is there on every keyboard,** also on a laptop and on a small keyboard without number pad, function row, arrows and Home block. FAF's own keys go on working beside them.

## The second keys

| Action | FAF's key | On every keyboard |
|---|---|---|
| Game speed: slower, faster, normal | Num `-`, Num `+`, Num `*` | `-`, `=`, Backspace |
| Frames per second | Num `/` | `/` |
| Pause | Pause | Alt+P |
| Key bindings | F1 | Alt+1 |
| Score | F2 | Alt+2 |
| Quick save | F3 | Alt+3 |
| Diplomacy | F4 | Alt+4 |
| Ping: alert, move, attack, marker | F5, F6, F7, F8 | Alt+5, Alt+6, Alt+7, Alt+8 |
| Network statistics (the hotbuild maps) | F9 | Alt+9 |
| Quick load | Shift+F9 | Shift+Alt+9 |
| Menu | F10 | Alt+0 |
| Connections | F11 | Alt+`-` |
| Objectives | F12 | Alt+`=` |
| Notify settings | Ctrl+Alt+F1 | Ctrl+Alt+1 |
| Split screen: on, off | Home, End | Alt+`]`, Alt+`[` |
| Chat: page up, page down | PageUp, PageDown | Ctrl+`[`, Ctrl+`]` |
| Chat: line up, line down | Shift+PageUp, Shift+PageDown | Ctrl+Shift+`[`, Ctrl+Shift+`]` |
| Layout of the interface: next, previous | Alt+Up, Alt+Down | Ctrl+Alt+`'`, Ctrl+Alt+`;` |
| Repeat build (Alternative hotbuild) | `` ` `` | `\` |
| Look of the interface: next, previous | Alt+Right, Alt+Left | Ctrl+Alt+`=`, Ctrl+Alt+`-` |

- **Num** is the number pad.
- **The function row has one rule:** Alt and the key that is below it on a large keyboard, as small keyboards do it with their Fn key.
- **Keys that you have set stay yours,** and second keys come beside them. A key that you use for something else is yours alone: the action that would have had it there keeps its first key.
- **The key settings show** the key that is set, and the second key after it: `F1, Alt + 1`. Change or clear the key, and the second one goes with it.

## The editor

The map editor has its own commands and follows the same rule. While a play has the keyboard, all but the first two are the game's, whose own pause is Alt+P:

| Command | First key | On every keyboard |
|---|---|---|
| Play, Stop | F5 | Alt+Shift+G |
| Editor's view during a play | F6 | Alt+Shift+V |
| Pause of a play | Pause | Alt+Shift+B |
| Delete selection | Delete | Ctrl+Backspace |
| Frame the whole map | Home | Shift+F |
| Zoom in, zoom out | PageUp, PageDown | Z, X |
| Help | F1 | Shift+`/` |
| Exit | Alt+F4 | Ctrl+Shift+Q |

## The law

**Whatever has a default key works on a small keyboard, too.** The measure is the keyboard of 60 % (61 keys): digits, letters, punctuation, Backspace, Tab, Enter, Space, Esc and the modifiers. Players with a laptop cannot press what they do not have, and would never find out why nothing happens.

Each key belongs to one of three tables in [`smallkeyboard.lua`](../../data/scfa/modules/lua/ui/game/smallkeyboard.lua):

| Table | Keys | A default on it |
|---|---|---|
| `Present` | those that every keyboard has | needs nothing more |
| `Places` | function row, number pad, arrows, Home block, Pause, `` ` `` | gets the key's place as a second key |
| `Never` | mouse, locks, media keys, F13 and higher | is told as a fault: nobody could be sure to have it |

**Why it is proven:** the keys are few, so [`LuaSmallKeyboardTests.cpp`](../../tests/lua/LuaSmallKeyboardTests.cpp) goes through every key with every way to hold the modifiers, and not through examples.

1. **Each key has its answer:** every name in FAF's `keyNames.lua` is in exactly one table.
2. **A place is really there:** it is always a key of `Present`. All larger keyboards have those as well, so one place serves every size.
3. **No two keys meet** as long as no modifier is held.
4. **A default that is not written yet is safe:** each case alone in an empty map is reachable.
5. **Nothing is lost in silence:** with modifiers two keys can meet, such as Alt+F12 and Alt with the `+` of the number pad, as a small keyboard has fewer free keys than there are cases. Each such pair is tried: one of the two gets the place, and the other is told.
6. **In FAF's three presets,** by FAF's own functions: every action is reachable, no place takes a key that is in use, and each of FAF's own keys is as it was.
7. **For a player's own keys** the same functions show that second keys come, that none is stored, and that one goes with the key it stands for.

What the engine puts on a key itself, the editor's commands among it, is held by [`KeyRules.cpp`](../../tests/launch/KeyRules.cpp).

**This page is held, too:** a test reads both tables above. A key that the code has and the page does not, or the other way round, stops the check. The rule in short: [Every default key is on a small keyboard](../rules/every-default-key-is-on-a-small-keyboard.md).

**What a mistake looks like:** the test names the key and this page. When a release of FAF brings a case that nobody knew, the game writes the action and its key into the log.

## How to change it

1. **A new default action:** put it on any key. If that key is not on a small keyboard, it gets its place by itself.
2. **Another place for a key:** change its row in `Places`, then the first table of this page.
3. **A command of the editor:** give it both keys in [`EdApp.cpp`](../../src/editor/EdApp.cpp), such as `"F5, Alt+Shift+G"`.
4. **A new release of FAF:** copy its `lua/keymap/*KeyMap.lua`, `keyNames.lua` and `keymapper.lua` to [`tests/lua/faf-keymap`](../../tests/lua/faf-keymap/).
5. Never take FAF's key away, and never loosen the test: both hit players who are not there to complain.

## How it works

```mermaid
flowchart LR
  P[FAF's preset] --> M[GetCurrentKeyMap: what is stored]
  O[the player's own keys] --> M
  M --> S[GetSecondKeys: worked out, never stored]
  S --> I[GetKeyMappings: the game's input]
  S --> L[GetKeysByAction: what the settings show]
  M --> I
  M --> L
```

1. FAF keeps the keys as a preset, or as a whole map of the player's in the profile.
2. The engine appends [`keymapper.lua`](../../data/scfa/lua/keymap/keymapper.lua) to FAF's file of the same name. Each time the keys are read, `SecondKeys` looks for the actions that a small keyboard cannot reach and gives them the place of their key. Modifiers come on top: Shift+F9 goes to Shift+Alt+9.
3. A place gives way to every key that is really bound: a player's, a mod's, a developer's, and Shift and Alt with a hotbuild key.
4. Nothing of it is stored. Changing or clearing a second key changes the key that it stands for.

## Decisions

| Decision | Why | Refused |
|---|---|---|
| Both keys work | nobody has to learn anew, and FAF's keys stay FAF's choice | moving the action |
| A place for each key, not for each action | an action that comes tomorrow has its place already | a list of actions, which is right only until the next one |
| The game does not guess what the keyboard has | no system knows: the built-in keyboard of a MacBook Pro says that it has a number pad and a Home block (read from its HID descriptor), and has neither. Two keyboards can be there at once, too. A wrong guess would take a key away that somebody needs | leaving a key out by what the hardware says of itself |
| The keyboard of 60 % is the measure | the smallest that many people really use, and every laptop has its keys | keyboards of 40 %, which have not even digits: who buys one sets it up alone |
| Second keys are worked out at reading | they hold for a player's own keys, for a mod's and for presets that FAF adds; nothing old is left behind when a key changes | writing them into the presets: whoever had once changed a key would never get them |
| A hook on FAF's file | it holds for each release of FAF | a whole replaced file, which counts for one release alone |
| Both keys work all the time | a keyboard can go away in the middle of a game, when its battery is empty or its plug comes out. The one that is left serves at once, with nothing to detect or to load again | choosing the keys once at the start, by the keyboard that is there then |
| What is shown is the key that is set, with the second key after it | whoever sets F1 and then reads Alt+1 alone takes it for a fault: the game seems to have changed the key | the second key alone, as it was up to version 2026.12.006 |
| Alt for the function row | small keyboards teach the same with Fn | a free letter for each, which nobody would remember |

## Known holes

| Hole | What can happen | Meanwhile |
|---|---|---|
| The keys for developers and cheats (`debugKeyMap`), the log window on F9 among them | some are on the function row alone | they are no part of a normal game |
| With modifiers some keys share a place | if FAF used two of them in one map, only one could be reached | it does not. The test fails on the day it does, and the log names the action |
| Keys inside a window, such as Delete in the list of saved games | a small keyboard lacks them | the window has a button for each |
| On keyboards of other languages some punctuation is missing or sits elsewhere, such as `-` on a French and `[` on a German one | the second keys on it cannot be reached there; Alt with the digits, Backspace and the letters can | the key settings take any other |
| While a play of the editor runs, its keys for Play and for the view go before the game's | a player who has put an action of their own on Alt+Shift+G loses it there, as on F5 | Settings › Keys of the editor |
| A desktop can keep a chord for itself, such as Alt with the digits in i3, or Ctrl+Alt with VoiceOver on a Mac | the second key does not reach the game | FAF's first key, or another one in the settings |
| The arrows move the camera, too | a small keyboard has none | the mouse at the edge of the screen, or its middle button |
