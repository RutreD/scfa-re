// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RenderScale.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/RenderScalePass.h"
#include "moho/app/FrameDumpCommands.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/Backdrop.h"
#include "moho/render/DynamicResolution.h"
#include "moho/render/FxaaRenderer.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/PostRenderer.h"
#include "moho/render/ID3DDepthStencil.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/TemporalAA.h"
#include "moho/render/UiBackdrop.h"
#include "moho/render/d3d/CD3DDepthStencil.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/render/d3d/CD3DRenderTarget.h"

namespace moho
{
  float ren_RenderScaleSharpness = 0.6f;

  namespace
  {
    /**
     * gal / engine format codes of the head's targets (WRenViewport: kViewportHeadTargetFormat 2,
     * kViewportHeadDepthStencilFormat 3).
     */
    constexpr int kColorFormat = 2;
    constexpr int kDepthFormat = 3;

#if SCFA_PLATFORM_ANDROID // Fast enlarging: one pass in place of the upscale, sharpening, FXAA and Post passes
    bool ren_RenderScaleFast = true;
    TConVar<bool> gTConVar_ren_RenderScaleFast(
      "ren_RenderScaleFast",
      "Render scale below 1: one bilinear pass brings the world to the screen in place of the upscale, its "
      "sharpening, FXAA and Post, while anti-aliasing is FXAA or off, Sharpening Low or off, and TAA and colour "
      "grading are off. 0: the usual passes.",
      &ren_RenderScaleFast
    );
#endif
    TConVar<float> gTConVar_ren_RenderScaleSharpness(
      "ren_RenderScaleSharpness",
      "Render scale: strength of the sharpening after the upscale, 0 (none) to 1. Default 0.6. Taken as 0 while "
      "ren_Sharpen is above 0, whose post pass sharpens the upscaled view.",
      &ren_RenderScaleSharpness
    );

    void ApplyCommandLine()
    {
      static bool applied = false;
      if (applied) {
        return;
      }
      applied = true;
      fa::vector<fa::string> args;
      if (!CFG_GetArgOption("/renderscale", 1U, &args) || args.empty()) {
        return;
      }
      std::string value = args[0].c_str();
      for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      if (!value.empty() && value.back() == '%') {
        value.pop_back();
      }
      if (value == "100" || value == "0" || value == "off") {
        ren_RenderScale = 1.0f;
      } else if (value == "200") {
        ren_RenderScale = 2.0f;
      } else if (value == "150") {
        ren_RenderScale = 1.5f;
      } else if (value == "125") {
        ren_RenderScale = 1.25f;
      } else if (value == "85") {
        ren_RenderScale = 0.85f;
      } else if (value == "75") {
        ren_RenderScale = 0.75f;
      } else if (value == "67") {
        ren_RenderScale = 2.0f / 3.0f;
      } else if (value == "50") {
        ren_RenderScale = 0.5f;
      } else if (value == "33") {
        ren_RenderScale = scfa::gal::kSmallestRenderShare;
      } else if (value == "adaptive" || value == "auto") {
        ren_RenderScale = 0.0f;
      } else if (value == "default") {
        ren_RenderScale = -1.0f;
      } else {
        scfa::Warnf(
          "/renderscale %s is not default, adaptive, 200, 150, 125, 100, 85, 75, 67, 50 or 33; the render scale stays "
          "at %.2f",
          value.c_str(),
          ren_RenderScale
        );
      }
    }

    /**
     * What the scaled drawing keeps between frames, per head.
     */
    struct HeadState
    {
      std::shared_ptr<scfa::gal::RenderTarget> galColor; ///< the pass's targets the wrappers were made for
      std::shared_ptr<scfa::gal::DepthStencilTarget> galDepth;
      std::shared_ptr<ID3DRenderTarget> colorLock;
      std::shared_ptr<ID3DDepthStencil> depthLock;
      std::shared_ptr<CD3DRenderTarget> primary;
      std::shared_ptr<CD3DRenderTarget> secondary;
      std::shared_ptr<CD3DDepthStencil> viewportDepth;
      int width = 0;
      int height = 0;
    };
    HeadState gHeads[2];

