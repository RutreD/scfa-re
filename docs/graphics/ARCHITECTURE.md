# How the graphics are put together

Where the drawing code is heading: a small core that decides, ports that it speaks through, and adapters for each graphics interface, upscaler and system. **This is a plan.** What exists is marked **today**; everything else is not built yet. What the sizes mean stands in [Resolution and size](RESOLUTION_AND_SIZE.md), how the renderers of today work in [Renderer backends](RENDERER_BACKENDS.md).

## What it is for

A new graphics interface (Metal), a new upscaler (FSR, DLSS, XeSS, MetalFX) or a new kind of display is added as one folder, without a change in the rest of the game. It must cost no measurable time in a frame, and never reach the simulation.

## The rules, in this order

1. **The simulation knows nothing of it.** Another renderer, upscaler or size gives the same game.
2. **A layer adds no price to the computing.** It is crossed once a draw at most. Crossing it allocates nothing, copies no picture or array, takes no lock and looks nothing up by name.
3. **Within that, clean layers are the normal case.** Decisions in the core, makers' languages in adapters, ports between them. A shortcut "for speed" without a measurement is a fault.
4. **Where both cannot be had, the merge happens inside an adapter,** with a measurement, and the port stays as it is. So the next adapter does not have to pay for the trick of the last one.
5. **A new wish finds its layer first.** If it fits none, this page is changed before the code.

## How it works

```mermaid
flowchart LR
  app["src/moho/app: puts it together"] --> core
  passes["src/moho/render: the world's passes"] --> gpu
  passes --> up
  core["Core: src/scfa/view, begun"] --> passes
  gpu(["Port: Device"]) --- cards["d3d9, d3d10, d3d11, d3d12, vulkan; planned: metal"]
  up(["Port: Upscaler, planned"]) --- scalers["own, FSR, DLSS, XeSS, MetalFX"]
  show(["Port: Display"]) --- systems["SDL, Windows, macOS, Android"]
  show --> core
```

1. **The core decides, with numbers alone.** Choices, display and card go in, a plan of the frame comes out: which stages, at which sizes, by which upscaler. No call into a card or a system, so each case is a test without a window.
2. **A port is what the game needs, in the game's words.** `Device` (today) is the graphics card. `Upscaler` will make a large picture from a small one, and `Display` tells what there is to know of the display that a window is on.
3. **An adapter speaks one maker's language.** Only it includes that maker's headers. It may be as clever inside as it likes.
4. **One place puts them together,** when the game starts: `src/moho/app`.

## Folders

```text
src/scfa/
  view/                     CORE. Knows no card, no system, no class of the original game
    DisplayRecord.h           today: name, pixels, millimetres, scale, rate and connection of one display
    DisplayKind.{h,cpp}       today: monitor, television or hand
    ResolveScreen.{h,cpp}     today: choices + display + card -> the sizes in effect, each with its reason
    RenderShare.h             today: what each 3D resolution comes to in a window
    ScreenSpaces.{h,cpp}      the sizes of one frame, and the only conversions; today: window, area and picture
    FramePlan.{h,cpp}         the stages of one frame, as data
    ChooseUpscaler.{h,cpp}    which upscaler: a pure function of card, system and choice
    DynamicResolution.h       the share of pixels by the frame's time; today in gal/backends/common
  gal/
    Device.hpp, ...         PORT, today: the graphics card
    FitPass.{h,cpp}         adapter on Device, today: the finished picture into the window
    upscale/
      Upscaler.h            PORT, today: from the drawn picture of a view to the wanted one
      TemporalUpscaler      adapter on Device, today; moho/render/TemporalAA moves the camera and fills its input
    RenderScalePass         the own sharp one, today: every frame that no other upscaler makes
    backends/               ADAPTERS
      common/                 shared by adapters; decides nothing for the game
      d3d9/ d3d10/ d3d11/ d3d12/ dxgi/ vulkan/     today
      d3d11/upscale/ d3d12/upscale/ vulkan/upscale/   a maker's upscaler, beside its interface
      metal/ metal/upscale/                        planned
src/platform/
  Window.h                  PORT, today: window and events
  Display.h                 PORT, today: a window's display, as DisplayRecord
  sdl/ windows/ posix/ touch/                      ADAPTERS, today
src/moho/render/            the world's passes: users of the ports, stay where they are
src/moho/app/               puts everything together at the start
```

