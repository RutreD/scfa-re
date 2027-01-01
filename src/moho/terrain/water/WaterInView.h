// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace moho
{
  struct GeomCamera3;
  class STIMap;
} // namespace moho

namespace moho::water
{
  /**
   * The wide check (ren_WaterSkipUnseen 1): how far over the water ground still counts as wet, at least and as a share
   * of the distance to the map's far corner, and how far waves reach up, down and sideways.
   */
  inline constexpr float kWetMargin = 8.0f;
  inline constexpr float kWetMarginByDistance = 0.01f;
  inline constexpr float kWaveReach = 4.0f;
  /**
   * Cells along a side of the grid the surface is drawn with, and how far past the screen it goes.
   */
  inline constexpr int kSurfaceGridCells = 254;
  inline constexpr float kSurfaceGridMargin = 1.25f;

  /**
   * What of a view decides whether it can show water. Added in our engine implementation.
   */
  struct WaterSight
  {
    float level = 0.0f;         // of the water
    float wet = 0.0f;           // ground lower than this has water over it
    float eye[3] = {};          // of the camera
    float across[4] = {};       // the view's width at a point: x, y and z times the first three, plus the last
    float lift = 0.0f;          // how far waves lift the surface over the level, or pull it under
    float spread = 0.0f;        // how far past wet ground water can show, wherever it is
    float groundCell = 0.0f;    // how wide a cell of the drawn ground at the shore gets, as a share of the view's width
    float surfaceCell = 0.0f;   // the same of a cell of the drawn surface, seen straight on; 0 for a flat surface
    int smallest = 1;           // the smallest tile looked at, 2^smallest units across
    float smallestShare = 0.0f; // or larger, this share of the view's width

    /**
     * The widest the view gets at the water's level in a tile.
     */
    [[nodiscard]] float WidestIn(
      const float minX,
      const float minZ,
      const float maxX,
      const float maxZ
    ) const
    {
      const float widest = across[3] + across[1] * level + std::max(across[0] * minX, across[0] * maxX) +
        std::max(across[2] * minZ, across[2] * maxZ);
      return std::max(widest, 0.0f);
    }

    /**
     * How far past a tile its water can show: ground and surface are drawn in cells, which end on either side of it.
     */
    [[nodiscard]] float SpreadOf(
      const float minX,
      const float minZ,
      const float maxX,
      const float maxZ
    ) const
    {
      const float widest = WidestIn(minX, minZ, maxX, maxZ);
      const float around = spread + groundCell * widest;
      const float cell = surfaceCell * widest;
      if (cell <= 0.0f) {
        return around;
      }
      // A step down the screen goes further over the water the flatter it is seen, and past the horizon in the end.
      const float share = cell / std::max(eye[1] - level, 0.01f);
      if (share >= 0.5f) {
        return 1.0e6f;
      }
      const float away = std::hypot(
        std::max(std::fabs(eye[0] - minX), std::fabs(eye[0] - maxX)),
        eye[1] - level,
        std::max(std::fabs(eye[2] - minZ), std::fabs(eye[2] - maxZ))
      );
      return around + cell + away * share / (1.0f - share);
    }
  };

  /**
   * Whether a view can show water, looked for in the tiles of a map from the widest (`tier`) down: lowest(tier, x, z)
   * is the lowest ground of a tile, seen(min x, y, z, max x, y, z) whether the view reaches a box. Yes when in doubt.
   */
  template <class Lowest, class Seen>
  [[nodiscard]] bool AnyWaterSeen(
    const WaterSight& sight,
    const Lowest& lowest,
    const Seen& seen,
    const int width,
    const int height,
    const int tier,
    const int x = 0,
    const int z = 0
  )
  {
    const int fromX = x << tier;
    const int fromZ = z << tier;
    if (fromX >= width || fromZ >= height || lowest(tier, x, z) >= sight.wet) {
      return false;
    }
    const auto side = static_cast<float>(1 << tier);
    const auto minX = static_cast<float>(fromX);
    const auto minZ = static_cast<float>(fromZ);
    const float past = sight.SpreadOf(minX, minZ, minX + side, minZ + side);
    if (!seen(
          minX - past,
          sight.level - sight.lift,
          minZ - past,
          minX + side + past,
          sight.level + sight.lift,
          minZ + side + past
        )) {
      return false;
    }
    if (tier <= sight.smallest || side <= sight.smallestShare * sight.WidestIn(minX, minZ, minX + side, minZ + side)) {
      return true;
    }
    for (int child = 0; child < 4; ++child) {
      if (AnyWaterSeen(sight, lowest, seen, width, height, tier - 1, 2 * x + (child & 1), 2 * z + (child >> 1))) {
        return true;
      }
    }
    return false;
  }

  /**
   * Whether `camera` can show the water of `map` (`ren_WaterSkipUnseen`); always with water bodies or in the editor.
   */
  [[nodiscard]] bool WaterInView(const GeomCamera3& camera, const STIMap* map);
} // namespace moho::water
