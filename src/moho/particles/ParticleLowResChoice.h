// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_ParticleLowResAhead): which particle buckets the two-resolution path of
// ParticleLowRes.h pays for. It is asked before the draws, so that every other bucket is gathered, merged with its
// neighbours and trimmed as on a view too small for that path.

#include <algorithm>
#include <cstdint>

namespace moho
{
  /**
   * What the estimate found: the large quads on the screen, as viewport pixel counts and rectangle.
   */
  struct LargeQuadStats
  {
    std::uint32_t count = 0U;
    float pixels = 0.0f; ///< their summed area (overdraw included), clipped to the screen
    float left = 1.0e30f;
    float top = 1.0e30f;
    float right = -1.0e30f;
    float bottom = -1.0e30f;
  };
} // namespace moho

namespace moho::particlelowres
{
  /**
   * What a bucket's large quads have to come to, and the viewport they are drawn in.
   */
  struct Price
  {
    float pixels = 0.0f;   ///< that they cover at the least, overdraw included; 0: any
    float overdraw = 0.0f; ///< how often they cover their rectangle at the least; 0: any
    float width = 0.0f;
    float height = 0.0f;
  };

  /**
   * False when so few particles can't cover enough even if each of them fills the view: nothing to estimate.
   */
  [[nodiscard]] constexpr bool CanPay(
    const std::uint64_t particles,
    const Price& price
  ) noexcept
  {
    return particles != 0U && static_cast<float>(particles) * price.width * price.height >= price.pixels;
  }

  /**
   * Whether large quads estimated as `stats` save more than the extra passes cost.
   */
  [[nodiscard]] constexpr bool Pays(
    const LargeQuadStats& stats,
    const Price& price
  ) noexcept
  {
    if (stats.count == 0U || stats.pixels < price.pixels) {
      return false;
    }
    if (price.overdraw <= 0.0f) {
      return true;
    }
    const float width = std::max(std::min(stats.right, price.width) - std::max(stats.left, 0.0f), 1.0f);
    const float height = std::max(std::min(stats.bottom, price.height) - std::max(stats.top, 0.0f), 1.0f);
    return stats.pixels >= price.overdraw * width * height;
  }
} // namespace moho::particlelowres