- **What rebuilds the original game keeps its place.** `src/moho` follows the original's modules, so nothing moves there for tidiness.
- **A maker's upscaler lives below its graphics interface,** not in a folder "dlss" of its own. It needs the native device and command list, and so these never leave the adapter.
- **A shader lies beside the pass that uses it,** as most do today.

### Who may include what

| Folder | May include | Never |
|---|---|---|
| `scfa/view` | the standard library, `scfa/core` | `gal`, `platform`, `moho`, headers of a system or maker |
| `scfa/gal`, without `backends` | `scfa/view`, `scfa/core` | `backends`, `moho`, Direct3D, Vulkan and Metal headers. One file is excepted: `Device.cpp` makes the adapter that was chosen |
| `scfa/gal/backends/<interface>` | the port, `common`, its maker's headers | `moho`, another interface's folder |
| `platform/<system>` | the ports of `platform`, `scfa/view`, its system's headers | `moho/render`, `gal/backends` |
| `moho/render`, `moho/ui` | the ports, `scfa/view` | `backends/<interface>` |
| `moho/app` | everything: it chooses the adapters | - |
| the simulation | none of this | all of it |

**Today it is not so everywhere:** 16 files of `src/moho`, `src/editor` and `src/platform` include a Direct3D folder, `Device.hpp` takes `D3DVIEWPORT9`, `RenderScalePass.h` takes its arithmetic from `backends/common`, and the Vulkan renderer shares files that lie in the Direct3D folders. The rule starts with these as its list of exceptions, and the list only gets shorter.

## No time lost

What a port costs is decided by **how often it is crossed**, so that is what the design fixes:

| Crossed | Form | Example |
|---|---|---|
| once at the start | whatever is clearest | choosing the renderer |
| once a frame or view | a virtual call | `Upscaler`, `Display`, the plan |
| once a draw | a virtual call, with everything for the draw in one argument | `Device` |
| once a unit, vertex or pixel | **no port:** arrays in, one call; a shader made for the case when the pipeline is built, not a branch in it | unit records, icons, the shaders |

**What a call costs, measured:** 0.76 ns through the interface and 0.76 ns directly, on an Apple M4, clang with `-O3`, 200 million calls. The target was the same each time, as it is in a game that has chosen its renderer. The slowest view in [the measurements of the unit models](../measurements/VIRTUAL_GEOMETRY.md) has 2,324 draw calls for the models in a frame of 57.9 ms, with the savings of that page switched off. If each took ten calls through the port, that is 0.02 ms or 0.03 % of the frame; at 10 ns a call, an assumption for one that the processor guesses wrong, it is 0.4 %. With those savings on, as the game is shipped, there are fewer: 435 draw calls in 35.7 ms.

**Conclusion:** at this frequency the calls are not what costs. Small calls in the innermost loops would be, because the compiler cannot see through them, and the table forbids those. Work that a port hides, such as a copy or a wait, is not in these numbers; the frame's time before and after each part shows it.

### What each build binds, and when

| Build | Graphics interfaces in it | Bound | Upscalers that can join |
|---|---|---|---|
| Windows | Direct3D 9, 11, 12, Vulkan (today); Direct3D 10 is built too, but does not start | when the game starts: the player and the card decide | own; FSR, DLSS, XeSS with Direct3D 11, 12 or Vulkan, as each allows |
| Linux | Vulkan (today) | **when compiling** | own, FSR 3.1, DLSS |
| macOS | Vulkan through MoltenVK (today); Metal beside it until it draws the same; then Metal alone | at the start while there are two, else when compiling | own, MetalFX |
| Android | Vulkan (today) | when compiling | own, FSR 3.1 |
| Headless, server | none | - | - |

