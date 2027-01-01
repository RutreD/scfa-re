// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace moho::water
{
  /**
   * The room something takes: a ball round (x, y, z).
   */
  struct Reach
  {
    float x;
    float y;
    float z;
    float radius;

    [[nodiscard]] bool IsKnown() const
    {
      return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(radius);
    }
  };

  /**
   * The ball round a box.
   */
  [[nodiscard]] inline Reach ReachOfBox(
    const float minX,
    const float minY,
    const float minZ,
    const float maxX,
    const float maxY,
    const float maxZ
  )
  {
    return {
      0.5f * (minX + maxX),
      0.5f * (minY + maxY),
      0.5f * (minZ + maxZ),
      0.5f * std::hypot(maxX - minX, maxY - minY, maxZ - minZ)
    };
  }

  /**
   * Whether something of `radius` round (x, y, z) can reach below a surface of water. Looked up at 5x5 to 13x13 points
   * of its square, 3 units apart up to a radius of 18: ground(x, z) the height there, level(x, z) that of its water.
   * Yes when in doubt, as with a ship at the surface; a building ashore whose sphere only dips below the sea's level
   * into the ground does not count.
   */
  template <class Ground, class Level>
  [[nodiscard]] bool ReachesUnderWater(
    const float x,
    const float y,
    const float z,
    const float radius,
    const Ground& ground,
    const Level& level
  )
  {
    const int steps = std::clamp(static_cast<int>(std::ceil(radius / 3.0f)), 2, 6);
    const float apart = radius / static_cast<float>(steps);
    for (int i = -steps; i <= steps; ++i) {
      for (int k = -steps; k <= steps; ++k) {
        const float px = x + apart * static_cast<float>(i);
        const float pz = z + apart * static_cast<float>(k);
        if (std::max(ground(px, pz), y - radius) < level(px, pz)) {
          return true;
        }
      }
    }
    return false;
  }
} // namespace moho::water
