// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/FrameLimiter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "moho/app/CScApp.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/Backdrop.h"
#include "moho/render/Benchmark.h"
#include "moho/render/FrameLimitRule.h"
#include "moho/render/RenderFeatures.h"
#include "platform/Power.h"

namespace moho
{
  int ren_FpsLimit = 0;
  float ren_MaxFps = 0.0f;

  namespace
  {
    /**
     * The most in a phone's game mode "battery saver".
     */
    constexpr float kBatterySaverFps = 30.0f;

    TConVar<int> gTConVar_ren_FpsLimit(
      "ren_FpsLimit",
      "Frame rate limit, as Options > Video sets it. 9 = the rate of the display the window is on, 10 = half of it, 11 "
      "= "
      "a third, 12 = a quarter; 1 = 30, 2 = 60, 3 = 90, 4 = 120, 5 = 144, 6 = 165, 7 = 200, 8 = 240, 13 = 100 frames "
      "per second; "
      "-1 = no limit; 0 = sc_FrameTimeClamp alone. See ren_MaxFps for an exact value.",
      &ren_FpsLimit
    );

    TConVar<float> gTConVar_ren_MaxFps(
      "ren_MaxFps",
      "Frame rate limit in frames per second, any value (above 0 it wins over ren_FpsLimit); 0 = use ren_FpsLimit. "
      "Also /maxfps N on the command "
      "line.",
      &ren_MaxFps
    );

    template <int Part>
    std::string RateOf()
    {
      return framelimit::RateText(APP_DisplayRate(), Part);
    }

    /**
     * The Options > Video entry (render features registry). Pure CPU pacing, so every API supports it; applies at once.
     */
    const bool gRegisteredFeature = [] {
      using render::Api;
      render::Feature feature;
      feature.key = "fps_limit";
      feature.after = "soft_particles";
      feature.title = "Frame rate limit";
      feature.quantity = render::Quantity::FrameRate;
      feature.tip =
        "The most frames per second the game draws. Display's rate follows the display the window is on; Half, Third "
        "and "
        "Quarter are parts of it, which keep the frames evenly spaced and save power, heat and fan noise. Unlimited "
        "draws as many as the graphics card can; with Vertical Sync on the display still sets the pace. Render only, "
        "never affects the game. Takes effect at once.";
      feature.console = "ren_FpsLimit";
      feature.states = {
        {"Display's rate", "display", "9", &RateOf<1>},
        {"Half", "half", "10", &RateOf<2>},
        {"Third", "third", "11", &RateOf<3>},
        {"Quarter", "quarter", "12", &RateOf<4>},
        {"30 fps", "fps30", "1"},
        {"60 fps", "fps60", "2"},
        {"90 fps", "fps90", "3"},
        {"100 fps", "fps100", "13"},
        {"120 fps", "fps120", "4"},
        {"144 fps", "fps144", "5"},
        {"165 fps", "fps165", "6"},
        {"200 fps", "fps200", "7"},
        {"240 fps", "fps240", "8"},
        {"Unlimited", "off", "-1"}
      };
      feature.defaultLevel = 0;
      feature.needsRestart = false;
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      feature.apis[static_cast<int>(Api::D3D11)].supported = true;
      feature.apis[static_cast<int>(Api::D3D12)].supported = true;
      feature.apis[static_cast<int>(Api::Vulkan)].supported = true;
      feature.apply = [](const int level) {
        const render::Feature* const entry = render::FindFeature("fps_limit");
        ren_FpsLimit = std::atoi(entry->states[static_cast<std::size_t>(level)].value.c_str());
      };
      render::RegisterFeature(feature);
      return true;
    }();

    void ApplyCommandLine()
    {
      static bool applied = false;
      if (applied) {
        return;
      }
      applied = true;
      fa::vector<fa::string> args;
      if (!CFG_GetArgOption("/maxfps", 1U, &args) || args.empty()) {
        return;
      }
      char* end = nullptr;
      const double value = std::strtod(args[0].c_str(), &end);
      if (end == args[0].c_str() || !std::isfinite(value) || value < 0.0) {
        scfa::Warnf(
          "/maxfps %s is not a number of frames per second; the frame rate limit stays as it was", args[0].c_str()
        );
        return;
      }
      ren_MaxFps = static_cast<float>(value);
    }
  } // namespace

  float FrameLimitFps()
  {
    return FrameLimitFps(APP_DisplayRate());
  }

  float FrameLimitFps(
    const double displayHz
  )
  {
    ApplyCommandLine();
    if (REN_BenchmarkRuns()) {
      return 0.0f;
    }
    float limit = 0.0f;
    if (ren_MaxFps > 0.0f && std::isfinite(ren_MaxFps)) {
      limit = framelimit::FixedLimitOf(ren_FpsLimit, ren_MaxFps);
    } else {
      limit = framelimit::LimitOf(ren_FpsLimit, displayHz);
    }
    // The player told the phone to save its battery in this game: over any setting here.
    if (platform::power::SavesBattery()) {
      limit = limit > 0.0f ? std::min(limit, kBatterySaverFps) : kBatterySaverFps;
    }
    // The launcher over its battle (ren_Backdrop): fewer frames of a picture nobody plays.
    return REN_BackdropFrameLimit(limit);
  }

  float FixedFrameLimitFps()
  {
    ApplyCommandLine();
    return framelimit::FixedLimitOf(ren_FpsLimit, ren_MaxFps, platform::power::SavesBattery(), REN_BenchmarkRuns());
  }

  float FrameLimiterShortestFrameMs()
  {
    const double displayHz = APP_DisplayRate();
    const scfa::gal::DeviceContext* const context =
      scfa::gal::Device::IsReady() ? scfa::gal::Device::GetInstance()->GetDeviceContext() : nullptr;
    return framelimit::ShortestFrameMs(
      FrameLimitFps(displayHz),
      ren_FpsLimit == framelimit::kUnlimited || REN_BenchmarkRuns(),
      context != nullptr && context->mVSync,
      displayHz,
      sc_FrameTimeClamp
    );
  }
} // namespace moho
