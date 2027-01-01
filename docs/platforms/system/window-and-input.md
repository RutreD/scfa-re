# Window and input

> A window, a screen or a key reaches the simulation only as a command.

## Standard

- **Use:** a command, which goes to every player and into the replay.
- **Never:** the size of a window, a key or a console variable of one player in the simulation.
- **Why:** it is local to one computer. [Nothing local reaches the simulation](../../../CONTRIBUTING.md#sim-parity-the-rule-that-decides-most-reviews).
- **Check:** [`platforms.py check`](../../../tools/docs/platforms.py) refuses a call that asks the system for a window, a key or the mouse in the simulation's files. That a value of one player's screen comes in by another way, no program can see.

<!-- Below: made by tools/docs/platforms.py from the marks in the code. Change a mark and run `render`, don't edit. -->

## Places

None yet.

## Gaps

None known.
