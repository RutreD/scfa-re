// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/DynamicResolution.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/backends/common/DynamicResolution.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/Backdrop.h"
#include "moho/render/Benchmark.h"
#include "moho/render/DeviceClass.h"
#include "moho/render/FrameLimiter.h"
#include "moho/render/RenderFeatures.h"
#include "moho/render/TemporalAA.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/d3d/CD3DDevice.h"

namespace moho
{
  float ren_RenderScaleFps = 60.0f;
  float ren_RenderScaleFpsFloor = 0.0f;
  int ren_RenderScaleFpsStart = 1;
#if SCFA_PLATFORM_ANDROID // more pixels than a phone's graphics chip draws for long
  float ren_RenderScaleHighest = 0.0f;
#else
  float ren_RenderScaleHighest = 1.0f;
#endif

  namespace
  {
    TConVar<float> gTConVar_ren_RenderScaleFps(
      "ren_RenderScaleFps",
      "While ren_RenderScale is 0 (Adaptive), on Direct3D 12 and Vulkan: the frame rate to hold, but no more than the "
      "frame rate limit. While frames are late because of the graphics card the world is drawn at a smaller share of "
      "the view, down to ren_RenderScaleFpsFloor, and larger again when the card has time to spare; a frame the "
      "processor made late changes nothing. 0: nothing is held, the world has the view's size, or "
      "ren_RenderScaleHighest's where that is "
      "smaller. Default 60.",
      &ren_RenderScaleFps
    );
    TConVar<float> gTConVar_ren_RenderScaleFpsFloor(
      "ren_RenderScaleFpsFloor",
      "ren_RenderScaleFps: the smallest share of the picture the world is drawn at, 0.33 to 1. A larger floor keeps "
      "the "
      "picture sharper and gives up the frame rate sooner. 0 (default): what leaves 960x540 pixels, 0.5 on a window "
      "of 1920x1080, 0.375 on 2560x1440, and 0.33 on 3840x2160.",
      &ren_RenderScaleFpsFloor
    );
    TConVar<int> gTConVar_ren_RenderScaleFpsStart(
      "ren_RenderScaleFpsStart",
      "ren_RenderScaleFps: 1 (default) a game starts at the share the last one had 10 to 15 seconds after its start, "
      "with the same graphics card, window size and frame rate to hold; the profile keeps it. 0: every game starts at "
      "the largest share and comes down from there.",
      &ren_RenderScaleFpsStart
    );
    TConVar<float> gTConVar_ren_RenderScaleHighest(
      "ren_RenderScaleHighest",
      "While ren_RenderScale is 0 (Adaptive): the largest share of the view's width and height the world is drawn at, "
      "1 to 2. Above 1 it is drawn larger than the view only while the graphics card holds the frame rate limit at the "
      "full size, and never without a limit. 0: the share that leaves about 1.5 million pixels, the full size on a "
      "smaller view. Default 1, on Android 0.",
      &ren_RenderScaleHighest
    );

    void ApplyCommandLine()
    {
      static bool applied = false;
      if (applied) {
        return;
      }
      applied = true;
      fa::vector<fa::string> args;
      if (CFG_GetArgOption("/renderscalefps", 1U, &args) && !args.empty()) {
        const float value = static_cast<float>(std::atof(args[0].c_str()));
        if (value >= 0.0f && value <= 1000.0f) {
          ren_RenderScaleFps = value;
          if (!CFG_GetArgOption("/renderscale", 1U, nullptr)) {
            ren_RenderScale = 0.0f; // only Adaptive holds a frame rate
          }
        } else {
          scfa::Warnf(
            "/renderscalefps %s is not a frame rate (0 to 1000); it stays at %.0f", args[0].c_str(), ren_RenderScaleFps
          );
        }
      }
      if (CFG_GetArgOption("/renderscalehighest", 1U, &args) && !args.empty()) {
        const std::string value = args[0].c_str();
        const float percent = static_cast<float>(std::atof(value.c_str()));
        if (value == "auto") {
          ren_RenderScaleHighest = 0.0f;
        } else if (percent >= 100.0f && percent <= 200.0f) {
          ren_RenderScaleHighest = percent / 100.0f;
        } else {
          scfa::Warnf(
            "/renderscalehighest %s is not auto or 100 to 200; it stays at %.2f", value.c_str(), ren_RenderScaleHighest
          );
        }
      }
    }

    /**
     * Calls without a newly presented frame after which the device is taken to have stopped reporting (another
     * device took over, one that does not measure): a view asks once a frame, a few views a few times.
     */
    constexpr std::uint32_t kStaleCalls = 16U;

