// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation: the lowest ground of every 64 by 64 units of the map, to tell without the
   * graphics card whether a view can hold any water. A view of dry land then skips the passes that draw on water.
   */
  class LowGround
  {
  public:
    /**
     * Reads `width` by `height` samples of the heightfield, one per unit, in 1/128 units.
     */
    void Build(const std::uint16_t* samples, std::int32_t width, std::int32_t height);

    /**
     * Whether ground below `level` may lie in the view from `eye` whose four corners look along `corners`. True when
     * it cannot be told: before `Build`, or when a corner looks at the sky or the eye is under the water.
     */
    [[nodiscard]] bool MayShowBelow(
      float level,
      const std::array<float, 3>& eye,
      const std::array<std::array<float, 3>, 4>& corners
    ) const;

  private:
    std::vector<std::uint16_t> mLowest; // per block, row by row
    std::int32_t mAcross = 0;
    std::int32_t mDown = 0;
  };
} // namespace moho
