// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

/**
 * Added in our engine implementation: what the performance panel (PerformanceReading.h) and the benchmark
 * (FrameTimes.h) call the slowest frames and the thing that holds the frame rate back. Numbers alone.
 */
namespace moho::framerate
{
  /**
   * What keeps the frame rate from being higher.
   */
  enum class Limit : std::uint8_t
  {
    Unknown,
    FrameLimit, ///< the frame rate limit
    Display,    ///< vertical sync
    Gpu,        ///< the graphics card
    Cpu,        ///< the frame thread of the game
  };

  /**
   * The frame rate that 99 % of `frames` reach: 1000 / the 99th percentile of their times (nearest rank).
   * Empty below 100 frames, where 1 % is less than one frame.
   */
  [[nodiscard]] inline std::optional<double> OnePercentLow(
    std::vector<float> frameMs
  )
  {
    constexpr std::size_t kFewest = 100;
    if (frameMs.size() < kFewest) {
      return std::nullopt;
    }
    const std::size_t rank = (frameMs.size() * 99 + 99) / 100 - 1;
    const auto slow = frameMs.begin() + static_cast<std::ptrdiff_t>(rank);
    std::nth_element(frameMs.begin(), slow, frameMs.end());
    return *slow > 0.0f ? std::optional<double>(1000.0 / static_cast<double>(*slow)) : std::nullopt;
  }

  /**
   * Less waiting than this is no limit but the ends of the work: the rule of the dynamic resolution, which asks the
   * same question (scfa/gal/backends/common/DynamicResolution.h).
   */
  [[nodiscard]] inline double NoticedWaitMs(
    const double frameMs
  ) noexcept
  {
    return std::max(0.5, 0.12 * frameMs);
  }

  /**
   * What held the frame thread for most of its waiting time.
   */
  [[nodiscard]] inline Limit LimitOf(
    const double frameMs,
    const double limitWaitMs,
    const double displayWaitMs,
    const double cardWaitMs
  ) noexcept
  {
    if (!(frameMs > 0.0)) {
      return Limit::Unknown;
    }
    const double most = std::max({limitWaitMs, displayWaitMs, cardWaitMs});
    if (most <= NoticedWaitMs(frameMs)) {
      return Limit::Cpu;
    }
    if (most == limitWaitMs) {
      return Limit::FrameLimit;
    }
    return most == cardWaitMs ? Limit::Gpu : Limit::Display;
  }
} // namespace moho::framerate
