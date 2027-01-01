# Refresh rate

How often a display shows a new picture, as the game knows it. Systems name a rate in several places, and some of them are not the one that the display runs at. A limit or a pace made from a wrong rate drops frames that the display could have shown.

## For players

- **The rate is set in the system,** or with a tool such as BetterDisplay. The game takes it over, also one that is no whole number, such as 164.99 Hz.
- **The game has no setting for it, and leaves the display as it is.** Another rate would reach every program, and macOS does not even name to programs each rate that a display can do. Only a full screen that switches the display brings its own rate: [Direct3D 9, or `wnd_SwitchDisplayMode`](../playing/DISPLAY.md#full-screen-at-another-resolution-than-the-displays).
- **What the game sees** stands in its log: `display 1: <name>, 3840x2160 at 164.99 Hz`.

## Two rates

| Word | What it is | Where it stands |
|---|---|---|
| **The display's rate** | how many pictures a second the display shows now; with a variable rate the most of them | `DisplayInfo::refreshHz`, with its fraction |
| **A mode's rate** | a name in the system's list of modes, by which a full screen with a mode of its own is asked for | `DisplayMode::refreshHz`, a whole number |

Both stand in [`Window.h`](../../src/platform/Window.h). A mode's rate is good for one thing alone, to name that mode.

## How it works

1. [`ListDisplays`](../../src/platform/sdl/WindowSdl.cpp) describes the displays. It keeps nothing. On macOS each call asks the screen itself. Elsewhere it reads what SDL noted of the desktop, and SDL notes it anew when the system reports a change.
2. It asks the system for what the screen itself says: `sdl::ShortestRefreshInterval`, one function for each system.
3. [`ShownRate`](../../src/platform/RefreshRate.h) decides. The screen's word always wins. The rate of the desktop's mode stands in where the screen says nothing, which is everywhere but on macOS.
4. A graphics device that wants a whole number gets it from `WholeHz`: 59.94 is 60 there.

## What the systems say

| System | What is not the display's rate | What the game does |
|---|---|---|
| macOS | With a custom rate, the mode goes on naming the old one: 60 Hz, while the display showed 120 pictures a second (measured, [#1190](https://github.com/Draiget/scfa-re/issues/1190)). For some built-in displays it names 0 | asks the screen: [`NSScreen.minimumRefreshInterval`](https://developer.apple.com/documentation/appkit/nsscreen/minimumrefreshinterval) |
| Windows | [`DEVMODE`](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-devmodew) has whole numbers alone: 59 stands for 59.94 | takes SDL's rate. [SDL looks for the exact one](https://github.com/libsdl-org/SDL/blob/main/src/video/windows/SDL_windowsmodes.c) among the modes that DXGI lists, and else reads 59 as 59.94 |
| X11 | nothing known: [SDL computes the rate](https://github.com/libsdl-org/SDL/blob/main/src/video/x11/SDL_x11modes.c) from the mode's clock | takes it |
| XWayland | Its modes are [made up from the compositor's rate](https://gitlab.freedesktop.org/xorg/xserver/-/blob/main/hw/xwayland/xwayland-output.c), so the number is near the real one and seldom equal | takes it |
| Wayland | The compositor may name 0, and [some may fake the rate](https://wayland.app/protocols/wayland#wl_output:event:mode) | takes it; 0 means that the rate is not known |
| Android | [`Display.getRefreshRate`](https://developer.android.com/reference/android/view/Display#getRefreshRate%28%29) is the rate that the system gives this app, which can be lower than the display's | takes it: more pictures than that are not shown |

macOS was measured on a display. The other rows are read in the documentation and the source that they link.

## Decisions

| Decision | Why | Refused |
|---|---|---|
| The display's rate has one reader | each second place would believe another word of the system | asking where the number is needed |
| The screen before its mode | the mode's rate was wrong by half on a real display | the mode's rate; [Chromium](https://github.com/chromium/chromium/blob/main/ui/display/mac/screen_mac.mm) asks the screen, too |
| The screen is asked, its ticks are not counted | the answer is there at once, without a clock that has to run, and on a display with a variable rate it is the highest and not the one of this moment | counting with a display link |
| Done here, not in a patch of SDL | SDL ties the rate to a mode, and the engine wants that of the display | a patch that each new SDL has to take |
| No setting for the display's rate | the system owns it, and a second place to set it could only disagree | a list of rates in the options |

**What keeps it so:** [`DisplayRules.cpp`](../../tests/launch/DisplayRules.cpp) fails when another file reads a rate by one of the names that the systems have for it, or when `ListDisplays` takes it from anywhere but `ShownRate`. [`DisplayModesTests.cpp`](../../tests/platform/DisplayModesTests.cpp) holds the choice, and [`MacRefreshRateTests.cpp`](../../tests/shell/MacRefreshRateTests.cpp) the search for the right screen.

## Known holes

| Hole | What can happen | Meanwhile |
|---|---|---|
| A full screen that switched the display | the desktop's rate is named, not that of the mode in use | the mode in use is the one that was asked for, and the [frame rate limit](RENDERER_BACKENDS.md#frame-rate-limit) takes that one |
| A variable rate has no one number | the highest is named, though fewer pictures are shown | right for a limit, wrong for a pace |
| Windows 11 can change the rate by itself (Dynamic refresh rate) | the mode's rate stays; [`QueryDisplayConfig`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-querydisplayconfig) has a flag for programs that know of it | not tried on such a display |
| Wayland names no rate, or a false one | the rate is not known, or wrong | the picture is paced by the compositor all the same |

## How to change it

1. A system turns out to name a wrong rate: measure it on a display first, by counting its ticks.
2. Give that system's `sdl::ShortestRefreshInterval` an answer, in [`WindowSdlPosix.cpp`](../../src/platform/posix/WindowSdlPosix.cpp) or [`WindowSdlWindows.cpp`](../../src/platform/windows/WindowSdlWindows.cpp). It gets the display's place on the desktop. A system that knows its displays only by another name needs that one handed in, too.
3. Add its row above, and a test with a stand-in for the screen.