    scfa::gal::AdaptiveResolution gAdaptive;
    /**
     * The settings and the game that what it learned is about.
     */
    float gAdaptiveFps = 0.0f;
    float gAdaptiveHighest = 0.0f;
    const void* gAdaptiveMap = nullptr;
    int gAdaptiveTick = 0;
    bool gLarger = false; // for every display of a frame, as of its start: may its world be larger than the view
    bool gHolds = false;  // a share was asked for with a frame rate to hold
    std::uint32_t gLastFrame = 0U;
    std::uint32_t gCallsSinceFrame = 0U;
    float gShare = 1.0f;
    float gCeiling = 1.0f; // of the display that gShare was chosen for, the first one that asked in this frame

    // The shares since the last report.
    struct Shares
    {
      double sum = 0.0;
      std::uint32_t frames = 0U;
      float lowest = scfa::gal::DynamicResolution::kLargestShare;
      float highest = 0.0f;
    };
    Shares gShares;

    /**
     * What a game starts with, kept in the profile for the last card, window size and frame rate.
     */
    constexpr const char* kStartPicturePreference = "scfa_adaptive_start.picture";
    constexpr const char* kStartSharePreference = "scfa_adaptive_start.share";
    constexpr int kStartTicks = 300; // a game that is further along when it comes into view is no start
    scfa::gal::StartShare gStart;
    std::string gStartPicture; // what gStart learns for
    int gStartWidth = 0;       // the window it began in
    int gStartHeight = 0;

    /**
     * The card and its API, the window's size and the frame rate, by which a start is told from another one.
     */
    [[nodiscard]] std::string StartPicture(
      const int windowWidth,
      const int windowHeight,
      const float targetFps
    )
    {
      scfa::gal::DeviceRuntimeInfo info;
      scfa::gal::Device* const device = scfa::gal::Device::IsReady() ? scfa::gal::Device::GetInstance() : nullptr;
      if (device == nullptr || !device->GetRuntimeInfo(info)) {
        return {};
      }
      char text[64];
      std::snprintf(text, sizeof(text), ", %dx%d, %.0f fps", windowWidth, windowHeight, targetFps);
      return std::string(info.adapter.c_str()) + ", " + info.api.c_str() + text;
    }

    /**
     * Adaptive starts anew: at what the last game's start came to where that is known, else at the ceiling.
     */
    void Restart(
      const int tick,
      const int windowWidth,
      const int windowHeight,
      const float targetFps
    )
    {
      gAdaptive.Reset();
      // The battle behind the menu is drawn smaller and slower than a game: nothing to learn from.
      const bool start = ren_RenderScaleFpsStart != 0 && tick < kStartTicks && !REN_BackdropActive();
      gStart.Stop();
      gStartPicture = start ? StartPicture(windowWidth, windowHeight, targetFps) : std::string();
      IUserPrefs* const prefs = gStartPicture.empty() ? nullptr : USER_GetPreferences();
      if (prefs == nullptr) {
        return;
      }
      gStartWidth = windowWidth;
      gStartHeight = windowHeight;
      const bool known = prefs->GetString(kStartPicturePreference, "") == gStartPicture.c_str();
      const float share = known ? prefs->GetNumber(kStartSharePreference, 0.0f) : 0.0f;
      const bool below = share > 0.1f && share < 1.0f;
      gStart.Begin(below ? share : 0.0f);
      if (below) {
        gAdaptive.StartAt(share);
        scfa::Logf("Adaptive 3D resolution: starts at %.0f %%, as the last game did", 100.0f * share);
      }
    }

    /**
     * The start has come to rest: the next save of the preferences writes the share for the next one, 0 the ceiling.
     */
    void KeepStart(
      const float share
    )
    {
      IUserPrefs* const prefs = gStartPicture.empty() ? nullptr : USER_GetPreferences();
      if (prefs != nullptr) {
        prefs->SetString(kStartPicturePreference, gStartPicture.c_str());
        prefs->SetNumber(kStartSharePreference, share);
      }
    }
  } // namespace

  float REN_RenderShareInUse() noexcept
  {
    return gShare;
  }

  namespace
  {
    /**
     * The frame rate that Adaptive holds now; 0: none.
     */
    [[nodiscard]] float HeldFps()
    {
      ApplyCommandLine();
      if (ren_RenderScale != 0.0f || scfa::gal::gFramePacing.gpuWaitMs < 0.0f || REN_BenchmarkRuns()) {
        return 0.0f;
      }
      return scfa::gal::DynamicResolutionTargetFps(ren_RenderScaleFps, FrameLimitFps());
    }

    void Forget(
      const float share
    ) noexcept
    {
      gHolds = false;
      gAdaptive.Reset();
      gStart.Stop();
      gShare = share;
      gCeiling = share;
    }
  } // namespace