    /**
     * The graphics memory a larger world may take its share of, asked once for a device: a graphics chip without its
     * own has half of what it shares with the processor. 0 when the API can't say.
     */
    scfa::gal::Device* gMemoryDevice = nullptr;
    std::uint64_t gMemory = 0U;

    [[nodiscard]] std::uint64_t GraphicsMemory()
    {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      if (device != gMemoryDevice) {
        gMemoryDevice = device;
        scfa::gal::DeviceRuntimeInfo info;
        gMemory = 0U;
        if (device != nullptr && device->GetRuntimeInfo(info)) {
          // Direct3D calls such a chip's memory shared, Vulkan the graphics chip's own: it is the system's either way.
          gMemory = info.integratedGpu || info.softwareRenderer
            ? std::max(info.dedicatedVideoMemory, info.sharedSystemMemory) / 2U
            : info.dedicatedVideoMemory;
          // Each display has targets of its own.
          if (const scfa::gal::DeviceContext* const context = device->GetDeviceContext(); context != nullptr) {
            gMemory /= static_cast<std::uint64_t>(std::max(context->GetHeadCount(), 1));
          }
        }
      }
      return gMemory;
    }
  } // namespace

  namespace
  {
    /**
     * HDR lighting is drawn at the size of the world, so a scale the player chose applies to it too. Default, which
     * nobody chose, leaves HDR its full size, unless temporal anti-aliasing runs, which does its own scaling.
     */
    [[nodiscard]] bool HdrKeepsDefaultFullSize(
      const bool temporal
    )
    {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      return ren_Hdr != 0 && !temporal && device != nullptr && HdrRenderer::DeviceCanDraw(*device);
    }
  } // namespace

  float REN_RenderShareCeiling(
    const float viewWidth,
    const float viewHeight,
    const int windowWidth,
    const int windowHeight
  )
  {
    ApplyCommandLine();
    const float share = scfa::gal::RenderScaleWithin(
      REN_RequestedRenderScale(viewWidth, viewHeight, windowWidth, windowHeight),
      REN_PictureShare(windowWidth, windowHeight)
    );
    if (share <= 1.0f) {
      return share;
    }
    if (!REN_MayDrawLargerWorld()) {
      return 1.0f;
    }
    return std::min(share, scfa::gal::LargestRenderShareFor(windowWidth, windowHeight, GraphicsMemory()));
  }

  float REN_GetRenderScaleFactor(
    const int windowWidth,
    const int windowHeight,
    const bool temporal
  )
  {
    ApplyCommandLine();
    if (temporal) {
      // Up to the window's size, temporal anti-aliasing draws the world at this scale itself and rebuilds the full view
      // in its resolve.
      return std::max(
        1.0f,
        REN_RenderShareCeiling(
          static_cast<float>(windowWidth), static_cast<float>(windowHeight), windowWidth, windowHeight
        )
      );
    }
    const scfa::gal::PictureSizeShare picture = REN_PictureShare(windowWidth, windowHeight);
    if (REN_RenderScaleSetting() < 0.0f && HdrKeepsDefaultFullSize(temporal)) {
      // The size chosen for full screen stays, and HDR lighting is drawn at it.
      return scfa::gal::RenderScaleWithin(
        REN_BackdropScaleFor(REN_BackdropActive(), picture.ofWindow, ren_BackdropScale), picture
      );
    }
    return REN_RenderShareCeiling(
      static_cast<float>(windowWidth), static_cast<float>(windowHeight), windowWidth, windowHeight
    );
  }

  void REN_AddWorld(
    scfa::view::ScreenChoices& choices,
    scfa::view::ScreenAbilities& can,
    const scfa::view::Extent picture
  )
  {
    ApplyCommandLine();
    choices.worldShare = REN_RenderScaleSetting();
    choices.adaptive = ren_RenderScale == 0.0f && choices.worldShare >= 1.0f; // else it is not measured yet
    can.defaultIsWhole = HdrKeepsDefaultFullSize(TemporalAA::Get().IsActive());
    can.largestShare = scfa::gal::LargestRenderShareFor(picture.width, picture.height, GraphicsMemory());
  }

