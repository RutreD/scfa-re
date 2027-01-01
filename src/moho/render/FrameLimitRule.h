// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

/**
 * Added in our engine implementation (issues #962, #1186): which frame rate limit a setting means on a display. Numbers
 * alone, so tests/render/FrameLimitTests.cpp holds it without a window.
 */
namespace moho::framelimit
{
  /**
   * The levels of ren_FpsLimit, which consoles and scripts hold, so a number keeps its meaning: 1 to 8 are fixed
   * limits, the next four parts of the display's rate, and 13 a fixed limit that came later.
   */
  inline constexpr std::array<float, 9> kLevelFps{0.0f, 30.0f, 60.0f, 90.0f, 120.0f, 144.0f, 165.0f, 200.0f, 240.0f};
  inline constexpr int kDisplayRate = 9; ///< 9: the whole rate, 10: a half, 11: a third, 12: a quarter
  inline constexpr int kQuarterOfDisplay = 12;
  inline constexpr int k100Fps = 13;
  inline constexpr int kUnlimited = -1; ///< no limit at all; 0 leaves the shortest frame to sc_FrameTimeClamp

  /**
   * The limit of a level on a display of `displayHz` (0: not known), in frames per second; 0 = none.
   */
  [[nodiscard]] inline float LimitOf(
    const int level,
    const double displayHz
  ) noexcept
  {
    if (level >= kDisplayRate && level <= kQuarterOfDisplay) {
      const int part = level - kDisplayRate + 1;
      return std::isfinite(displayHz) && displayHz > 0.0 ? static_cast<float>(displayHz / part) : 0.0f;
    }
    if (level == k100Fps) {
      return 100.0f;
    }
    return level > 0 && level < kDisplayRate ? kLevelFps[static_cast<std::size_t>(level)] : 0.0f;
  }

  /**
   * The fixed limit alone: a valid `maxFps`, else a level that is no part of the display's rate; 0 = none.
   */
  [[nodiscard]] inline float FixedLimitOf(
    const int level,
    const float maxFps
  ) noexcept
  {
    if (maxFps > 0.0f && std::isfinite(maxFps)) {
      return std::min(maxFps, 10000.0f);
    }
    return LimitOf(level, 0.0);
  }

  /**
   * The fixed limit to tell, or none while the phone saves power or a benchmark runs: neither tells a rate to keep.
   */
  [[nodiscard]] inline float FixedLimitOf(
    const int level,
    const float maxFps,
    const bool savesBattery,
    const bool benchmarkRuns
  ) noexcept
  {
    if (savesBattery || benchmarkRuns) {
      return 0.0f;
    }
    return FixedLimitOf(level, maxFps);
  }

  /**
   * The shortest frame in milliseconds.
   * @param limitFps The limit, 0 = none.
   * @param unlimited No limit was asked for, so the clamp does not count either.
   * @param vsync The renderer waits for the display. A limit at the display's own rate or above it would only fight
   * with that wait: the two clocks are never quite equal, and now and then a picture would come one refresh late.
   * @param clampMs sc_FrameTimeClamp.
   */
  [[nodiscard]] inline float ShortestFrameMs(
    const float limitFps,
    const bool unlimited,
    const bool vsync,
    const double displayHz,
    const float clampMs
  ) noexcept
  {
    const bool displayKnown = std::isfinite(displayHz) && displayHz > 0.0;
    const bool above = limitFps <= 0.0f || (displayKnown && static_cast<double>(limitFps) >= displayHz * 0.999);
    if (vsync && displayKnown && above) {
      // Nothing waits for the display while another window covers this one, so a floor stays, well below a refresh.
      return std::min(clampMs, static_cast<float>(750.0 / displayHz));
    }
    if (limitFps > 0.0f) {
      return 1000.0f / limitFps;
    }
    return unlimited && !vsync ? 0.0f : clampMs;
  }

  /**
   * The number behind "Display's rate" and its parts: " (165)", " (82.5)"; empty when the rate is not known.
   */
  [[nodiscard]] inline std::string RateText(
    const double displayHz,
    const int part
  )
  {
    if (!std::isfinite(displayHz) || displayHz <= 0.0 || part <= 0) {
      return {};
    }
    // Displays name 59.94 and 164.99 for 60 and 165, so the whole rate is the nearest number.
    const double rate = std::round(displayHz) / part;
    char text[32]{};
    std::snprintf(text, sizeof(text), " (%.4g)", rate);
    return text;
  }
} // namespace moho::framelimit