  float REN_RenderScaleSetting()
  {
    ApplyCommandLine();
    if (ren_RenderScale != 0.0f || !(ren_RenderScaleHighest >= 1.0f)) {
      return ren_RenderScale;
    }
    if (scfa::gal::gFramePacing.gpuWaitMs < 0.0f) {
      // Before the first frame, and on a device that does not measure, nothing says whether the card can draw it all:
      // the size its class starts on then, about 1.5 million pixels for a weak one, else Default's.
      return render::CurrentDeviceClass() <= render::DeviceClass::Low ? 0.0f : -1.0f;
    }
    return std::min(ren_RenderScaleHighest, scfa::gal::DynamicResolution::kLargestShare);
  }

  bool REN_MayDrawLargerWorld() noexcept
  {
    if (ren_RenderScale != 0.0f) {
      return true;
    }
    if (scfa::gal::gFramePacing.frame != gLastFrame || !gHolds) {
      gLarger = gAdaptive.Larger();
    }
    return gLarger;
  }

  bool REN_AdaptiveHoldsRate()
  {
    return HeldFps() > 0.0f;
  }

  void REN_NoteWholeWorld() noexcept
  {
    // Another display asked for a share, in this frame or the last one: what was measured is about that.
    if (gHolds && scfa::gal::gFramePacing.frame - gLastFrame <= 1U) {
      return;
    }
    Forget(1.0f);
  }

  float REN_DynamicRenderScale(
    const float ceiling,
    const int windowWidth,
    const int windowHeight
  )
  {
    const scfa::gal::FramePacing& pacing = scfa::gal::gFramePacing;
    const float targetFps = HeldFps();
    if (!(targetFps > 0.0f)) {
      Forget(ceiling);
      return ceiling;
    }
    // The smallest share is one of the picture chosen for the window, as RenderScaleWithin's is.
    const float picture = REN_PictureShare(windowWidth, windowHeight).ofWindow;
    const float floor =
      picture *
      scfa::gal::DynamicResolutionFloorFor(
        ren_RenderScaleFpsFloor, picture * static_cast<float>(windowWidth), picture * static_cast<float>(windowHeight)
      );
    // One decision for each presented frame, however many times a frame asks.
    if (pacing.frame != gLastFrame) {
      gLastFrame = pacing.frame;
      gCallsSinceFrame = 0U;
      const void* const map = REN_GetTerrainRes();
      const int tick = REN_GetGameTick();
      if (
        targetFps != gAdaptiveFps || ren_RenderScaleHighest != gAdaptiveHighest || map != gAdaptiveMap ||
        tick < gAdaptiveTick
      ) {
        gAdaptiveFps = targetFps;
        gAdaptiveHighest = ren_RenderScaleHighest;
        gAdaptiveMap = map;
        Restart(tick, windowWidth, windowHeight, targetFps);
      }
      gAdaptiveTick = tick;
      gHolds = true;
      scfa::gal::AdaptiveResolution::Settings settings;
      settings.targetFps = targetFps;
      settings.limitFps = FrameLimitFps();
      settings.floor = floor;
      settings.ceiling = ceiling;
      settings.highest =
        TemporalAA::Get().TakesNoLargerWorld() ? std::min(ren_RenderScaleHighest, 1.0f) : ren_RenderScaleHighest;
      gShare = gAdaptive.Frame(settings, pacing.frameMs, pacing.gpuWaitMs);
      gCeiling = ceiling;
      if (windowWidth != gStartWidth || windowHeight != gStartHeight) {
        gStart.Stop(); // what is learned is about the window it began in
      }
      if (const std::optional<float> learned = gStart.Frame(std::min(gShare, 1.0f), pacing.frameMs)) {
        KeepStart(*learned);
      }
      SCFA_PROFILE_COUNT("ren.renderscale.percent", gShare * 100.0f + 0.5f);
      if (!REN_BackdropActive()) { // the log is about the games played
        gShares.sum += gShare;
        ++gShares.frames;
        gShares.lowest = std::min(gShares.lowest, gShare);
        gShares.highest = std::max(gShares.highest, gShare);
      }
    } else if (++gCallsSinceFrame > kStaleCalls) {
      gCallsSinceFrame = kStaleCalls;
      Forget(ceiling);
      return ceiling;
    }
    return scfa::gal::DynamicResolutionShareFor(gShare, gCeiling, ceiling, floor);
  }

  std::string REN_DynamicRenderScaleReport()
  {
    const Shares shares = std::exchange(gShares, Shares{});
    if (shares.frames == 0U) {
      return {};
    }
    char text[80];
    std::snprintf(
      text,
      sizeof(text),
      "; render resolution %.0f %% on average, %.0f to %.0f",
      100.0 * shares.sum / shares.frames,
      100.0f * shares.lowest,
      100.0f * shares.highest
    );
    return text;
  }
} // namespace moho
