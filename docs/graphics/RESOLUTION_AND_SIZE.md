# Resolution and size

> **This page is a plan.** What the game does today stands in [Built today](#built-today), nowhere else. Every other table describes what is to be built. How to use today's options: [Display, full screen and graphics card](../playing/DISPLAY.md).

## What it is for

One set of options that gives a sharp picture, a steady frame rate and an interface of a comfortable size on a monitor, a television, a phone and a tablet. Each option changes one thing and means the same on every system. It never changes the simulation, the display's mode or a choice that the player made.

## Two words

- **Resolution: with how many pixels something is drawn.** More is sharper and slower.
- **Size: how large something is on the display.** Larger is easier to read, less fits, and the speed stays.

No option is called "scale": that word has meant both.

## The settings

| Setting | Changes | Values | Default | Saved as |
|---|---|---|---|---|
| **Resolution** | the pixels of the whole picture; not the interface, not the display | the display's, or smaller | the display's | `primary_adapter` |
| **3D resolution** | the pixels of the 3D view, as a share of the picture's width and height | Adaptive; 33 to 200 % | Adaptive | `render_scale` |
| **Interface size** | how large panels and text are; no resolution | Auto; 80 to 400 %, as far as the match's panels fit | Auto | `ui_scale`, `ui_scale_auto` |
| **Interface resolution** (advanced) | the pixels that the interface is drawn with; not its size | Auto; 50 to 100 % of the window | Auto | a new key |
| Highest 3D resolution | how far up Adaptive may go | 100 to 200 % | 100 % | a new key |
| Target frame rate | what Adaptive holds | any number | 60 | `render_scale_fps` |
| Frame rate limit | the most frames in a second | any number; Unlimited | the display's rate | `fps_limit` |
| Display mode | whether the game is in a window, covers the display, or covers it and gets out of the way | Windowed; Borderless window; Full screen | Full screen | `primary_adapter` |
| Switch the display's mode (advanced) | lets Resolution change the display itself | Off; On, where a program can do it | Off | a new key |

- **Above 100 % is only a higher 3D resolution.** No option is called "super resolution": the [product of that name](https://github.com/GPUOpen-Effects/FidelityFX-FSR2) does the opposite, it enlarges a picture of fewer pixels.
- **Resolution is the picture in all three display modes,** with the same list. Borderless window and Full screen look alike; they differ in what happens [when another program takes the keyboard](#states-and-events).
- **Display and Graphics card stay as they are.**
- **The code holds the terms:** [`TitleFault`](../../src/moho/render/OptionNames.h) says what is wrong with a title, and a row names what it changes, in the registry ([`Feature::quantity`](../../src/moho/render/RenderFeatures.h)) or in [`options.lua`](../../data/scfa/lua/options/options.lua) (`quantity`). FAF's own rows keep the titles of the game's translations.

## How it works

```mermaid
flowchart TB
  choice["Choice: what the player set, or Auto"] --> plan["Plan: ResolveScreen"]
  record["Display record: pixels, scale, rate, kind"] --> plan
  card["Card: what it can do"] --> plan
  plan --> spaces["ScreenSpaces: one value a frame"]
  adaptive["Adaptive: measured frame time"] --> spaces
  spaces --> world["3D view, at 3D resolution"]
  world --> picture["Picture, at Resolution"]
  picture --> fit["Fit into the window"]
  fit --> ui["Interface, at Interface size"]
  spaces --> ui
  ui --> present["Display, in its own mode"]
```

1. **Choice.** What the player set, or Auto. Only this is saved, and only the player changes it.
2. **Plan.** One pure function, `ResolveScreen(choices, display record, card)`, gives the values in effect, each with its reason. The log has them in one line ("display: window 3840x2160; picture 1920x1080 (the resolution chosen) ..."), and the options show what Auto comes to: "On (150%)".
3. **Spaces.** `ScreenSpaces`, made once at the start of a frame and never changed in it, holds every size and the only conversions between them.
4. **Frame.** The world is drawn into the picture, the picture is fitted into the window, and the interface is drawn after that in the window's own pixels.
5. **Adaptive** moves the 3D resolution, and later the Interface resolution, inside the plan's bounds. It never moves a choice, and never a size: buttons would slip away under the cursor.

**Where this code lives,** which parts are exchangeable and how FSR, DLSS and Metal come in, stands in [How the graphics are put together](ARCHITECTURE.md). The plan and the spaces are its core; whatever enlarges the 3D view is an upscaler behind a port, so "3D resolution" means the same with each of them.

Presets for devices, defaults by graphics card ([#666](https://github.com/Draiget/scfa-re/issues/666)) and power saving are modules of their own. They fill what stands on Auto in step 2; no setting changes for them.

### The frame

| Stage | Drawn into |
|---|---|
| 1. Interface that lies under the world (pass 1) | the picture |
| 2. Each 3D view | an image of its own, at 3D resolution |
| 3. Enlarging, anti-aliasing, sharpening; then icons, life bars and lines | the picture |
| 4. Glass behind panels, interface pass 4, bloom | the picture |
| 5. Fit; the bars are cleared; nothing to do for a picture as large as the window | the window |
| 6. Interface (pass 8) and cursor | the window; below 100 % Interface resolution an image of its own, laid over |

Only stage 6 changes its place. [`WRenViewport::RenderUI`](../../src/moho/app/WRenViewport.cpp) draws it last already, into the same image as everything before it. [Unreal](https://dev.epicgames.com/documentation/en-us/unreal-engine/screen-percentage-with-temporal-upscale-in-unreal-engine) has this order too.

### Spaces

| Space | Counts in | Owner |
|---|---|---|
| Display | pixels, millimetres | the display record in `platform` |
| Window | the display's pixels | the window layer, which reports nothing else |
| Area | the part of the window that the picture covers | `ScreenSpaces` |
| Picture | Resolution | `ScreenSpaces` |
| 3D | a view's part of the picture, times 3D resolution | `ScreenSpaces` |
| Interface units | the window without cut-outs, divided by Interface size: all that Lua sees | `ScreenSpaces` |
| Interface pixels | the window's pixels, times Interface resolution; at least one a unit | `ScreenSpaces` |

Projection, mouse, touch, text entry, cursor, screenshots and levels of detail ask `ScreenSpaces`, nobody else.

## Every system

**One rule: the display keeps its mode. The game draws a picture of the chosen Resolution, fits it into the window itself, and draws the interface in the window's own pixels.** Direct3D 9 is the one exception, and Direct3D 10 with it once that renderer starts: their full screen knows no other way, so there the mode is switched whatever the setting below says. Direct3D 11 on a card of feature level 10 goes the same way, as such a card can't run the programs that the picture is fitted with. A player who wants the display to switch asks for it with "Switch the display's mode", which is off by default.

| System | Who owns the display's mode | What is special there |
|---|---|---|
| Windows with Direct3D 11, 12 or Vulkan | the player, in the system's settings | nothing |
| Linux, X11 | the player | the system has one scale for all displays |
| Linux, Wayland | the compositor; a program cannot switch it | the window must ask for no mode, or the compositor enlarges the interface with the picture |
| macOS | the player | without an EDID the size is made up ([signs](#the-signs)) |
| Android, phone and tablet | the system; some phones let the player choose | fingers, cut-outs, folding: [Phones and tablets](#phones-and-tablets) |
| Android, on a television or an outer display | the system | no fingers on that display, so sizes are those of a television or a monitor |
| Windows with Direct3D 9 or 10 | the game, while it has the screen | Resolution switches the display; the interface is enlarged with the picture |

What each of the four settings does:

| | Monitor, laptop | Television | Phone, tablet | Direct3D 9 and 10 |
|---|---|---|---|---|
| Resolution | the picture's pixels | the same | the same | the display's mode |
| 3D resolution | a share of the picture | the same | the same | not offered |
| Interface size at Auto | the system's scale | the larger of the system's scale and height / 720 | two thirds of the system's scale, a build button at least 6 mm | as on a monitor |
| Interface resolution at Auto | 100 % | 100 % | less, once a measurement says that it pays | not offered |

## Which display counts, and what kind it is

**The display that the window is on counts,** never the primary one; for a window across two it is the one that the window system names (`SDL_GetDisplayForWindow`): its pixels, its scale, its rate and its kind. The kind (monitor, television, hand) does one thing: it chooses where Interface size starts at Auto.

### The signs

The last two columns count a [public collection of EDIDs](https://github.com/linuxhw/EDID/tree/9c0c1bffc9c0f1cb2044115149a5ecb1652803f8), the data by which a display describes itself: how many of 365 from makers that mostly build televisions show the sign, and how many of 376 from makers that mostly build computer monitors.

| Sign | Windows | Linux | macOS | Android | Televisions | Monitors |
|---|---|---|---|---|---|---|
| The system runs on a television | - | - | - | `SDL_IsTV` | not counted | not counted |
| Built in | [output technology](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ne-wingdi-displayconfig_video_output_technology) | connector `eDP`, `LVDS`, `DSI` | `CGDisplayIsBuiltin` | [`DeviceProductInfo`](https://developer.android.com/reference/android/hardware/display/DeviceProductInfo) | not counted | not counted |
| The name contains "TV" | `SDL_GetDisplayName` | the same | the same | `DeviceProductInfo` | 195 (53 %) | 0 |
| DisplayPort up to the display | output technology | connector `DP` | an undocumented entry in the system's registry | not told | not in the collection | not in the collection |
| Short side of 500 mm or more | the EDID that Windows keeps in its registry | the EDID in `/sys/class/drm` | [`CGDisplayScreenSize`](https://developer.apple.com/documentation/coregraphics/cgdisplayscreensize(_:)) | `xdpi`, `ydpi` | 175 (48 %) | 2 |
| No true size: 0 x 0, or a bare ratio such as 160 x 90 | the same | the same | the same | the same | 60 (16 %) | 0 |

- **HDMI is no sign.** 335 of the televisions (92 %) describe an HDMI input, and so do 191 of the monitors (51 %). A 55 inch monitor that was looked at describes one while it runs on DisplayPort. So the game asks the system for the connection, and takes only the size and the name from an EDID.
- **DisplayPort speaks against a television:** of 209 displays with "TV" in the name, 5 describe such an input.
- **The diagonal is not used.** Of the 2,919 displays of 40 inches and more in the collection, 301 (10 %) have a short side under 500 mm: wide monitors.
- **The display's own word for its kind (DisplayID) is not used.** None of the same 209 calls itself a television there.
- **A made-up size counts as unknown.** Without an EDID macOS assumes 72 dpi, which turns 1920x1080 into 677 x 381 mm.

<details>
<summary>How it was counted</summary>

Drawn at random from the collection's digital displays; panels with a short side under 250 mm left out. A name counts as it stands in the EDID. Televisions: Beko, Element, Funai, Grundig, Hisense, Insignia, Loewe, Panasonic, Skyworth, Sony, TCL, Toshiba, Vestel, Vizio, Westinghouse, Xiaomi. Monitors: Acer, Ancor, AOC, ASUS, BenQ, Dell, Eizo, HP, Iiyama, Lenovo, MSI. Some of the first also build monitors, so their share is a little too low.

</details>

### The rule

The first line that applies decides the kind:

1. The system says that it runs on a television: **television**.
2. The display is built in: **hand** where the game takes the fingers itself (`Touch_Screen`), else **monitor**.
3. The name contains "TV": **television**.
4. DisplayPort up to the display: **monitor**.
5. The short side is 500 mm or more, or there is no true size: **television**.
6. All else, and a display of which nothing is known: **monitor**. This is the unsure case, and it starts at the system's scale, as today.

The kind only chooses a start. A size that the player has set for that kind always holds.

**Conclusion:** without line 4, which the collection cannot show, the rule finds 265 of the 365 televisions (73 %) and takes 2 of the 376 monitors for one. [KDE's rule](https://github.com/KDE/kwin/blob/v6.8.4/src/outputconfigurationstore.cpp#L915-L922), a height over 500 mm alone, finds 193 (53 %) and takes the same 2. Of the 100 that the rule misses, 91 have 32 inches or less, and they start as today.

### Real cases

They are the table of [`DisplayKindTests`](../../tests/view/DisplayKindTests.cpp). Two of them no sign can tell right.

| Display | Told by | Kind | Starts at |
|---|---|---|---|
| Laptop's own screen | built in | monitor | the system's scale |
| 27 inch monitor, HDMI | short side 336 mm | monitor | the system's scale |
| 49 inch wide monitor | short side 340 mm | monitor | the system's scale |
| 55 inch 4K monitor on a desk, DisplayPort | the connection; its short side is about 685 mm | monitor | the system's scale |
| **43 inch 4K monitor on a desk, HDMI** | short side 530 mm | **television: wrong** | 300 %: too large, set once |
| 55 inch 4K television | short side 685 mm | television | 300 % |
| Television that reports 160 x 90 cm | no true size | television | 300 % at 4K |
| 32 inch television with "TV" in its name | the name | television | 150 % at 1080p |
| **32 inch television without it** | short side 398 mm | **monitor: wrong** | as today: small, set once |
| Projector, 0 x 0 | no true size | television | 150 % at 1080p |
| 72 inch 4K television on Windows, HDMI, 4096x2160 on the cable, 3840x2160 desktop, scale set to 125 % by hand | short side 900 mm, no DisplayPort | television | 300 %: the scale alone would say 125 % |
| 55 inch 4K television behind a USB-C to HDMI adapter | the name, or the size where the system sees through the adapter | television | 300 % |
| Virtual display, or an adapter that hides the EDID | nothing is known | monitor | the system's scale |
| Phone, its screen mirrored on a television | built in | hand | a finger's size |

### The size on a television

**Height / 720: 150 % at 1080p, 300 % at 4K.** So a television shows 1280 x 720 units, however large it is, and fewer only when its system's scale asks for more. The height is that of the window in the display's own pixels, not that of a smaller picture. That assumes that people sit farther from a larger one; millimetres would be no better, since one in six gives no true size.

- Microsoft designs for televisions at [960 x 540 or 1280 x 720](https://learn.microsoft.com/en-us/previous-versions/windows/uwp/xbox-apps/designing-for-tv), Android at [960 x 540](https://developer.android.com/design/ui/tv/guides/styles/layouts). KDE's rule comes to about 1450 x 815 on a 55 inch 4K set.
- FAF's panels need 860 x 410 units (`HudWidth`, `HudHeight` in [`uiscale.lua`](../../data/scfa/modules/lua/ui/uiscale.lua)). At 960 x 540 they would leave the map little room.
- **720 is a start value, not a finding.** The first player who tried it finds 150 % comfortable on 72 inches at 4K ([trial](https://github.com/Draiget/scfa-re/issues/879#issuecomment-8051760988)), half of what the rule gives. More trials in front of televisions settle it before part 6 lands.

### A laptop on a television

| Event | What happens |
|---|---|
| The cable is plugged in | nothing, until the window moves there |
| The window moves to the television | it covers that display; the display record is read again; what stands on Auto follows |
| The lid is closed | the built-in screen leaves the list, the system moves the window: the same event |
| The cable is pulled | the window is back on the built-in screen, with that screen's sizes; what the player set for televisions stays saved |
| Both show the same picture | the farther viewer counts: television, if one of the two is one. Windows and macOS tell both |
| 120 Hz on the laptop, 60 Hz on the television | "the display's rate" is a rule and not a number, so the limit follows |
| macOS runs a 4K television at "1920x1080", which is 200 % | Interface size takes the larger value: 300 % |

**A size that the player sets is kept for the kind of display,** one each for monitor, television and hand. So the television's size does not come along to the laptop, and the profile holds no name or serial number of a display.

## Phones and tablets

| Question | Decision | Why |
|---|---|---|
| Who enlarges a smaller picture? | the game's own fit, as everywhere | [`setFixedSize`](https://developer.android.com/reference/android/view/SurfaceHolder#setFixedSize(int,%20int)) enlarges the whole surface, so the interface gets soft; and [SDL](https://github.com/libsdl-org/SDL/blob/release-3.4.18/android-project/app/src/main/java/org/libsdl/app/SDLSurface.java#L238-L243) divides a finger's place by the surface's width |
| What does that cost? | not measured yet; measured before Android offers Resolution | the system's way comes ["without any additional cost"](https://android-developers.googleblog.com/2013/09/using-hardware-scaler-for-performance.html). If ours costs too much: two surfaces, a fixed one for the picture and one above it for the interface |
| How small may a button get? | a build button (48 units) at least 6 mm, by the screen's real millimetres | [Google](https://support.google.com/accessibility/android/answer/7101858) advises 9 mm. The match needs 410 units of height. With buttons of 9 mm that is 77 mm of glass, more than a phone has; with 6 mm it is 51 mm |
| Cut-outs, rounded corners, the system's bars | the picture fills the window, the interface keeps to the safe area (`SDL_GetWindowSafeArea`) | the same holds for a laptop's camera housing. A 3D view that touches the interface's edge is drawn to the window's edge |
| Folding, split screen, another display | the window has a new size or a new display: the same event as on a computer | the activity has to be resizable and to handle `density`, `colorMode` and `touchscreen` itself, as [Android asks of games](https://developer.android.com/guide/practices/device-compatibility-mode) |
| Refresh rate | the frame rate limit is passed on as a wish, [`setFrameRate`](https://developer.android.com/media/optimize/performance/frame-rate), only where the change is seamless | "there is no guarantee": the rate that came is read back, and the limit follows it |

Whether a tablet, which has the room, starts with larger buttons is a question for the presets and for [#667](https://github.com/Draiget/scfa-re/issues/667).

## Adaptive

1. **The target is missed:** the 3D resolution goes down first, to 33 % at the least. The Interface resolution goes last, and only if its measured time promises more than its extra pass costs.
2. **The target is met:** the interface comes back first, because it is read; then the 3D resolution, up to 100 %.
3. **Only at 100 %** spare time goes to more frames, up to the limit. **Only after that** it goes above 100 %, up to the player's ceiling.
4. **A late processor lowers nothing:** fewer pixels would not help it.

It works with every kind of anti-aliasing. With an unlimited frame rate it never gets above 100 %, and the option's text says so.

## Built today

| Piece | On `master` | In an open pull request |
|---|---|---|
| Full screen at another size | the display keeps its mode on Windows with Direct3D 11, 12 or Vulkan and on Linux: the picture is drawn at that size and fitted into the window by [`FitPass`](../../src/scfa/gal/FitPass.h), and the interface is drawn after that in the window's own pixels: [`InterfaceInWindow`](../../src/moho/render/InterfaceInWindow.h). Direct3D 9 switches the mode: [`SetFullscreenMode`](../../src/platform/sdl/WindowSdl.cpp). On macOS the size is that of the 3D picture alone and the interface stays sharp ([#947](https://github.com/Draiget/scfa-re/pull/947)) | - |
| Switch the display's mode | the console variable `wnd_SwitchDisplayMode`, off; no option yet and not saved | - |
| Window, area and picture of a frame | [`ScreenSpaces`](../../src/scfa/view/ScreenSpaces.h), asked by mouse, touch, text entry, the cursor and its lock: [`FrameSpaces`](../../src/moho/app/FrameSpaces.h) | - |
| Alt+Tab in Full screen | SDL and the window manager handle focus loss on Linux. On Windows [`APP_GiveWayToOtherPrograms`](../../src/moho/app/ResolutionCommands.cpp) minimizes the game on a single display | - |
| Another program changes the display's mode, or puts the game on another display | borderless full screen covers its display again, and the picture is fitted anew: [`FollowDisplay`](../../src/moho/app/WSupComFrame.cpp) | - |
| 3D resolution | 33 to 200 %, or Adaptive, which holds Target frame rate on Direct3D 12 and Vulkan, from 960x540 pixels (33 % of a 4K window, 50 % of Full HD) up to Highest 3D resolution, and is Default on Direct3D 11, or about 1.5 million pixels on a weak graphics chip. Computers start on Default, 75 % above Full HD, phones and weak graphics chips on Adaptive with at most about 1.5 million pixels: [`DynamicResolution`](../../src/scfa/gal/backends/common/DynamicResolution.h). Above 100 % the larger world is averaged into the view and takes at most a quarter of the graphics memory: `LargestRenderShareFor` in [`RenderScale.h`](../../src/scfa/gal/backends/common/RenderScale.h) | - |
| Interface size | 80 to 200 %, on touch screens to 400 %, chosen in [`uiscale.lua`](../../data/scfa/modules/lua/ui/uiscale.lua). With a mouse the engine enlarges: Lua sees units alone, and [`UiPlacement.h`](../../src/moho/ui/UiPlacement.h) says how many pixels each has. On touch screens Lua does it: sizes set through FAF's layout helpers follow, sizes that a mod writes into a control itself do not | - |
| Interface size at Auto | the system's scale of the display the window is on, also when it changes, whatever the resolution is: [`UI_NoteDisplayScale`](../../src/moho/ui/UiDisplayScale.cpp) | - |
| Frame rate limit | the display's rate and its parts, fixed numbers, Unlimited; any other number with `/maxfps`. A profile without one starts at the display's rate: [`FrameLimitRule.h`](../../src/moho/render/FrameLimitRule.h) | - |
| Phones and tablets | the whole screen; [`SC_PrimaryAdapter`](../../src/moho/app/ResolutionCommands.cpp) ignores the size; the match at two thirds of the system's scale; no safe area; the activity is [not resizable](../../android/app/src/main/AndroidManifest.xml) | - |
| The display the game is on, and its kind | [`APP_MainDisplay`](../../src/moho/app/MainDisplay.h): what Windows, Linux, macOS and Android tell of it goes through the port [`Display.h`](../../src/platform/Display.h) into a [`DisplayRecord`](../../src/scfa/view/DisplayRecord.h), and [`JudgeDisplay`](../../src/scfa/view/DisplayKind.h) gives the kind. The log names both ("display: the game is on ..."). No size depends on the kind yet | - |
| The plan: what the choices come to on this display and card | [`ResolveScreen`](../../src/scfa/view/ResolveScreen.h), asked through [`APP_ScreenPlan`](../../src/moho/app/FrameSpaces.h). Who brings a resolution to the display, where Interface size starts and what Default 3D resolution comes to are decided there; the sizes of a frame's 3D targets still in [`RenderScale.cpp`](../../src/moho/render/RenderScale.cpp), by the same [`RenderShare.h`](../../src/scfa/view/RenderShare.h), since the menu's battle and each view have sizes of their own | - |
| The spaces 3D, interface units and interface pixels, Interface resolution | nothing | - |

## States and events

"Exists" names a test on `master`. All others are written with their part.

| State or event | What happens | What proves it |
|---|---|---|
| First start | everything on Auto, by the display the window is on | the plan, over [Real cases](#real-cases) |
| A saved resolution with a refresh rate above the display's | the resolution stays, the rate no longer counts: the display keeps the one it has. "Switch the display's mode" brings both back, also for a resolution chosen meanwhile, which is saved with the display's highest rate for it | exists: the saved keys, [`DefaultSizeTests`](../../tests/shell/DefaultSizeTests.cpp); by hand on a display |
| Older profile | a saved frame rate limit stays, Off too, only a profile without one starts at the display's rate; `1024,768,60`, which FAF writes into each new profile, means the display's, and `1024,768,0`, which the list has since part 5, is a player's own choice; 100, Default and Automatic of `render_scale` become Adaptive; other values stay | pieces of old profiles |
| A place of a window saved in pixels, before the engine drew in units | places stay saved in pixels, as FAF's own game and older builds read them; an open window keeps its place on the screen when the size changes | exists: [`LuaUiScaleTests`](../../tests/lua/LuaUiScaleTests.cpp) |
| A saved smaller size, first start with part 7 | its enlargement moves once into an Interface size that the player chose, to the nearest step, at most 200 %, and the saved places of the windows move with it: about the same layout as before. At Auto the interface gets the system's scale, as at every resolution | exists: [`LuaUiScaleTests`](../../tests/lua/LuaUiScaleTests.cpp) |
| The size is larger than the window, or has another shape | the largest picture of that shape that fits; bars beside it | exists: the fit over all pairs, [`ScreenSpacesTests`](../../tests/view/ScreenSpacesTests.cpp), and on each renderer, [`FitPassTests`](../../tests/gal/FitPassTests.cpp) |
| A setting is changed, also in a match | its own quantity changes at once, no other | independence, below |
| The window is resized, unfolded or moved to another display | new display record, new plan, the interface is laid out again | made-up display lists; exists for full screen on another display: [`FullscreenWindowTests`](../../tests/shell/FullscreenWindowTests.cpp) |
| Another program changes the display's mode | the window covers the display again | exists: [`FullscreenWindowTests`](../../tests/shell/FullscreenWindowTests.cpp) |
| The window's display disappears | the system moves the window, then as above | made-up lists; by hand on a laptop |
| The system's scale changes | Interface size at Auto follows | exists: [`LuaUiScaleTests`](../../tests/lua/LuaUiScaleTests.cpp) |
| Another program takes the keyboard (Alt+Tab), Full screen | on Windows the game is minimized with one display and stays with a second one; on Linux and macOS the system decides, and the game minimizes nothing | exists: made-up display lists, [`FullscreenWindowTests`](../../tests/shell/FullscreenWindowTests.cpp); by hand on one and on two displays |
| The same, Borderless window or Windowed | the game stays in sight on every system | the same |
| Minimized, or a window without a size | the last plan stays; menus and lobbies go on, with nothing drawn | the plan with zero sizes; by hand in a lobby |
| Processor late, stalls, a card that measures nothing | no pixel is given up for it | exists: [`DynamicResolutionTests`](../../tests/gal/DynamicResolutionTests.cpp) |
| Device lost, or a change to Direct3D 9 or 10 | images are made again; with 9 and 10 the plan takes the display's mode as the picture | the plan for each renderer |
| Mouse or finger on a bar | scrolls as at the nearest edge; a click does nothing | exists: there and back for window and picture, [`ScreenSpacesTests`](../../tests/view/ScreenSpacesTests.cpp), and the game's events, [`FullscreenWindowTests`](../../tests/shell/FullscreenWindowTests.cpp) |
| Text entry | where the player sees it, in the window's pixels | exists: [`FullscreenWindowTests`](../../tests/shell/FullscreenWindowTests.cpp) |
| Screenshot (`dump_Frame`) | the window's pixels with the bars, as the player sees them | by hand, in the trial of part 7 |
| Second window ([#1043](https://github.com/Draiget/scfa-re/issues/1043)) | a display record, a plan and spaces of its own; two windows on the same kind of display share its saved size, the last change counts | the plan with two windows |
| A mod with fixed pixels; one that multiplies by `ui_scale` | the first grows; the second reads 1 when it asks for `options.ui_scale`, and does not grow twice. One that takes the number out of the whole `options` table still gets the player's choice, as the options window does | two small mods |
| Players with different settings, a recorded game | the simulation gets none of it: orders carry places in the world | one game under two plans, equal checksums |

## Decisions

| Decision | Why | Refused, and why |
|---|---|---|
| The display keeps its mode on every system | other windows, other displays and the refresh rate stay as they were, also after a crash | switching it, as today: stays for Direct3D 9 and 10, and as an option |
| Three display modes, not two | the list has Borderless window today, and players use it to keep the game in sight behind another program ([trial on a television](https://github.com/Draiget/scfa-re/pull/1112#issuecomment-8052341739)) | Windowed and Full screen alone: since the display keeps its mode, one of the two habits would be lost |
| Resolution is the whole picture | it is what the word means in other games, and effects cost pixels too | the 3D view alone: that is 3D resolution |
| The interface is drawn after the fit | text stays sharp at every Resolution | inside the picture: enlarged with it, and soft |
| Interface size belongs to the engine | every panel and mod grows, also with fixed pixels ([#505](https://github.com/Draiget/scfa-re/issues/505)) | a factor in Lua: only code that goes through the layout helpers or multiplies by it follows |
| Auto takes the system's scale first | it holds the player's own correction | millimetres alone: zero on projectors, a bare ratio on televisions, made up without an EDID |
| A television is told by several signs, and only raises the start | no sign is enough alone, and a wrong guess must cost one change at most | asking at the first start: a question before the first look at the game |
| One saved size for each kind of display | a laptop and its television need different ones | one for all; or one for each display, which puts its identity into the profile |
| The limit starts at the display's rate | frames above it are hardly seen, but paid for with heat and noise | Unlimited: Adaptive would never have time to spare |

## Known holes

| Hole | What could happen | Meanwhile |
|---|---|---|
| No sign tells where the player sits | a television on a desk starts too large, a small one across the room too small | one change, kept for that kind |
| macOS has no documented call for the connection | a large DisplayPort monitor is taken for a television | the entry in the registry was seen on one Mac with an Apple chip: read if there, never required |
| A USB-C to HDMI adapter may look like DisplayPort on Windows; not tried | a television without "TV" in its name starts as today | one change |
| Mirroring cannot be told on Linux and Android; wireless displays were not examined | a start as at a desk | one change |
| Android on a television: the app has no entry for a television's start screen; not tried there | not known | the rule's first line covers the size |
| Android may letterbox or rescale the game after folding and offer a restart, which ends the match | a lost match; read in Android's documents, not tried | nothing, until part 8 |
| Mods that mix pixels and units | panels in wrong places | the trial before part 6 found none in our own code, FAF's and four interface mods. Sizes that the engine draws on the map in pixels, as the economy overlay and painted lines, take the number of pixels from a hook of FAF's file |
| A smaller Resolution and 3D below 100 % together | the world is enlarged twice, softer than once | never at the defaults |

## The way in parts

Each part is useful alone. "On `master`" names what is merged, "open" the pull request that has the rest.

| Part | State | Needs | Issues |
|---|---|---|---|
| 1. Full screen covers its display again after another program changed the mode | on `master` | - | [#879](https://github.com/Draiget/scfa-re/issues/879) |
| 2. macOS keeps its mode; Adaptive with a target; the display's real rates | on `master`, except that a computer does not start on Adaptive yet | - | [#876](https://github.com/Draiget/scfa-re/issues/876), [#877](https://github.com/Draiget/scfa-re/issues/877), [#962](https://github.com/Draiget/scfa-re/issues/962) |
| 3. The names: registry, titles, texts, tests | on `master`; Resolution and Display mode are one row, Primary Adapter | - | [#1074](https://github.com/Draiget/scfa-re/issues/1074) |
| 4. One holder of the sizes: display record, `ResolveScreen`, `ScreenSpaces` with fit, mouse and cursor | on `master`, except that Resolution and Display mode are one row, Primary Adapter | - | [#880](https://github.com/Draiget/scfa-re/issues/880), [#1043](https://github.com/Draiget/scfa-re/issues/1043) |
| 5. The picture at Resolution on Windows and Linux: the display keeps its mode, the layout stays as it is | on `master` | 4 | [#879](https://github.com/Draiget/scfa-re/issues/879) |
| 6. Interface size in the engine, its start by the kind of display | in part on `master`: the engine enlarges, except on touch screens; the start is the system's scale | 4 | [#455](https://github.com/Draiget/scfa-re/issues/455), [#667](https://github.com/Draiget/scfa-re/issues/667) |
| 7. The interface after the fit | on `master` for Windows and Linux. macOS keeps the path of its own that #947 gave it, where a resolution is that of the 3D picture alone: there too the interface is sharp, and as large at every resolution. Android does not offer Resolution yet | 5, 6, and its trial | [#1113](https://github.com/Draiget/scfa-re/issues/1113) |
| 8. Android: a window that may change, the safe area | not begun | 4 | - |
| 9. 3D resolution above 100 %, with its ceiling | on `master` | 2 | - |
| 10. Interface resolution | not begun | 7, and its measured cost | - |

**A resolution no longer changes the size of the interface.** It did on Windows and Linux before part 7, as a switched display does. Two steps of that part are left: macOS off its own path, so that a smaller resolution saves the work of its effects too, and Resolution on Android, once its cost is measured.

**Two trials come first, because each can stop a part:**

- **Before part 6:** interface units of the window divided by 1.5, Lua's factor at 1. The edges of all controls must equal those of 2560x1440 at 100 %, with the most used mods. **It holds:** in the menus no edge differs (3,054 to 4,858 controls a page). In a match, also with four interface mods, no size differs, and only the windows a player places (chat, minimap), which stay at their saved pixels, and rows sorted by the computer players' random names are elsewhere.
- **Before part 7:** a 2560x1440 picture on a 4K display, the fit called before stage 6 of the frame. Expected: the same layout, with sharp text. **It holds**, tried with a picture of half the window's size in a window 3840 pixels wide: in the menus (3,107 controls) and in a match (862) every control stands where it does without a smaller picture, except rows with the computer players' random names, and text is as sharp. The glass look, a picture with bars beside it, Direct3D 11 and Vulkan give the same. What is drawn on the map stays a part of the picture, the minimap's map too: strategic icons and life bars are enlarged with it. Drawing the interface in the window's pixels costs a GTX 1060 0.37 ms a frame there.

## What keeps it so

| Check | Turns red when |
|---|---|
| Names, over all rows of ours, in every language: `OptionNames` in [`VisualPresetRegistryTests.cpp`](../../tests/render/VisualPresetRegistryTests.cpp), `EveryRowBuiltInLuaSaysWhatItChanges`, `NoTitleSaysScaleInAnyLanguage` | a title disagrees with its row's quantity, or says "scale" |
| Independence: each setting through all its values, the others fixed, on every real case | the plan changes in more than that one quantity |
| Real effect: a panel and a line of text drawn unseen and read back | another Resolution moves an edge on the display, or another Interface size changes the 3D image |
| There and back: each pair of spaces | a unit comes back as another |
| One owner, by reading the code | a pixel density or a window's size is asked outside `ScreenSpaces`, or a mode is switched outside its one place |
| Saved keys | a key is lost, renamed or read differently |

Each is first seen to fail on a planted fault: Interface size multiplied by window / picture; a row titled "UI scale"; a mouse path that forgets the bars. Above the registry stands a `GUARDED` comment with the terms, their reason and a link here.

## How to change it

1. **A new setting:** decide whether it is a resolution or a size, and of what. If it is both, it is two settings.
2. **A new sign or a new kind of display:** add its real case to the table first, then the rule; count again on the collection. More than 2 of the 376 monitors told wrong is a step back.
3. **A new system:** fill its row in [Every system](#every-system). An exception needs the proof that there is no other way.
4. **Any change of the frame's order:** both trials again, and the real effect on every renderer.
