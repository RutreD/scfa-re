# Replay viewer

How the timeline bar moves through a replay, and why a click sometimes loads a saved position and sometimes plays through the game. The code is in `src/moho/sim/ReplayTimeline.cpp` and `data/scfa/modules/lua/ui/game/replay_timeline.lua`.

## Your own copy of a FAF game

Each game on FAF's main server that you play from the launcher leaves a replay on your own disk, also when FAF's vault has none. It is in `FAF` inside the replay folder, named `<game id>-<your login>.fafreplay`, and the launcher's Replays page lists it. A second recording of the same game, as after a rejoin, gets ` (2)` at the end of its name. A page that was open before shows it after Rescan.

- A game that you quit before its recording ended leaves a replay too, marked as not complete.
- A game that crashes leaves none, because the recording is in memory until the game ends.
- The launcher deletes none of these files. Three games of two players, 43 to 52 minutes long, took 62 to 80 KB each.

The code is in `src/moho/app/KeptReplays.cpp` and `src/online/ReplayRelay.cpp`.

## The bar

The bar sits at the bottom of the screen and appears when the mouse reaches that edge. `Ctrl-T` keeps it shown. Click or drag to choose a time. A move keeps the session, the camera and the UI.

Thin lines on the bar are keyframes: full saves of the game state, every 30 seconds of game time by default. A click within 3 pixels of a line goes to that keyframe.

While a move is under way, a strip above the bar shows the target. `Esc` or Cancel stops a fast forward where it is. A load can't be stopped, and `Esc` waits for it.

## Jump or fast forward

Hovering or dragging shows what a click at that time would do, next to the time:

| Label | Colour | What the click does |
|---|---|---|
| **Jump** | blue | Loads a keyframe at or before the target into a new sim, holds the picture, plays any ticks left to the target, then shows the result |
| **Fast forward** | amber | Plays every tick from where the replay is now to the target, as fast as the sim can |
| none | | Nothing to decide: the time is the current one, or a load is under way and the replay's position isn't known until it ends |

The label and the click use the same function, so they agree, unless the numbers below change between the hover and the click.

### The rule

- **Going back always jumps.** A sim can't run backward. With no keyframe before the target, the new sim starts from the replay's beginning.
- **Going forward jumps only when that saves time:**

  `ticks skipped > load time × ticks per second`

  Ticks skipped runs from the current tick to the newest keyframe at or before the target. With no keyframe there yet, the click fast forwards.

Both numbers are measured on the machine running the game. They start at 5 seconds and 100 ticks per second. The load time updates after every load. The speed updates after any run of at least 50 ticks, whether it followed a load or was a fast forward.

### Why two keyframes ahead can fast forward

Every keyframe is a full save and could be loaded. A short forward move just doesn't gain anything from it, because loading replaces the whole sim. One run early in a game:

| Move | Ticks | Took | Done by |
|---|---|---|---|
| 156 to 921 | 765 | 3.9 s | Jump, with the limit at about 310 ticks (3.3 s × 94 ticks per second) |
| 1248 to 1521 | 273 | 1.2 s | Fast forward, measuring about 228 ticks per second |
| 1552 to 2121 | 569 | 3.2 s | Fast forward, with the limit now at about 750 ticks (3.3 s × 228) |

The last move crosses two keyframes (600 ticks apart at most), and a load would have taken about as long. A game gets slower to simulate as it grows, so the limit should drop and the same distance should start to jump.

The limit also moves with each measurement: a slow run after a load lowers it, and a quick fast forward raises it. That is why the same distance can jump at one time and fast forward at another.

## Where keyframes come from

A hidden copy of the game's exe (no window, below normal priority) writes a replay's keyframes ahead of the viewer, so a first move forward can load one. They are compressed with zstd and kept in `replay_keyframes\<process id>` next to the exe, on macOS next to `scfa_client.app` (in the temporary folder's `scfa_replay_keyframes` when that folder can't be written, and for the installed Mac app), and removed when the replay ends or the next one starts. A keyframe only loads in the exe that wrote it.

