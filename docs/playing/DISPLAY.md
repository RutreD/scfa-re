# Display, full screen and graphics card

Where the game window goes, how it fills the screen, and which graphics card draws it (issue #566). Everything here is drawing only; the simulation, replays and desync checks are unaffected.

## Options (Options > Video)

| Option | Values | Applies |
|---|---|---|
| **Display** (`display_monitor`) | Automatic (the display the window is on), or a display by number, name and size | at once; the game moves to that display, in the mode it has |
| **Primary Adapter** (`primary_adapter`) | Windowed; **Borderless window** (full screen at the display's own resolution, no mode change); or a resolution (full screen, the [picture has that size and the display keeps its mode](#full-screen-at-another-resolution-than-the-displays); on Direct3D 9 the display switches to it, on [macOS](#macos-the-display-keeps-its-mode) only the 3D picture has that size) | at once |
| **Graphics card** (`graphics_adapter`) | Automatic, or a card by name | after a restart |

- **Alt+Enter** switches between a window and full screen on every renderer. Leaving full screen remembers its mode; going back takes it, or Borderless window the first time. While the menus are in a window by Windowed Menu & Lobby, it goes to the profile's own mode. The choice is saved in the profile.
- **On desktop Linux** with one game window, the window manager's fullscreen toggle works like Alt+Enter. Tiling the game sets Primary Adapter to Windowed. Going fullscreen again restores the previous mode. A mode set on the command line changes only for the session.
- **A new profile** starts in a borderless window at the display's own resolution. FAF and the original game start a new profile in 1024x768 full screen. A profile that already holds a mode keeps it. On macOS the old default counts as Borderless window (next entry). The original game's exe does not know the value Borderless window: started with a profile that holds it, it falls back to its own full-screen default.
- **The old default on macOS**, the key `1024,768,60`, means Borderless window at the display's own size when the game runs on one head.
  - It holds wherever the key comes from: the profile, the options screen, Alt+Enter, Windowed Menu & Lobby, or the console command `SC_PrimaryAdapter`.
  - The heads are those that this start made. A second one is made only for a full-screen size with a second adapter in the profile, so a windowed or borderless start has one head. Nothing done later changes the count. With two heads the key stands for its size, as before.
  - The profile keeps the key, and Apply keeps it too. The Primary Adapter list then shows it as `Borderless window (old default)`.
  - Where the display offers 1024x768, that size has its own row, with the key `1024,768,0`.
- **A new window** has a client area of 1920x1080 (`src/moho/app/DefaultSize.h`), or what fits on the display with its border and title, but never less than 1024x768. On a Retina display it is up to 1920x1080 points, so it is as large to the eye as on another display. A full screen is the display's own size, and 1920x1080 only where no display is known. `/fullscreen` still takes sizes down to 1024x768.
- **The resolution list** on Direct3D 11, 12 and Vulkan is the chosen display's (or that of the display the window is on), as the window system reports it. It has each size once, without a refresh rate, as frames follow the display's own. The profile gets the highest rate of that size with it (`1920,1080,144`), which counts where the display [switches after all](#full-screen-at-another-resolution-than-the-displays); 1024x768 at 60 Hz is saved as `1024,768,0`, as `1024,768,60` is the default that FAF writes. Direct3D 9 and 10 keep their adapter's own list, because their exclusive full screen takes only a mode the adapter lists. Earlier builds listed only Windowed on Vulkan, so a player who chose Windowed could not go back to full screen.
- **The display's rate** in the log is the one that the desktop runs at, as far as the system tells it. It is set in the system, not in the game: [Refresh rate](../graphics/REFRESH_RATE.md).
- **Graphics card, Automatic** takes the faster card of a laptop with two GPUs:
  - Vulkan takes a discrete card before an integrated one. Earlier builds took the first card the system listed that could draw, which on such a laptop is often the integrated one.
  - Direct3D 11 and 12 (Windows) take the card DXGI ranks as the high-performance one (Windows 10 1803 and later). The log names it: `dxgi: DXGI's high-performance adapter is ...`. Earlier builds took the first card DXGI listed, the one Windows' own graphics setting for the program gives the game, which on such a laptop is often the integrated one. Where Windows has no such ranking, as on older versions, it is still the first card listed.

  To keep the integrated card, choose it by name. A card chosen by name holds for every renderer; when that card is missing, the renderer chooses as for Automatic. The game's log names the card in use (`Vulkan: device created on '...'`).
- **Linux laptops with two GPUs:** on Vulkan the log lists every card the system offers (`Vulkan: graphics card <n>: ...`), and whether each can draw to the game's window. When the dedicated card is not in that list, the game can't pick it: its Vulkan driver isn't installed, or isn't offered to the game. `vulkaninfo --summary` shows the same list outside the game. Starting the game (or the client that starts it) with `__NV_PRIME_RENDER_OFFLOAD=1 __VK_LAYER_NV_optimus=NVIDIA_only` (NVIDIA's own driver) or `DRI_PRIME=1` (Mesa drivers) makes the system offer the dedicated card first. Both also work with earlier builds, which took the first card listed.

## Full screen at another resolution than the display's

On Direct3D 11, 12 and Vulkan, on Windows and Linux, the resolution in Primary Adapter is that of the **picture**. The display keeps its mode, so other windows and displays stay as they are, and Alt+Tab takes no mode change ([#879](https://github.com/Draiget/scfa-re/issues/879)).

- The game draws the battle at that resolution and fits it into the window that covers the display: as large as its shape allows, in the middle, with **black bars** where the shapes differ. A resolution above the display's is made smaller.
- The picture is enlarged with a Catmull-Rom filter, which keeps edges sharper than the linear one. It is still softer than the display's own resolution.
- **The interface** is drawn after that in the display's own pixels: sharp, and as large at every resolution. **Interface size follows the display** names the size that this comes to on the display, such as "On (150%)"; in a window too small for it, the size that fits.
- **The log** names every size and what decided it in one line: `display: window 3840x2160; picture 1920x1080 (the resolution chosen) at 0,0 3840x2160; world 75 % (chosen); interface at Auto 150 % (the display's scale)`. "World" is the 3D picture, as a share of the picture's sides.
- **The mouse** counts the picture's pixels. On a bar it scrolls the map as at the nearest edge, and a click does nothing. Lock Fullscreen Cursor To Window keeps it on the picture.
- **Alt+Tab** on Linux leaves window visibility to SDL and the window manager. On Windows the game minimizes with one display and stays visible with a second display or in Borderless window mode. A minimized lobby goes on: its countdown runs, and the other players hear from it.
- **Screenshots** by the console command `dump_Frame` have the picture's pixels, without the bars.
- **The refresh rate** is the display's own. A profile may hold a resolution with a higher rate, from the time when the display switched to it: the resolution stays, the rate no longer counts, and the display runs at the rate set in the system.

`/con wnd_SwitchDisplayMode=1` switches the display to the resolution and its rate, as before. Direct3D 9 always does, as its exclusive full screen knows no other way, and so does Direct3D 11 on a card of feature level 10. Two heads (`/dualhead`, Secondary Adapter) keep their borderless frames.

## Mouse pointer size

On Windows the game's pointer has the size set in Windows, under Settings > Accessibility > Mouse pointer > Size ([#1106](https://github.com/Draiget/scfa-re/issues/1106)). A new size shows in a running game when the pointer next changes its picture. The console variable `ui_CursorSize` gives it a size of its own, 32 to 256 pixels; 32 is the original game's, 0 follows Windows again.

- A raised size also grows with the display's scale, as on the desktop: size 2 (48) on a display at 150 % gives 72 pixels. At size 1, the usual one, the pointer stays at the original game's 32 pixels whatever the scale, so it is smaller there than on the desktop.
- Where the [picture is enlarged](#full-screen-at-another-resolution-than-the-displays), the game's 32 pixels grow with it, on Linux too. A raised size in Windows is already meant for this display, so it is not enlarged once more: the larger of the two counts.
- Direct3D 9 keeps the 32-pixel pointer, and the map editor its own brush pointers.

## macOS: the display keeps its mode

The game sets no resolution and no refresh rate on macOS. A mode there belongs to the player and to every program on the display, and SDL gives a window with a mode of its own no full-screen space, so the desktop can't be reached beside it ([#876](https://github.com/Draiget/scfa-re/issues/876)). Apple's guidelines ask games [not to change it](https://developer.apple.com/design/human-interface-guidelines/going-full-screen).

- Full screen on one display is a space of its own (two heads, `/dualhead`, stay borderless windows), at the display's size and rate. Cmd+Tab, Mission Control and the other spaces work as beside any program. When the player gives the display another size, or moves the space to another display, the picture follows. A mode or display chosen while the space opens or closes applies once it has.
- The green button, Ctrl+Cmd+F and the Window menu work as Option+Enter: the game's mode follows the window (`src/moho/app/FrameFollow.h`). The window comes back at the size and place it had, or after a start in full screen at the saved ones. Earlier versions could save a window larger than the display after such a full screen; that size is cut to the display's. The frame keeps its border and size box in full screen, as the system refuses Ctrl+Cmd+F to a window without them.
- A resolution in Primary Adapter or `/fullscreen` is the size of the **3D picture**. One factor for both sides keeps the display's shape: the picture has about as many pixels as the size chosen, at least half of each side of the display. `/fullscreen 1024 768` and the key `1024,768,0` give 1920x1080 on a 3840x2160 display.
- **3D resolution** applies to that picture: 75 % of a 2560x1440 picture. On Adaptive with Highest 3D resolution on Automatic the smaller of the two is drawn.
- **HDR lighting** is drawn at the picture's size, as with a 3D resolution below 100 %.
- The interface is drawn at the display's size, sharp, and so smaller than on a display switched to a low resolution. Options > Interface > Interface size sets its size, by hand or after the display.
- The list has each size once, without a refresh rate: frames follow the display's present one.
- The size the display has now is always in the list, also when macOS lists no such mode, as with one that BetterDisplay or a virtual display makes. The list is made anew when a display or its mode changes while the game runs, and, with Display on Automatic, when the window moves to another display. The resolution the profile holds stays in it on every system, except on Direct3D 9 and 10. No list has a size below 1024x768.

`tests/platform/DisplayModeRuleTests.cpp` fails when other code gives a display a mode, or when `SetFullscreenMode` could on macOS. Where a resolution still switches the display (Direct3D 9, `wnd_SwitchDisplayMode`), the mode comes back when the window leaves full screen.

## Command line

| Switch | Does |
|---|---|
| `/windowed <w> <h>` | a window of that client size (pixels) |
| `/fullscreen <w> <h>` | full screen with a picture of that size; on macOS a 3D picture of that size on the whole display |
| `/borderless` | full screen at the display's own resolution, no mode change |
| `/monitor <n>` (or `/display <n>`) | display `n`, counted from 1 in the Display option's order: full screen goes there; a window without `/position` opens centred on it |
| `/position <x> <y>` | a window's frame position in screen coordinates; for full screen, the display that holds the point (when `/monitor` is not given) |
| `/adapter <n>` | the graphics card by its index in the renderer's own list; overrides the Graphics card option |

A switch that sets the mode (`/windowed`, `/fullscreen`, `/borderless`) shows as "Command line override" in Primary Adapter; Alt+Enter still switches, for that session only.

Console: `SC_Display <n>` does what the Display option does; `SC_PrimaryAdapter borderless|windowed|<w>,<h>,<hz>` what Primary Adapter does. On macOS with one head, `SC_PrimaryAdapter 1024,768,0` asks for the 1024x768 picture, as the key `1024,768,60` means Borderless window there.

## Where the settings are kept

The options are in `Game.prefs`: on Windows `%LOCALAPPDATA%\Gas Powered Games\Supreme Commander Forged Alliance\Game.prefs`, on Linux `$XDG_DATA_HOME/Gas Powered Games/Supreme Commander Forged Alliance/Game.prefs` (`~/.local/share/...` when `XDG_DATA_HOME` is not set), unless the game is started with `/prefs <file>`.

## How it works

- Displays and their modes come from SDL3 (`platform::window::ListDisplays`, `ListDisplayModes`, `src/platform/sdl/WindowSdl.cpp`), and on macOS the rate of a display from its screen ([Refresh rate](../graphics/REFRESH_RATE.md)).
- Full screen without a mode of its own (Borderless window, or a resolution on Direct3D 11, 12 and Vulkan) is the window system's borderless full screen (`SDL_SetWindowFullscreen` with no mode). It covers the display on Wayland as well, where a program can't place its windows. Direct3D 9 keeps its exclusive full screen, and two heads (Secondary Adapter) keep their borderless frames placed on each display.
- When another program changes the display's mode, Windows leaves that borderless frame as large as it was. The game puts it over its display again once nothing has changed for 300 ms, and the head and the viewport follow (`WSupComFrame::FollowDisplay`). They follow the same way when a program puts the frame on another display. A minimized game does so when it is back.
- The device draws a picture of another size than the window into an image of its own (`scfa::gal::Head::mFitted`) and fits it into the window's at the end of the frame (`scfa::gal::FitPass`).
- The window system counts in the window's pixels. `moho::APP_ScreenSpaces` has the sizes of the frame and the ways between them (`scfa::view::ScreenSpaces`); each mouse event goes through it before the game sees it (`moho::APP_MouseToPicture`).
- Where the display's mode is switched, SDL has to remember the desktop's: `dependencies/patches/sdl3_scfa_leave_own_mode.md`.
- A window size in the profile without an area is not taken, and the window opens as on a first start. On macOS a size larger than the display is cut to it, elsewhere one larger than all displays together counts as none (`moho::APP_SavedWindowSize`).
- A full-screen head does not follow the frame's size by itself, so after the window system sizes the frame the head and the viewport are given its client size (`moho::APP_FitFullscreenHeadToFrame`). On macOS the same call follows the display afterwards (`WSupComFrame::ApplyPendingResize`).
- `scfa::gal::AdapterChoice` tells the renderers whether `/adapter` chose the card (`DeviceContext::mAdapter` is 0 when it did not) or which card the option names.

## Game Mode on macOS

While Game Mode is on, macOS gives the game the CPU and the GPU before background tasks ([Apple: Use Game Mode](https://support.apple.com/en-us/105118)). It turns on by itself on a Mac with Apple silicon when both hold:

- **The program is an app bundle that declares itself a game.** The build makes `scfa_client.app`. Its [`Info.plist`](../../tools/release/macos/Info.plist.in), the packaged app's too, sets a games category (`LSApplicationCategoryType`) and [`LSSupportsGameMode`](https://developer.apple.com/documentation/bundleresources/information-property-list/lssupportsgamemode), Apple's key for it.
- **The game covers the display**: Borderless window or a full-screen resolution. In a window Game Mode stays off.

Measured on macOS 27.2.1 (Apple M4) with a small SDL3 program that opens its window as the game does, for 3 to 8 seconds each, reading `gamepolicyctl game-mode status` (part of Xcode) several times a second and the `gamepolicyd` lines of the system log (`Game mode status is now on`):

| Program | Window | Game Mode |
|---|---|---|
| bare executable | borderless full screen | off |
| bare executable with this `Info.plist` embedded by the linker, signed or not | borderless full screen | off |
| app bundle without the two keys, or in the category Utilities | borderless full screen | off |
| app bundle in a games category with `LSSupportsGameMode` false | borderless full screen | off |
| app bundle with only `LSSupportsGameMode`, or only a games category | borderless full screen | **on** |
| app bundle with both, started directly, by a link to its program or by `open` | borderless full screen | **on** |
| app bundle with both | full screen without a Space of its own, at a lower resolution, or a borderless window of the display's size | **on** |
| app bundle with both | window | off |

What Game Mode changes in the game's frame rate was not measured.

### The bundle in the build folder

- **Start:** `scfa_client` in the build folder is a link to the program in the bundle, so starting either one works.
- **Icon and name:** the Dock shows the game's icon and the menu bar its name. The packaged app takes both from the same files ([MACOS.md](MACOS.md)).
- **What the game reads** beside its program (`scfa/`, `scfa-lua.nx2`, `libMoltenVK.dylib`, `libdxcompiler.dylib`, `server`, `headless_live`, `faf-uid`) stays in the build folder, and the bundle links to it.
- **What the game writes** (`scfa_diag.log`, `scfa_crash_*`, `replay_keyframes/`) goes to the folder that holds the bundle ([ProgramFolder.h](../../src/platform/ProgramFolder.h)). Nobody looks for a crash report inside a bundle, and a file added there breaks its signature. The packaged app writes its reports to `~/Library/Logs/scfa-re` and keyframes to the temporary folder.
- **Signature:** the program keeps the one the linker gives it, but the bundle is not sealed, because its links lead out of it. So `codesign --verify` reports missing resources, and `codesign --verify --strict` refuses the links (`invalid destination for symbolic link in bundle`). The packaged app has no such link and is sealed ([ScfaMacosApp.cmake](../../cmake/ScfaMacosApp.cmake)).

Measured on macOS 27.3.1 with a small bundle of the same form: the shell and `open` start it, its signature is valid to the system while it runs, and its crash report names the bundle.

`tests/shell/MacGameModeTests.cpp` (`scfa test dev -R mac_game_mode` in a build with the client) reads the built bundle and checks that Borderless window covers the display. Before changing the bundle, its keys or the full-screen call, repeat the measurement for the new form, then change this section and the test with it.
