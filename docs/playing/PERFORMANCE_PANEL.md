# Performance panel

Shows how fast the game runs, what it uses of your computer and what holds it back. It is drawn and measured by the engine; nothing of it reaches the simulation, so every player may use it in every game.

With the Remastered UI look, the score panel shows the frame rate all the time, at the right end of the line with the map's name. It is the same number as **FPS** here, and a click on it opens and closes this panel.

**To open and close it:** `/`, on the number pad or beside the right Shift. Shift+F11 opens the large window on the tab Network, and closes it. On a touch screen: **Keys** > **Speed and load**. In the console: `ren_PerformancePanel`.

It opens small, with the numbers alone. The arrow in its corner opens the large window with tabs, bars and a graph, and folds it again; the cross closes both. Only the tabs, the dots, the arrow and the cross take the mouse: a click anywhere else on the panel reaches the game under it.

**To move it:** drag it by the dots beside the arrow. It stays on the screen, and the game remembers its place, also after a restart and in another resolution. **To put it back:** double-click the dots, or `ren_PerformancePanelReset` in the console.

| Tab | What it answers |
|---|---|
| **Overview** | does the game run well, and what holds it back |
| **Graphics** | how even the frames are, and what the graphics card has to draw |
| **CPU** | where the time of a frame goes |
| **Simulation** | does the game's world keep its speed, and which player's computer is the slowest |
| **Network** | is the link good, and whose is the worst |

In the console: `ren_PerformancePanelLarge`, `ren_PerformancePanelTab` and `ren_PerformancePanelReset`.

The panel speaks the language that the game is set to. This page and the JSON of `ren_PerformanceDump` use the English words. All words stand in `src/moho/render/PerformanceWords.cpp`, each beside its English.

## When the game stutters

The panel shows that a frame took long, the game log can say why. On Windows:

1. Turn on **Options > Video > Log the cause of stutter**, also during a game.
2. Play until it has stuttered for a while.
3. Turn it off again, as it costs a little speed.
4. Send the log with **Report a bug** in the launcher.

The log then lists the functions of the game that the processor was in during the frames longer than 25 ms, for the longest one and every 30 seconds for all of them. In the console: `dbg_FrameSampler 25`, and `dbg_FrameSampler 0`.

## For scripts and agents

During a game, `ren_PerformanceDump <file>` writes one JSON reading. Relative paths start at the game's working
directory, as with `ren_InfoDump`. With the panel closed, the command collects ten seconds of frame, simulation and
network history. If the panel already has that history for this game, the next frame supplies the reading. A new
request replaces the file name of any request still collecting. If the game ends first, the request is canceled.
The console and the game log report the full path on success or the reason the dump failed.

Add these lines to a `/testinput` script after the game has started:

```text
con ren_PerformanceDump out.json
waitlog ren_PerformanceDump: wrote
```

`tabs` contains the display rows for Overview, Graphics, CPU, Simulation and Network, including their states and
graph columns. `raw` contains the underlying measurements, including frame timings, hardware use, simulation and
network history. Both use numbered player labels in place of player names.

## What each word means

Each row reads the same way: what the game reaches, and behind the slash what it could be.

| Word | What it counts | Good to know |
|---|---|---|
| **FPS** | frames that the game made in the last second; behind the slash the frame rate limit, if there is one | the higher, the smoother |
| **1% low** | the frame rate that 99 of 100 frames reach, over the last 10 seconds | far below FPS: the game stutters now and then |
| **Displayed FPS** | frames of the last second that reached the screen | lower than FPS: some frames were made for nothing |
| **Sim speed** | how much of the speed that the players have set the game's world reaches: 100 % is as asked. Behind it the speed itself and the one that is set; 1.0x is the normal speed. In a pause the last value stays, paler, and the row is called **Paused at**; after the game's end **Ended at** | below 100 %: a computer in the game cannot keep up, and everybody waits for it |
| **CPU** | how busy all programs together keep the whole processor; then how many cores' worth of it is the game's. Where the system does not tell the whole load (Android): the game's share of all cores | seldom near 100 %: one part of the game's work has to be done by one core, and that is a small share of a processor with many. The tab CPU tells the game and the other programs apart |
| **GPU** | the share of the time from the first command of each frame to its end on the graphics card, short waits for the processor in between included; then its time for one frame, and how long a frame lasts | near 100 %: the card is at its limit |
| **RAM** | main memory that the game uses, and what the computer has | the number that Task Manager and Activity Monitor show |
| **VRAM** | graphics memory that the game uses, and what the driver lets it use | on Apple computers and on graphics chips inside the processor this is a part of the RAM |
| **Limited by** | what holds the game back now; on the tab Simulation what keeps the game's world from running faster | see below |
| **Reason** | the number that shows it | |
| **Without it** | how fast the game could go if that did not hold it back, and what would stop it there | an estimate; left out when no number tells |

**Graphics**