While the hidden process hasn't reached a time yet, there is no keyframe to load there, and a forward click plays through. New lines appear on the bar as keyframes get written.

The hidden process has to be faster than the viewer to stay ahead. At normal speed it is, by far. At +10 the viewer plays 100 ticks a second, and other programs that keep the processors busy, or a very large battle, can make the hidden process slower than that, as it runs below normal priority. The viewer then overtakes it. It saves no keyframes of its own even so, as each save would stop its sim for half a second: the hidden process goes on behind it, and a move back to a time it hasn't reached yet loads its last keyframe and plays from there.

Android has no hidden process: the viewer saves every keyframe itself, and the game stands still while it does, about half a second on a phone late in a game. So that this takes at most 5% of the time at any speed, the next keyframe also waits twenty times as long as the last save took, in real time. At +10 they come about every 1,000 ticks instead of every 300, never more than 3,000 apart, so a move back can take longer there.

## Key moments and the wave

The marks on the bar are the match's key moments: commanders lost, experimentals finished and lost, game enders (experimental structures such as the Paragon or Yolona Oss), nuke launches, and each player's first Tech 2 and Tech 3 factory. Behind them, a wave shows how much mass all players lost in each stretch of the game, so the fights stand out. Moments still to come, and the wave past the current time, show only with the eye open.

The hidden process finds them as it plays ahead. Each beat it reads only what the game hands out. One part is the unit records: a unit's blueprint when it is made, and when it stops being built. The other is the Lua data synced to a viewer, decoded into a Lua state of its own: FAF's score (`Sync.Score`) and nuke launches (`Sync.NukeLaunchData`). It never touches the game itself, so the keyframes it saves stay exact. It writes them to `moments.txt` in its folder (the format is in `src/headless/ReplayMoments.h`), and the viewer reads new lines once a second (`GetReplayMomentLines` in UI Lua, `data/scfa/modules/lua/ui/game/replay_events.lua`).

A unit counts only when it was seen being built: units an army is given (full share, a gift), captures, and units a map or script places whole make no moment. The Quantum Gateway is not a Tech 3 factory here, and the Novax's satellite is not an experimental of its own. Nukes are what FAF itself announces as a nuclear launch, the UEF commander's Billy and the Yolona Oss among them.

With Replay background preparation off, the bar falls back to the score the viewer itself receives: only commanders and experimentals, and only once the replay has played past them. When the hidden process stops before the replay's end (the option turned off midway, or a failure), the score takes over past the last moment it wrote.

## Options

Under Options > Gameplay:

| Option | What it changes |
|---|---|
| Replay keyframe spacing | Game time between keyframes. Closer ones make moves shorter and use more disk. The hidden process takes a new value from the next replay |
| Replay keyframe cache | Disk space one replay's keyframes may use. Past it, older ones are thinned out and moving far back takes longer |
| Replay background preparation | Turns the hidden process off. Forward moves then only load keyframes the viewer already saved as it played past them |

The matching console variables are in [SWITCHES.md](../reference/SWITCHES.md): `replay_KeyframeEvery`, `replay_KeyframeMaxMB`, `replay_PrepareKeyframes`, `replay_KeyframeQuietDisk`. Saved options win over `/con` for the first three.

## Reading the log

The game's log says what each move did, on lines starting `Replay timeline:`:

| Line | Means |
|---|---|
| `restoring the keyframe of beat N` | A jump started, from this keyframe |
| `a keyframe loads in S s, and ticks play at T a second` | A jump ended, and these are the numbers the rule uses next. A later fast forward can change T without a new line |
| `from tick A to B in S s` | A move arrived. With no `restoring` line since the previous arrival, it was a fast forward |

## Replays stay exact

The viewer only ever plays recorded beats, from a state that headless tests prove identical to playing the replay from the start, so a move can't change what happens in the game. [RETAIL_REPLAY_PARITY.md](../development/RETAIL_REPLAY_PARITY.md) explains how parity is measured.
