// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/1190
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace platform::window
{
  /**
   * @brief How many pictures a second a display really shows.
   *
   * What the screen itself says always wins. The rate of its mode is only a name in the system's list of modes, and
   * stands in where the screen says nothing.
   * @see https://github.com/Draiget/scfa-re/blob/master/docs/graphics/REFRESH_RATE.md
   * @param shortestInterval Seconds between two pictures as the screen has them, 0 where it does not say.
   * @param modeHz The rate that the display's mode names, 0 where it names none.
   */
  [[nodiscard]] inline double ShownRate(
    const double shortestInterval,
    const double modeHz
  )
  {
    return std::isfinite(shortestInterval) && shortestInterval > 0.0 ? 1.0 / shortestInterval : std::max(0.0, modeHz);
  }

  /**
   * @brief A rate as a graphics device takes it: 59.94 is 60 there. 0 leaves the rate to the system.
   */
  [[nodiscard]] inline std::uint32_t WholeHz(
    const double rate
  )
  {
    return static_cast<std::uint32_t>(std::lround(std::max(0.0, rate)));
  }
} // namespace platform::window