| Word | What it counts | Good to know |
|---|---|---|
| **Frame time** | the longest frame of each tenth of a second, over the last 10 seconds, the newest at the right; the number is the longest of all | the line across is the frame that the limit asks for; a peak above it is a stutter |
| **Resolution** | the size of the picture in pixels | |
| **3D resolution** | the size at which the game's world is drawn, and its share of the picture's width and height | below 100 %: drawn smaller and enlarged, which spares the graphics card; above: drawn larger and shrunk, which costs it time and memory |
| **Draw calls** | orders to the graphics card for one frame | many of them cost the processor time |
| **Triangles** | what those orders draw | many of them cost the graphics card time |
| **Renderer** | the graphics interface in use | |
| **Vertical sync** | whether frames wait for the display | |

**CPU**

| Word | What it counts | Good to know |
|---|---|---|
| **This game** | the game's share of all processor cores, and the same in whole cores | |
| **Other programs** | what all other programs and the system take of them | red: they fill the processor, so closing some of them helps |
| the kinds of cores, such as Super, Performance and Efficiency | one small bar for each core: how busy all programs together keep it. The fastest kind stands first, with the name that the system gives it | yellow: this core is full. No system tells which program filled which core |
| **Filled by** | who has reached the processor's limit: other programs, the game on all cores, or the game on one thread | one thread: more cores do not help, faster ones do |
| **Longest** | the longest frame of the last 10 seconds; on the tab Simulation the longest tick | |
| **Work, longest** | the longest work of the game's main thread in each tenth of a second, over the last 10 seconds | red while a frame rate limit is set: this computer's processor cannot hold the limit |
| **Work** | the part of a frame in which the game's main thread works | the four parts together are the whole frame |
| **Wait for limit** | the part in which it waits because of the frame rate limit | |
| **Wait for display** | the part in which it waits for the display | |
| **Wait for GPU** | the part in which it waits for the graphics card | |

**Simulation**

| Word | What it counts | Good to know |
|---|---|---|
| **Tick** | the time of one step of the game's world, ten of which make a second of the game; behind the slash the time that a step may take at the speed that the players have set | above it: this computer cannot keep up |
| **Last 10 s** | the first graph: the speed against the speed that the players have set, twice a second. The second: the longest tick of each tenth of a second against the time that it may take | the speed sags and the ticks do not: another player's computer is the slow one |
| a player's name | the speed that this player's computer can hold (10.0x stands for that and more), the slowest first, at most eight | the first one holds the game back when it is below the speed set |

**Network**

| Word | What it counts | Good to know |
|---|---|---|
| **Connection** | whether the players are linked to each other, or all to a server | |
| **Ping** | the time that a packet takes to the server and back; behind it how much that time changes from one packet to the next (jitter) | a steady 100 ms plays better than one that jumps between 40 and 100 |
| **Longest ping** | the same to the player with the worst link | |
| **Last 10 s** | the first graph: the ping. The second: the steps in hand; a full red column is a moment in which the game stood still and waited | |
| **Packet loss** | the share of the packets that never came | what is lost is sent again, and that takes time |
| **Largest loss** | the same on the worst link of all players | |
| **Packets** | how many come in, and behind it go out, each second | |
| **Resends** | packets sent again because no answer came; behind it those sent twice on purpose while a link is bad | many: a player's line loses packets |
| **Data** | what the server sends you each second | |
| **Steps in hand** | steps of the game that this computer may compute at once, because the orders of all players are here. In a game on a server: steps between the newest one that came and the one on your screen, and how many the game wants to keep | none left: the next late packet stops the game |
| **Waits** | how often the game had to wait for somebody since the panel was opened, and for how long in all; during a wait for whom | |
| a player's name | the ping to this player, the worst first, at most eight; behind it the packets lost, and "relay" when the packets go by way of a relay server, or "Steam" when they go over Steam. The line under it: how many steps that computer is behind yours, and the packets sent to it again | the colour is that of the worse of ping and loss |

Only in a game on a server:

| Word | What it counts | Good to know |
|---|---|---|
| **Reconnects** | how often the link to the server was made anew | |
| **Late steps** | steps that came later than they were to be shown; behind it how late nearly all of them are at most | the game then keeps more steps in hand |
| **Guessed steps** | steps that your screen showed by guessing on, as the true one was not here yet | units may jump a little when it comes |
| **Missing steps** | steps that were not here when their turn came, and how long the picture stood still for them | |
| **Catch-ups** | how often the game ran faster for a moment to make up for a wait | |
| **Prediction** | whether your own units move at once, before the server has answered | |
| **Corrections** | how often the server's answer was another one than that guess, and by how much, in units of the map | |
| the last rows | what the server's data is made of, and the share of each part | |

Ping is green below 150 ms, yellow below 300 ms, else red. Loss is green below 1 %, yellow below 3 %, else red.

A number that your system does not tell is left out. Android does not tell what other programs do. All are the game's own, not those of the whole computer.

| Colour | FPS and Sim speed | RAM and VRAM |
|---|---|---|
| green | at the target | |
| yellow | below 95 % of it | 90 % full |
| red | below 80 % of it | 95 % full |

In a graph each column has the colour of its own moment:

