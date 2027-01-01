# Benchmark

Measures how many frames per second your computer or phone draws, always in the same two battles, so that you can compare video options, graphics cards and versions of the game.

**To start it:** Options > Video, at the end of the list: **Measure the frame rate**. Apply your changes first: it measures the options in use. It takes about a minute after the map has loaded, and Esc stops it.

It starts a game of its own on Seton's Clutch with nobody playing. The two sides take no damage, so the number of units stays the same from the first second to the last:

| Battle | Units |
|---|---|
| **Usual battle** | 100 of tech 1 and 2, sixteen aircraft among them |
| **Large battle** | 240, most of them tech 3, eighty aircraft and four experimentals among them |

In each the camera waits 5 seconds, then goes the same way in 20 seconds: down to the fight, low among the units, and up over the shores. Only those 20 seconds count. The mouse, the keys and fingers do nothing meanwhile, except Esc. A battle during which the window was hidden is measured again.

Meanwhile there is no frame rate limit and no vertical sync, and the render resolution doesn't change by itself. Everything else is as you have set it. When it ends, your limit and vertical sync are back.

## What the result says

| Word | What it means |
|---|---|
| **Frames per second** | all frames, divided by the time they took |
| **99 of 100 frames reach** | the frame rate of the slow frames, the same number as **1% low** on the [performance panel](PERFORMANCE_PANEL.md). Far below the row above it: the game stutters |
| **Longest frame** | the worst single stutter |
| **Held back by** | **graphics card**: a lower 3D resolution or fewer effects help. **processor**: they don't. **display**: the system shows no more frames than the display has (or half as many), so the card may be faster than this. **not known**: Direct3D 9 and 11 don't tell |
| **Game speed** | only when the game itself ran slower than it should, which happens when the processor can't keep up with the units |
| **Frames per second last time** | the run before this one, to see what a changed option did. When its renderer, window or render resolution was another, the line under it says which |

The second run in a row is often a little faster than the first, as the graphics card's programs are ready by then. Compare runs with the same window size.

## From the command line

`/benchmark` starts it at once and closes the game after it, also when it could not run. The log then has one line for each battle, which begins with `BENCHMARK: scene`:

```text
main_x64.exe /benchmark /log benchmark.log
```
