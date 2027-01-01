# What scfa-re changes compared with FAF's game

scfa-re is a rebuilt engine for *Supreme Commander: Forged Alliance*. It does the job of FAF's `ForgedAlliance.exe` and plays the same game: the same units, the same balance, the same replays. This page lists what is different, with the biggest changes first and the smallest last.

- **Compared with:** FAF's patched `ForgedAlliance.exe` for game version 3841. The fixes FAF already made to that exe are in this engine too, so they are not listed.
- **State:** 30 December 2026. **[next]** marks what is finished but comes with the release after 2026.12.006.
- **Left out:** bugs that only this engine had and that are fixed by now. They are in the [changelog](https://github.com/Draiget/scfa-re/blob/master/docs/changelog/README.md).

![A battle by the sea on a clear day, drawn by scfa-re with the modern graphics on](https://raw.githubusercontent.com/Draiget/scfa-re/master/docs/images/battle-clear-day.jpg)

## The biggest changes

1. **The simulation runs about twice as fast.** On six recorded FAF games it ran a median 1.77 times as fast as the original with one simulation thread, and 2.01 times with four helper threads. The slowest moments of those games, the ones you feel as lag, got 1.76 and 2.23 times shorter. [Measurements](https://github.com/Draiget/scfa-re/blob/master/docs/measurements/PERFORMANCE.md)
2. **It is still the same game, bit for bit.** Of 2,355 recorded games of version 3841, 2,354 played back with every checksum equal to the players' own. None went out of sync. The one that crashed is fixed. The Windows builds have also played live in one game with the original exe without a desync. [How this is checked](https://github.com/Draiget/scfa-re/blob/master/docs/development/RETAIL_REPLAY_PARITY.md)
3. **Modern graphics.** The game draws with Direct3D 11, Direct3D 12 or Vulkan besides Direct3D 9. It can add ray tracing, HDR lighting, lights from explosions, moving water, grass, snow and thunderstorms. The Low preset keeps the original picture.
4. **It runs on more than Windows.** There are native versions for Linux, for Macs with Apple processors, and for Android phones and tablets with touch controls. The Windows game is 64-bit, and a 32-bit version is there too.
5. **Replays have a timeline.** Click any moment to go there, also backwards. The game saves its whole state every 30 seconds of game time, loads the save before that moment and plays on from it. The bar marks lost commanders, experimentals, nukes and the first Tech 2 and Tech 3 factories.
6. **A lost connection or a crash no longer has to end your match.** After a crash you can start the game again and take your seat back **[next]**. Your game gets a full save from another player's game, loads it and catches up. In FAF matches this works from the game's own launcher, when every player has this version.
7. **Bad connections freeze the game far less.** In lab games with 5 % packet loss, the original's network settings froze the picture for 12.7 seconds of every minute. This engine's own links did not freeze at all. [Measurements](https://github.com/Draiget/scfa-re/blob/master/docs/measurements/NETWORK_COMPARISON.md)
8. **The game has its own launcher.** Custom games, matchmaking, co-op, replays, maps, mods, chat and leaderboards are inside the game. FAF's client is optional, and it can start this engine too.
9. **One setup program does everything.** It installs the engine, brings FAF's game files and keeps both up to date. It can also download Forged Alliance from Steam if your account owns it **[next]**.
10. **A server can run the game, which suits tournaments and slow PCs.**
    - **Against cheating:** the server works out the game and sends each player only what their army may see. A changed client can't uncover the rest of the map, because units the army can't see are not sent to it. It can't change the game's rules either, because only the server applies them.
    - **For slow PCs:** your PC doesn't simulate the battle, it draws it and sends your orders. One slow PC or one bad connection no longer slows everybody.
    - **On your own PC:** you can host such a game yourself. The host's PC then holds the whole game, so a tournament should use a separate server.
11. **Slow PCs can also be carried without a server.** Only the fastest PCs in the lobby simulate the game, and the other players get their picture from them.
    - **Against cheating:** the simulating PCs compare checksums, so a changed simulation on one of them is noticed. A carried player's PC gets only what its army may see, and checks that against a second simulating PC **[next]**.
    - **What stays as today:** a simulating PC holds the whole game, as every PC does in a normal FAF game. Only a separate server keeps hidden units from every player's PC.
12. **Multiplayer games can be saved and continued later** from a new lobby, when every player agrees. For now each player has to [switch it on first](#not-finished-or-experimental).
13. **There is a map editor built on the same engine**, with terrain, textures, a mission compiler and test plays inside its own window.

## Large features

### Speed

- **8,000 units at once.** Two armies of 4,000 units marching and firing ran more than twice as fast as in the original. The first game tick came after about 3.5 seconds instead of 21 to 26.
- **More processor cores are used.** Unit movement and animation, effects, radar, script clean-up, icons and fog of war share the work between cores. The original's simulation runs on one.
- **The picture no longer waits for the simulation.** In replays and single player the game works ahead while it draws.
- **Large battles draw faster.** Direct3D 11, Direct3D 12 and Vulkan hand icons, fog of war, particles and unit culling to the graphics card.
- **Loading is faster.** Maps, mods, sounds, shaders and textures are read ahead on several threads and kept between sessions.
- **The frame rate goes above 100.** The original stops at 100 frames a second. Here the limit follows your display, or is off.
- **The 64-bit game is not held to 4 GB of memory.** The game scripts still have a limit of their own.

### Graphics

One Graphics preset, Low to Ultra, sets everything. Each effect also has its own option, and the heaviest ones start switched off. All of it is drawing only, so players with different settings play together. [Every option, its default and the renderers it needs](https://github.com/Draiget/scfa-re/blob/master/docs/reference/graphics.md)

- **Light:** modern lighting with sky light and metal reflections, HDR lighting, automatic exposure, ambient occlusion, sun shafts and height fog.
- **Dynamic lights:** explosions, muzzle flashes, beams, fire and glowing buildings light the ground, the water and the units, with shadows.
- **Ray tracing:** ambient light, bounce light and water reflections, on cards that support it.
- **Shadows:** soft shadows, sharper ones near the camera, and hills that shade the ground behind them. In the original, shadows go through hills.
- **Water:** waves, foam, ship wakes, splashes from shells, light patterns in the shallows, and reflections of terrain, buildings and units.
- **Weather:** rain, snow and thunderstorms with lightning, on any map. Snow settles on ground, units, trees and roofs, and melts away again.
- **Sky:** a computed sky with clouds and their shadows, and a day that passes into a moonlit night.
- **Ground:** grass and meadows, real depth in sand and rock, craters and burnt ground that stay for five minutes.
- **Effects:** ripples over a shield where it is hit, glowing wrecks that cool down, soft smoke without hard edges.
- **Units behind a hill** show through it as a dark outline, but only those you can already see.
- **Edges and sharpness:** FXAA, SMAA, temporal anti-aliasing, sharpening, 16x texture filtering and colour grading.
- **3D resolution:** draw the world at a lower resolution than the interface, or at up to 200 % of it **[next]**. Adaptive holds the frame rate you pick **[next]**.
- **Interface text and panels stay sharp** at every interface size, because the graphics card draws them as shapes.

### Multiplayer

- **Orders leave sooner.** Each 100 ms step is sent as soon as it is written, and reaches the other players about 24 ms earlier.
- **Large orders no longer freeze the game.** A 44 KB order stalled the original for about 21 seconds.
- **Lost packets come back sooner.** At 1 % packet loss through FAF's ICE adapter, the lab games stood still for 14 ms a minute instead of 604. Every PC in the lab ran this engine. Your own game also sends this way to players on FAF's exe, but such mixed games were not measured.
- **The game connects players by itself.** With FAF's exe, a second program, the ICE adapter, runs beside the game and passes every packet on. Here the game does that work. [How it works in detail](https://github.com/Draiget/scfa-re/blob/master/docs/network/LAUNCHER_NATIVE_NETWORK.md)
    - **Finding a way:** each game collects the addresses it can be reached at: the one in the home network, the public one of the router, and one on a relay server. The two games swap these lists through FAF's lobby server, try them against each other and keep a pair that works. The relay is there for routers that let no direct link through.
    - **Lost packets:** between two players on this engine, the game doesn't wait to learn that a packet was lost. It sends new data again after 30 ms, and up to four more times at growing intervals, until the other side confirms it. When one packet is lost, a copy is usually on its way already. The original waits at least 100 ms before it sends again. Large orders are sent again only when a part is lost, so they don't fill a slow line.
    - **Encryption:** the two games agree on new keys for each connection, so a relay server passes on data it can't read.
    - **Players with the ICE adapter** can still connect. Their link works as the adapter expects, without the repeats and the encryption.
    - **When it is used:** in games from the game's own launcher. Started from FAF's client, the game uses the adapter, unless you pick "Built into the game" there **[next]**.
- **Changed clients can do less harm.** Broken or hostile packets, lobby messages, orders and script data are dropped instead of crashing or splitting the game. When a player sends you other orders than everyone else, the game tells you who.
- **Maps and mods can't write files to your disk** or read files outside the game's folders.
- **Carried Players** is a lobby option, off by default. Every player needs this engine.
- **A network panel** (Ctrl+Shift+F11) shows each player's link, ping, loss and resends, and can reconnect one player.
- **Desync reports.** After a desync the game writes down the last steps, and a tool finds the first value that differed. Nothing is sent without your consent.

### Launcher

- **Play:** custom games with map pictures, ratings and filters, and matchmaking alone or in a party.
- **Co-op, campaign and tutorials,** also offline and over LAN.
- **LAN games** appear by themselves. You get a missing map or sim mod from the host's computer, also without internet.
- **Replays:** your own and FAF's vault with search and filters. A replay of an older game version downloads that version's files. Results stay hidden until you ask.
- **Vault:** install, rate and upload maps and mods without a restart.
- **Units:** every unit with its stats and weapons, shown live in 3D.
- **Chat, friends, profiles, leaderboards, tournaments, news** and FAF's patch notes with old and new values side by side.
- **Updates** of the engine and of FAF's game files install by themselves.

### Lobby

- **A new lobby** with flags, ratings, pings and connection types. FAF's lobby is still there as the classic view.
- **A speed forecast** measured on each player's PC says how likely a game like this one is to slow down, and when.
- **A connection test** before the launch shows which two players have a bad link.
- **Weather and time of day** can be chosen by the host for everyone. It is only a look.
- **Missing maps** download by themselves, and sim mods after you agree.

### Phones and tablets

- **Touch controls** made for the game: draw routes with a finger, plan buildings before you place them, and put any shortcut on the screen as a button.
- **Copy the game from your PC over Wi-Fi** with a QR code, or download it from Steam on the device **[next]**.
- **A match waits for you** when you switch to another app: half an hour for a game with others, two hours for one alone.

## New ways to play

These need every player on this engine, and most are off until you or the host turn them on.

- **Instant Assist** (lobby option): engineers already in range start to help at once instead of walking up first.
- **Build From Range** (lobby option): engineers build from as far away as they reach and stop where they reach the most of their queue.
- **Player Handicap** (lobby option): up to 100 % more income for a weaker player. Such a game is not rated.
- **Crash Protection** (lobby option) **[next]**: your match keeps running when your game window crashes, and a new window opens by itself.
- **Build over what is going away:** queue a building over your own structure that waits for reclaim, or over one that is still collapsing.

These are for you alone and work in every game:

- **Transport pre-orders:** give orders to units still inside a transport. They start when the units land.
- **Factory pre-orders:** give build orders and a rally point to a factory before its construction starts.
- **Queue editing:** Shift+Alt+right-click does a queued order first. Alt while you drag an order moves it in the queue.
- **Snap Blocked Buildings:** a building that doesn't fit moves beside the one in its way, first to where it gets an adjacency bonus.
- **Help with a planned building:** right-click a blueprint to have more engineers build it.
- **Factories pass on assist orders** to the units they build.
- **Attack-move for factories** from the orders panel sets their rally point.

## Interface

- **Updated UI visuals:** an optional new look for the battle interface, the menus and the lobby, in your faction's colour.
- **Performance panel** (`/`): frame rate, processor, graphics card, memory, simulation speed and network, and what holds the game back.
- **Benchmark** in Options > Video **[next]**: the same two battles each time, compared with your last result.
- **Separate sizes** for the menus, their text and the interface in a match. A change applies at once.
- **Options** have a search and a line of help for each entry. The window can be moved and resized.
- **Key bindings** can be changed during a match. Every default key also works on keyboards without F keys or a number pad.
- **New hotbuild sets:** one key goes through several units or templates.
- **More languages:** the launcher, lobby and options are in Russian, and in nine more languages **[next]**.
- **Allied radar, sonar, omni and counter-intel ranges** show in the range overlays.
- **Lifebars only when damaged,** as an option.
- **Exit to Menu** takes you back to the launcher without closing the game.
- **Lists scroll smoothly,** and windows fade instead of popping in and out.
- **Discord and Steam** show the game you play, and Discord friends can join from there. Each can be turned off.
- **Windows notifications** for found matches, invitations and messages while you work in another window.

## Bugs of the original game that are fixed

### In every game

- Sound no longer partly disappears after Windows has run for 24.8 days.
- An order with a huge game speed can no longer freeze everyone.
- Damaged replays, saves, models and maps are refused with a reason instead of crashing the game.
- A mod script that gives a game function a wrong value gets an error in the log. More such cases are covered **[next]**.
- An interface script that loops for ever is stopped after a few seconds instead of freezing the game **[next]**.
- Mantises, some Seraphim units and others keep their team colour when you zoom out, instead of turning black or grey.
- Wrecks no longer vanish along a line when you zoom out, and forests thin out tree by tree **[next]**.
- Full screen at a lower resolution no longer switches your monitor's mode, except on Direct3D 9.
- Letters such as ł and я can be typed in every text box.
- The mouse pointer has the size set in Windows, except on Direct3D 9.

### When every player uses this engine

They change what the simulation works out, so they stay off in a game with FAF's exe.

- Factories that assist each other in a circle no longer freeze the game.
- Engineers never help to build an enemy's structure.
- A paused missile launcher loads the missile that engineers finished for it. In the original it stays at 100 % and goes on costing resources.
- Cancelling a queued upgrade keeps the one before it.
- Engineers that repair a building go on to its upgrade when that begins.
- A paused engineer no longer starts on a building site.
- Land units ordered together with large aircraft keep their own close formation.
- Nobody can teleport outside the playable area.
- Weapons let go of their targets when a transport picks the unit up.
- Script messages that take another player's units without asking are ignored.

## Small things

- Alt+Enter switches to full screen and back.
- Options let you choose the monitor and the graphics card.
- The game opens on the menu at once. The intro films play with `/movies`.
- Distant sounds can stay audible at any zoom, as an option.
- The log window can search for errors, copy text and save to a file.
- Typing a console variable's name shows its value.
- A panel at the end of a replay lets you watch it again or leave **[next]**.
- When the game crashes it writes a readable crash report. When its window hangs for 10 seconds in a match on Windows, it writes what every part was doing.
- **Report a bug** in the launcher sends your text with the logs, without an account.
- A full disk no longer costs you your settings.

## For mod and map makers

- **267 new Lua functions,** each with its arguments and the release it came in. [The list](https://github.com/Draiget/scfa-re/blob/master/docs/reference/lua-added.md)
- **Mods can load their own fonts** and follow the player's text size.
- **Mods can draw shapes and plots** that stay sharp at every interface size.
- **Maps can set the time of day, weather, fog and exposure.**
- **Lakes and rivers at their own water levels,** for testing. No FAF release turns them on yet.
- **Interface scripts are told** when another army is viewed or a modifier key goes down, so they don't have to ask every frame.

## For developers

- **The source is open** under the AGPL 3.0 or later, in C++23, for x64, x86 and ARM64.
- **Every speed-up has a switch** that brings the original code back. [Switches](https://github.com/Draiget/scfa-re/blob/master/docs/reference/SWITCHES.md)
- **The simulation runs without a window,** to play replays, to test and to host servers.
- **Every simulation change is checked** against recorded games.

## Not finished, or experimental

- **Our public game servers** are still being tested.
- **Carried Players** can be played, and work on it goes on.
- **Saving a game with others** needs `net_PeerFeatures 1` in every player's console before the match. On its own it is off.
- **Hosting over Steam** **[next]** has been tested only in the lab so far.
- **Flow-field pathfinding** for crowds is off. Turned on, it changes the paths units take, so every player needs it.
- **The map editor** has no download yet. You build it from the source.
- **The Linux version** plays with others on this engine, not with players on FAF's exe.
- **After a FAF update,** the engine needs its own release before it can play the new game version online. It plays 3835 to 3841 now.

## Get it

You need your own copy of Forged Alliance and a FAF account. [Download the latest release](https://github.com/Draiget/scfa-re/releases/latest) and run the setup. On Windows and Linux it does the rest. Android 13 and macOS 14 are the oldest versions that work.

It installs beside FAF's game and leaves FAF's exe alone, so you can go back at any time.

- **Something is wrong?** [Open an issue](https://github.com/Draiget/scfa-re/issues) or use Report a bug in the launcher.
- **Questions?** [Discord](https://discord.gg/fFfH6ybKn)

Thanks to everyone whose code is in the engine, to FAF for its game files and the engine patches this work builds on, and to Marlo, whose FAF Studio is behind much of the map editor. The [contributors](https://github.com/Draiget/scfa-re#contributors) are named in the README.

scfa-re is an independent project. It is not affiliated with or endorsed by the game's publisher or developer.