| Colour | Frame time | Work and Tick | Speed |
|---|---|---|---|
| green | as the limit asks | below 80 % of what it may take | at the target |
| yellow | a quarter longer | 80 % of it | below 95 % of it |
| red | twice as long: a frame is missing | all of it and more | below 80 % of it |

Without a frame rate limit a frame is held against the usual one of these ten seconds.

The frame, the lines and the bars have the colours of your faction. Green, yellow and red always mean the state.

On a small screen the bars are left out, then what stands behind the slash.

## Limited by

**The picture**

| It says | Reason, for example | What helps |
|---|---|---|
| **Frame rate limit** | Set to 100 FPS | nothing needed; or a higher limit in Options > Video |
| **Vertical sync** | Waiting 8.0 of 16.7 ms | nothing needed |
| **The display** | Waiting 8.0 of 16.7 ms | the same without vertical sync: the display has no room yet for another picture; nothing needed |
| **GPU** | Busy 9.8 of 10.0 ms | a lower 3D resolution, fewer effects |
| **Unknown** | Vulkan and Direct3D 12 tell it | Direct3D 9 and 11 do not say how long the game waits; the other numbers are right there too |
| **CPU, main thread** | Busy 9.0 of 10.0 ms, or: Other programs use all cores | fewer units on the screen, a smaller interface; or closing other programs. A better graphics card does not help |

**Without it** answers: is it worth it to raise the limit, or to buy a faster graphics card? "About 200 FPS (GPU)" says that the game would go up to about 200 frames per second, and that the graphics card would stop it there. It is an estimate: a card with little to do runs slower to save power, so it may do more.

**The simulation**

Every computer in a game computes the same world, so the slowest one sets the speed for all.

| It says | Reason, for example |
|---|---|
| **Chosen game speed** | Set to 1.0x: the game runs as asked; "Without it" names the computer that would be too slow first |
| **This computer**, or a player's name | Reaches 0.8x at most |
| **This computer** | A step takes 120 ms, 100 are allowed |
| **Waits for** a player | Orders have not arrived: the network, or that computer is late |
| **Unknown** | none of these |

## How it is measured

| Rule | Why |
|---|---|
| A rate is what was counted divided by the time in which it was counted | a mean of rates, or a value smoothed twice, shows more frames than there were |
| All numbers change together, twice a second | they can be read, and belong to the same moment |
| Each number stands for one second, the 1% low for ten | long enough to be steady, short enough to follow the game |
| The 1% low is the 99th percentile of the frame times, written as a rate; it needs 100 frames | the same as in MangoHud and CapFrameX's "P1" |
| In a pause, what only a running game makes stands: its speed, the reason of that speed, its ticks and their graphs. Frames, processor, card, memory and pings go on | they would else fall to nothing, and their last values are what one pauses to read; they are counted on a clock that stands in a pause, so the graphs go on after it without a gap |
| Closed with no dump pending, the panel measures nothing | [the engine passes it with every frame](#what-the-closed-panel-costs) |

| Part | Where |
|---|---|
| Arithmetic and rows | [`PerformanceReading.cpp`](../../src/moho/render/PerformanceReading.cpp), held by [`PerformanceReadingTests.cpp`](../../tests/render/PerformanceReadingTests.cpp) |
| The Network tab's history | [`PerformanceNetwork.cpp`](../../src/moho/render/PerformanceNetwork.cpp), held by [`PerformanceNetworkTests.cpp`](../../tests/render/PerformanceNetworkTests.cpp) |
| What a closed panel costs | [`PerformanceHooks.h`](../../src/moho/render/PerformanceHooks.h), held by [`PerformanceHooksTests.cpp`](../../tests/render/PerformanceHooksTests.cpp) |
| Where it stands once it was moved | [`PerformancePlace.h`](../../src/moho/render/PerformancePlace.h), held by [`PerformancePlaceTests.cpp`](../../tests/render/PerformancePlaceTests.cpp) |
| Drawing | [`PerformancePanel.cpp`](../../src/moho/render/PerformancePanel.cpp) |
| What the renderers count | [`FrameCounters.h`](../../src/scfa/gal/FrameCounters.h) |
| What each system tells of processor time and memory | [`ProcessUsage.h`](../../src/platform/ProcessUsage.h) |

## What the closed panel costs

The engine meets the panel in six places: at the frame's sync, at the frame rate limit, at the frame's start, where a renderer waits for the display, at each mouse message and where the frame is drawn. Each is an inline check of a flag in [`PerformanceHooks.h`](../../src/moho/render/PerformanceHooks.h) or [`FrameCounters.h`](../../src/scfa/gal/FrameCounters.h); with the panel closed and no dump asked for, nothing behind it is called.

Measured: all six together take 0.6 ns (200 million rounds, three times, against an empty function; Apple M4, the project's LLVM at `-O2`). At 100 frames per second that is less than a ten-millionth of the time.

One thing is there before the panel opens: on Vulkan the device is made with the extension that tells when a frame was displayed, where the driver has it, as an extension cannot be added later. No time is asked for until the panel opens.

[`PerformanceHooksTests.cpp`](../../tests/render/PerformanceHooksTests.cpp) holds this: it puts counters in the panel's place, and refuses engine code that includes the panel by another header.
