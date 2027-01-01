// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace moho::water
{
  /**
   * Divide the moving window into 8 x 8 squares. Each square needs one bit per 256 sources, so two squares
   * fit in each word. A hit only means SimCS has to run its usual exact test. Never clip an individual disc here.
   */
  struct WaterSourceMask
  {
    std::uint32_t words[32]{};

    void Add(
      std::uint32_t index,
      float x,
      float z,
      float radius
    )
    {
      // Positions relative to the window, in world units. Round out to include the whole disc, also on a seam.
      const auto square = [](float position) {
        return static_cast<int>(std::clamp(position * (1.0f / 64.0f), 0.0f, 7.0f));
      };
      const int left = square(x - radius);
      const int right = square(x + radius);
      const int top = square(z - radius);
      const int bottom = square(z + radius);
      const std::uint32_t bit = 1U << (index / 256U);
      for (int j = top; j <= bottom; ++j) {
        for (int i = left; i <= right; ++i) {
          words[j * 4 + i / 2] |= bit << ((i & 1) * 16);
        }
      }
    }
  };
} // namespace moho::water
