# Every default key is on a small keyboard

> Whatever has a **default key** has one that is on a keyboard of 60 % too: digits, letters, punctuation, Backspace, Tab, Enter, Space, Esc.

## Why

Laptops and small keyboards have no number pad, function row, arrows or Home block. Whoever sits there presses nothing, sees nothing happen, and never learns why ([#1187](https://github.com/Draiget/scfa-re/issues/1187)).

## How

1. An action of the game: put it on any key. A key that small keyboards lack has its place in [`smallkeyboard.lua`](../../data/scfa/modules/lua/ui/game/smallkeyboard.lua), and the action gets it by itself.
2. A command of the editor, or a key that our Lua adds: give it both keys.
3. **Never** take the first key away: it is the one that players know.
4. Changed a key? Change its row in [Keyboard](../playing/KEYBOARD.md), which has the design and its reasons.

## Example

```cpp
// wrong: nobody with a laptop can start the map
add("play.toggle", "Play", "Play", "F5", ...);

// right
add("play.toggle", "Play", "Play", "F5, Alt+Shift+G", ...);
```

## Guard

[`KeyRules.EveryDefaultKeyIsOnASmallKeyboard`](../../tests/launch/KeyRules.cpp): the editor and our own keys. The game's key maps have a test of their own, which goes through every key with every modifier: [the proof](../playing/KEYBOARD.md#the-law). Both hold the tables of that page to the code.

## Exception

The keys for developers and cheats: they are no part of a normal game.