  std::string REN_DefaultPictureText()
  {
    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr) {
      return std::string();
    }
    const int width = device->GetHeadWidth(0U);
    const int height = device->GetHeadHeight(0U);
    if (width <= 0 || height <= 0) {
      return std::string();
    }
    scfa::view::ScreenChoices choices;
    scfa::view::ScreenAbilities can;
    REN_AddWorld(choices, can, {width, height});
    choices.worldShare = -1.0f;
    choices.adaptive = false;
    can.switchesDisplay = false; // a size chosen for the 3D picture alone counts, and only that
    REN_GetPictureSize(&choices.resolution.width, &choices.resolution.height);
    const float share = scfa::view::ResolveScreen(choices, {}, can, {width, height}).worldShare;
    const auto side = [share](const int pixels) {
      return std::to_string(scfa::gal::RenderScaleExtent(static_cast<std::uint32_t>(pixels), share));
    };
    return " (" + side(width) + "x" + side(height) + ")";
  }

  namespace
  {
    float gWorldDrawScale = 1.0f;
  }

  float REN_GetWorldDrawScale()
  {
    return gWorldDrawScale;
  }

  bool REN_BeginScaledWorld(
    ScaledWorldFrame& frame,
    CD3DDevice& device,
    const int head,
    const bool temporal,
    std::shared_ptr<CD3DRenderTarget>& primary,
    std::shared_ptr<CD3DRenderTarget>& secondary,
    std::shared_ptr<CD3DDepthStencil>& viewportDepth
  )
  {
    frame = ScaledWorldFrame();
    scfa::gal::Device* const galDevice = device.GetGalDevice();
    // The frame dump (dump_Frame / dump_Frames) accumulates the viewport's own frame-sized target: it is drawn at full
    // size while it runs.
    if (galDevice == nullptr || head < 0 || head > 1 || dump_frameRate != 0) {
      return false;
    }
    const int windowWidth = device.GetHeadWidth(static_cast<unsigned int>(head));
    const int windowHeight = device.GetHeadHeight(static_cast<unsigned int>(head));
    const float ceiling = REN_GetRenderScaleFactor(windowWidth, windowHeight, temporal);
    const auto drawnWhole = [temporal] {
      if (!temporal) { // else temporal anti-aliasing chooses the share (TemporalAA::Jitter)
        REN_NoteWholeWorld();
      }
      return false;
    };
    if (scfa::gal::DrawsAtWindowSize(ceiling) || windowWidth < 16 || windowHeight < 16) {
      // Without temporal anti-aliasing Adaptive draws a smaller world here, into targets of the window's size.
      const bool adaptive = !temporal && REN_AdaptiveHoldsRate() && windowWidth >= 16 && windowHeight >= 16;
      if (gHeads[head].galColor && !(adaptive && gHeads[head].width == windowWidth)) {
        // Nothing asks for targets of another size any more: those of twice the size can hold more than 1 GB.
        gHeads[head] = HeadState();
        scfa::gal::RenderScalePass::Instance().ReleaseTargets(static_cast<std::uint32_t>(head));
      }
      if (!adaptive) {
        return drawnWhole();
      }
      if (scfa::gal::DrawsAtWindowSize(REN_DynamicRenderScale(ceiling, windowWidth, windowHeight))) {
        return false; // the whole world, as fast and as sharp as without Adaptive
      }
    }

    scfa::gal::RenderScalePass& pass = scfa::gal::RenderScalePass::Instance();
#if SCFA_PLATFORM_ANDROID // ren_RenderScaleFast, over light post settings only (CanUseFastScale)
    // Not for a larger world: one bilinear sample would leave out most of its pixels.
    frame.fast = ceiling <= 1.0f &&
      scfa::gal::CanUseFastScale(ren_RenderScaleFast, ren_Taa, ren_Fxaa, ren_Sharpen, ren_RenderScaleSharpness) &&
      pass.PrepareFastScale(*galDevice);
#endif
    if (!pass.Prepare(
          *galDevice,
          static_cast<std::uint32_t>(head),
          static_cast<std::uint32_t>(windowWidth),
          static_cast<std::uint32_t>(windowHeight),
          ceiling
        )) {
      return drawnWhole();
    }
    HeadState& state = gHeads[head];
    const int width = static_cast<int>(pass.Width());
    const int height = static_cast<int>(pass.Height());

    // Engine wrappers around the pass's targets (the same kind of wrapper CD3DDevice::InitContext makes for the back
    // buffer).
    if (state.galColor != pass.Color() || state.galDepth != pass.Depth() || !state.colorLock || !state.depthLock) {
      state.galColor = pass.Color();
      state.galDepth = pass.Depth();
      state.colorLock.reset(new CD3DRenderTarget(&device, state.galColor));
      state.depthLock.reset(new CD3DDepthStencil(&device, state.galDepth));
    }
    // The viewport's own frame-sized targets (terrain normals / frame copy for refraction, reflection, and their depth)
    // follow the same size, so the shaders' viewport scale and offset (view rectangle over target size) stay what they
    // were.
    if (!state.primary || !state.secondary || !state.viewportDepth || state.width != width || state.height != height) {
      ID3DDeviceResources* const resources = device.GetResources();
      state.primary.reset();
      state.secondary.reset();
      state.viewportDepth.reset();
      resources->CreateRenderTarget(state.primary, width, height, kColorFormat);
      resources->CreateRenderTarget(state.secondary, width, height, kColorFormat);
      resources->CreateDepthStencil(state.viewportDepth, width, height, kDepthFormat);
      state.width = width;
      state.height = height;
      if (!state.primary || !state.secondary || !state.viewportDepth) {
        scfa::Warnf(
          "Render scale: the %dx%d helper targets could not be created; the world is drawn at full size", width, height
        );
        state = HeadState();
        return drawnWhole();
      }
    }

#if SCFA_PLATFORM_ANDROID // Which passes run, in the log at each change: the option, another setting or a fallback
    static int lastFast = -1;
    if (lastFast != static_cast<int>(frame.fast)) {
      lastFast = static_cast<int>(frame.fast);
      scfa::Logf(
        "Render scale: %s, world %dx%d, screen %dx%d",
        frame.fast ? "one pass (Fast enlarging)" : "the usual passes",
        width,
        height,
        windowWidth,
        windowHeight
      );
    }
#endif
    // While Adaptive holds a frame rate the world may be drawn smaller than that: into the top-left part of the same
    // targets, as each view of a split screen has its part, so a changed share makes no new targets. Under a ceiling
    // above 1 the share stays at 1 or more; a card too slow for that gets a ceiling of 1 (REN_MayDrawLargerWorld).
    frame.active = true;
    frame.factor = REN_DynamicRenderScale(ceiling, windowWidth, windowHeight);
    frame.head = head;
    frame.width = width;
    frame.height = height;
    frame.windowWidth = windowWidth;
    frame.windowHeight = windowHeight;
    REN_ResumeScaledWorld(frame, device, primary, secondary, viewportDepth);

    // The scaled targets start every frame cleared (the native back buffer was cleared by the caller before the frames
    // were drawn).
    device.SetRenderTarget2(head, true, 0, 1.0f, 0);
    HdrRenderer::Get().NoteHeadCleared(head);
    return true;
  }

  void REN_ResumeScaledWorld(
    ScaledWorldFrame& frame,
    CD3DDevice& device,
    std::shared_ptr<CD3DRenderTarget>& primary,
    std::shared_ptr<CD3DRenderTarget>& secondary,
    std::shared_ptr<CD3DDepthStencil>& viewportDepth
  )
  {
    if (!frame.active || frame.swapped) {
      return;
    }
    HeadState& state = gHeads[frame.head];
    frame.savedHeadColor = device.mRenderTargetLocks[frame.head];
    frame.savedHeadDepth = device.mDepthStencilLocks[frame.head];
    frame.savedPrimary = primary;
    frame.savedSecondary = secondary;
    frame.savedViewportDepth = viewportDepth;

    device.mRenderTargetLocks[frame.head] = state.colorLock;
    device.mDepthStencilLocks[frame.head] = state.depthLock;
    primary = state.primary;
    secondary = state.secondary;
    viewportDepth = state.viewportDepth;
    frame.swapped = true;
    gWorldDrawScale = frame.factor;
    // Bind the scaled head again; the first caller after a resume sets its own viewport.
    device.SetRenderTarget2(frame.head, false, 0, 1.0f, 0);
  }

  scfa::gal::RenderScaleRect REN_ScaledViewRect(
    ScaledWorldFrame& frame,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    const scfa::gal::RenderScaleRect window{x, y, width, height};
    for (const ScaledWorldFrame::View& view : frame.views) {
      if (view.dest.x == x && view.dest.y == y && view.dest.width == width && view.dest.height == height) {
        return view.source;
      }
    }
    ScaledWorldFrame::View view;
    view.dest = window;
    view.source = scfa::gal::RenderScaleSourceRect(
      window, frame.factor, static_cast<std::uint32_t>(frame.width), static_cast<std::uint32_t>(frame.height)
    );
    frame.views.push_back(view);
    return view.source;
  }

  void REN_EndScaledWorld(
    ScaledWorldFrame& frame,
    CD3DDevice& device,
    std::shared_ptr<CD3DRenderTarget>& primary,
    std::shared_ptr<CD3DRenderTarget>& secondary,
    std::shared_ptr<CD3DDepthStencil>& viewportDepth
  )
  {
    if (!frame.active || !frame.swapped) {
      return;
    }
    frame.swapped = false;
    gWorldDrawScale = 1.0f;
    device.mRenderTargetLocks[frame.head] = frame.savedHeadColor;
    device.mDepthStencilLocks[frame.head] = frame.savedHeadDepth;
    primary = frame.savedPrimary;
    secondary = frame.savedSecondary;
    viewportDepth = frame.savedViewportDepth;
    frame.savedHeadColor.reset();
    frame.savedHeadDepth.reset();
    frame.savedPrimary.reset();
    frame.savedSecondary.reset();
    frame.savedViewportDepth.reset();
    // Draw what comes next (the resolve, the cartographic view, the interface) into the native head again.
    device.SetRenderTarget2(frame.head, false, 0, 1.0f, 0);
  }

  void REN_ResolveScaledWorld(
    ScaledWorldFrame& frame,
    scfa::gal::Device& device,
    const float sharpness
  )
  {
    if (!frame.active) {
      return;
    }
    // The blur behind the interface's glass, while the world's own picture is all that is needed for it: once the
    // screen is begun, it is drawn to its end. Only where nothing else works on the whole screen in between (Fast
    // scaling), and for one view over all of it. The blur then has the world's colours from before the colour grade.
    if (frame.fast && frame.views.size() == 1U) {
      const ScaledWorldFrame::View& view = frame.views.front();
      const HeadState& state = gHeads[frame.head];
      const bool wholeHead = view.dest.x == 0 && view.dest.y == 0 && view.dest.width == frame.windowWidth &&
        view.dest.height == frame.windowHeight;
      if (wholeHead && view.source.x == 0 && view.source.y == 0 && state.colorLock) {
        REN_BlurUiBackdropAhead(
          frame.head, *state.colorLock, view.source.width, view.source.height, frame.width, frame.height
        );
      }
    }
    scfa::gal::RenderScalePass& pass = scfa::gal::RenderScalePass::Instance();
    for (const ScaledWorldFrame::View& view : frame.views) {
      (void)pass.Resolve(
        device,
        static_cast<std::uint32_t>(frame.head),
        view.source,
        view.dest,
        frame.fast ? ren_Sharpen : sharpness,
        frame.fast,
        REN_ColourGrade()
      );
      frame.resolved = view.source;
    }
    frame.views.clear();
  }

  ScaledWorldDepth REN_ResolvedWorldDepth(
    const ScaledWorldFrame& frame
  )
  {
    if (!frame.active || frame.resolved.width < 1 || frame.resolved.height < 1) {
      return {};
    }
    return {gHeads[frame.head].galDepth.get(), frame.resolved};
  }

  void REN_ReleaseRenderScale()
  {
    for (HeadState& state : gHeads) {
      state = HeadState();
    }
    gMemoryDevice = nullptr;
    scfa::gal::RenderScalePass::Instance().Release();
  }
} // namespace moho