- **Where a build holds one adapter, the compiler can remove the port, today already.** The released game is optimized across files, and [`fast.cmake`](../../cmake/settings/fast.cmake) sets `-fwhole-program-vtables` with it: a virtual call with one target in the program becomes a direct one that can be inlined ([how it works](https://clang.llvm.org/docs/LTOVisibility.html)). So there is no `#ifdef` and no second form of the source. For the simulation it was worth about 1 % ([switches](../reference/SWITCHES.md)); whether it reaches the calls of `Device` is still to be looked up in the linker's report.
- **Where a build holds several,** the choice is made once. Inside the chosen adapter the calls are direct when its class is `final`, as those of Direct3D 11, 12 and Vulkan are.

### Layers that may be merged

The plan names stages, not passes. An adapter may do several stages in one pass if it is faster: enlarging, sharpening and smoothing of edges together, as `ren_RenderScaleFast` does today, or, on phones and Apple's chips, stages that read only their own pixel inside one tile pass, so that a picture need not go out to memory and back. Enlarging reads its neighbours and stays a pass of its own there.

1. The adapter says which stages it takes; the plan leaves them out.
2. The merged pass draws the same picture as the single stages, within a bound that its test names.
3. It is faster by a measurement on a card of that kind; without one it is not merged.
4. The single stages stay as the way for cards that lack what the merged pass needs.

## 3D resolution and its upscalers

"3D resolution" says how many pixels are drawn. **Who makes the full picture of them is exchangeable,** and the player's setting does not change with it. The port is [`Upscaler.h`](../../src/scfa/gal/upscale/Upscaler.h); it holds what the own temporal one needs, and the rest of this comes with the first upscaler that asks for it: the facts, the motion picture, the near and far plane, the exposure, the frame's time.

```cpp
struct UpscalerFacts      // what an adapter says of itself on this card, once at the start
{
  Inputs needs;           // colour; depth, motion, jitter, camera as each asks
  float smallest, largest; // the shares of the wanted size that it takes
  Stages takes;           // enlarging alone, or anti-aliasing and sharpening with it
};

struct UpscaleInput       // one view of one frame; all pictures at the drawn size
{
  Texture& color;         // the world before the interface
  Area from, to;          // the view's part of the pictures and of the target: views can share them
  Texture* depth;
  Texture* motion;        // from this frame's place to the last one's, in drawn pixels, without the jitter
  Offset jitter;          // this frame's shift, in drawn pixels
  Camera now, before;     // plain matrices, near and far plane, angle of view; a type of the core
  float exposure;         // 1 when the picture is already mapped for the screen
  float frameMs;
  bool cut;               // the camera has jumped: forget the last frames
};

class Upscaler            // one for each view: it owns that view's history
{
public:
  virtual bool Upscale(const UpscaleInput& input, RenderTarget& into) = 0;
};
```

- **Each adapter turns this one convention into its maker's.** Nobody else knows theirs.
- **A share that the chosen one does not take** goes to the own upscaler. At 100 % nothing is enlarged; above it the own one makes the picture smaller.
- **`false` means: this frame was not made.** The input is untouched, so the own sharp upscaler makes the same frame from it, and the next frames go the same way. No frame is lost and none is shown half made.

| Upscaler | Where it can run | Needs | Its terms | State |
|---|---|---|---|---|
| Own, sharp | Direct3D 11, 12, Vulkan | colour | ours | **today** |
| Own, temporal | Direct3D 12, Vulkan | colour, depth, jitter, camera | ours | **today** |
| [FSR 3.1](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v1.1.4), from source | Direct3D 12, Vulkan: its shaders run through `Device`, on cards of any maker that can write and read the kinds of textures it keeps | + motion | [MIT](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v1.1.4/LICENSE.txt) | **today**, chosen with `ren_Upscaler 1` |
| [FSR 4](https://gpuopen.com/manuals/fsr_sdk/techniques/super-resolution-ml/) | listed Radeon cards and Ryzen chips; Windows; Direct3D 12, Vulkan | + motion | [AMD's binaries, under conditions](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/docs/license.md) | terms first |
| [DLSS](https://github.com/NVIDIA/DLSS) | NVIDIA RTX; Direct3D 11, 12, Vulkan; Windows, Linux | + motion | [NVIDIA's binaries, under conditions](https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt) | terms first |
| [XeSS](https://github.com/intel/xess/blob/main/doc/xess_sr_developer_guide_english.md) | Windows x64; Direct3D 11, 12, Vulkan, cards differ by interface | + motion | [Intel's binaries, unmodified](https://github.com/intel/xess/blob/main/LICENSE.txt) | terms first |
| [MetalFX](https://developer.apple.com/documentation/metalfx/mtlfxtemporalscaler) | macOS on cards that it supports, with Metal | + motion | part of the system | with Metal |

**All that come from outside ask for colour, depth, motion and jitter.** So one port serves them, and the work that opens the door to every one of them is the same: **a motion picture.** The movement of units is a list of boxes (`ren_TaaMotion`, [`UnitMotionGrid.h`](../../src/moho/render/UnitMotionGrid.h)). The own temporal upscaler works out from them, for each pixel it asks about, where the pixel was. For FSR a pass before it writes that down for every drawn pixel ([`Fsr3Upscaler.h`](../../src/scfa/gal/upscale/Fsr3Upscaler.h)); the next one from outside takes the same picture.

**Windows, with cards of three makers:** the own upscalers run on all of them and stay the start. A maker's upscaler is offered where its adapter says that the card can do it. The choice is `ChooseUpscaler`, a pure function, tested over cards that do not have to be there.

**Terms come before code.** This project is under the [AGPL-3.0](https://github.com/Draiget/scfa-re/blob/master/LICENSE). NVIDIA's terms forbid any use that would make its SDK "subject to an open source software license" (section 4e); AMD's FSR 4 and Intel's XeSS come as binaries with conditions of their own. So nothing of them enters the repository while that is so. Their place is kept: a folder below their interface, and nothing else would change. FSR 3.1 from source and MetalFX do not have this question.

## Metal on the Mac

- **Why:** today each call goes through Vulkan and MoltenVK to Metal. A renderer of our own can use tile passes, Apple's upscaler and its ray tracing directly.
- **As what:** one more adapter of `Device` in `backends/metal`, built beside Vulkan until both draw the same pictures. Then Vulkan leaves the Mac's build.
- **First:** a measurement of what MoltenVK takes of a frame's time, and the way of the shaders. Their one source is HLSL; it reaches Metal through DXIL and Apple's converter, or through SPIR-V.

## States and events

| State | What happens | What proves it |
|---|---|---|
| The card lacks what an upscaler needs, or its file is missing or old | it is not offered; the log says why | `ChooseUpscaler` over made-up cards |
| It refuses in the middle of a game | the own sharp upscaler makes the same frame and those after it; one line in the log | an adapter that refuses on purpose |
| No motion picture for a view | the camera's movement alone, as today | the same picture as today |
| The camera jumps | `cut`: the history is dropped | no trace of the old view in the next frame |
| The size changes, a phone is unfolded | the view's upscaler is made again before the next frame, or takes the size if it can | sizes up and down in a row |
| Minimized, a view without a size | nothing is drawn or enlarged, nothing is made again | a view of 0 x 0 |
| Two views or windows | an upscaler, and so a history, for each; it goes with its view | two views, moved apart; one closed |
| The device is lost | everything that belongs to it goes, then as today: Direct3D makes it again, Vulkan ends the game with its reason | the adapters' tests |
| The renderer is changed | adapters and facts are asked again, and the plan is made again from them | the plan for each interface |
| Another upscaler, another renderer | the simulation does the same | one recorded game under two of them, equal checksums |

## Decisions

| Decision | Why | Refused, and why |
|---|---|---|
| Ports cut by frequency of use | keeps the innermost loops free of calls | a port for each class: many small calls, lost inlining |
| Virtual calls, removed by the compiler where one adapter is in the build | one source, tests with made-up adapters | templates over the interface: all of the drawing code compiled once for each; `#ifdef`: forms that nobody tests |
| The choice of an upscaler in the core | it needs facts, not a card | in `gal`: the core would have to include it |
| A maker's upscaler below its interface | native handles stay inside | a folder for each maker: the port would have to hand out native handles |
| The core returns data | tested without a card, and the same on each system | a core that calls the card in turn: needs a card to be tested |
| The makers' files are loaded while running, if at all | the game starts without them | linking them: the game would not start on another card |

## Known holes

| Hole | What could happen | Meanwhile |
|---|---|---|
| The movement within a unit (turrets, legs) is not known | they follow the unit's body, and smear a little where they move against it | as with the own temporal upscaler |
| Particles and water have no depth or motion | trails behind smoke | FSR gets no mask of such pixels yet, and the own one has none either |
| `Device` speaks Direct3D 9 in places | Metal would have to translate it | cleaned call by call, before Metal |
| Microsoft's [DirectSR](https://devblogs.microsoft.com/directx/directsr-preview/) promised one interface for all makers | could replace three adapters on Direct3D 12 | known to us only as a preview of 2024; looked up again before the first maker's adapter |
| MetalFX over MoltenVK, by sharing its Metal textures | could come before our own Metal renderer | not tried |

## The way in parts

Each part leaves the game drawing as before, and can go out alone.

1. **The rule on includes,** with each of today's exceptions named in a list that only gets shorter.
2. **The core:** `scfa/view`, begun with `ScreenSpaces`, with `DynamicResolution` moved in. The same as part 4 of [Resolution and size](RESOLUTION_AND_SIZE.md#the-way-in-parts).
3. **The port `Upscaler`** (today) with the own temporal one behind it, and the own sharp one for the frames that it refuses. The jitter before drawing stays with the camera, in `TemporalAA`; the enlarging after it is the upscaler's. The same pictures as before.
4. **The motion picture** (today): the camera and units, written for the upscalers that ask for one.
5. **FSR 3.1 from source** (today), as the first upscaler from outside: its shaders as they came ([`dependencies/fsr3`](../../dependencies/fsr3/README.md)), run through `Device`, in the place of the SDK's own C++. `Device` has a second kind of compute program for it, with many textures (`GpuTextureDispatch`).
6. **`Device` without Direct3D types.**
7. **Metal,** then MetalFX.
8. **FSR 4, DLSS, XeSS:** once their terms fit.

## What keeps it so

| Rule | Check |
|---|---|
| Who may include what | a rule of [`tests/launch`](../../tests/launch) over the changed files |
| The core knows no card | it is compiled into a test program without one |
| Each adapter keeps the port's promises | one set of tests, run for every adapter that the machine has |
| No time lost | calls through a port counted in a fixed scene, compared with the last count; frame time measured before and after each part |
| The simulation sees nothing of it | recorded games with equal checksums under two renderers |

## Reviewing a change

An architecture is cheap to hold and dear to mend, so each change to the drawing code is read against this list, by a reviewer who has not written it:

- [ ] Each new file lies in the folder of its layer, and includes only what that layer may
- [ ] No name of a maker, system or graphics interface outside its adapter
- [ ] No crossing in a loop over units, vertices or pixels; none that allocates, copies, locks or looks up by name
- [ ] Every row of "States and events" has its answer for the new part
- [ ] Frame time before and after, on the kind of card that it is for
- [ ] A shortcut names its measurement, lies inside an adapter, and leaves the way without it
- [ ] Each adapter's promises are held by the common tests
- [ ] This page says the same as the code

## How to add something

- **A graphics interface:** a folder in `backends`, a `final` class of `Device`, its name in the start's list, the common tests.
- **An upscaler:** a class of `Upscaler` below its interface, what it needs and which cards it takes, a row in the table above, its terms checked first.
- **A system:** a folder in `platform` that fills `DisplayRecord` and `Window`.
