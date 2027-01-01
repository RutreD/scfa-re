// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

#include "moho/render/ShadowStableFit.h"

namespace moho
{
  /**
   * Added in our engine implementation (`ren_ShadowCascades`): where one tile of the shadow atlas sits
   * and what part of the whole-view map it answers for. Pure maths, so
   * `tests/render/ShadowStableFitTests.cpp` can run it without a device.
   *
   * Every tile shares the whole-view map's light view and depth range; only the light-space box differs.
   * The effects compute the whole-view map's texture coordinate, u = (x - base.minX) / base width and
   * v = (base.maxY - y) / base height (the projection flips y), so a tile's own coordinate is a scale and
   * offset of it.
   */
  struct ShadowCascadeLookup
  {
    /**
     * The whole-view coordinates the tile answers for: min u, min v, max u, max v.
     */
    float box[4];
    /**
     * Into the atlas: atlas u = u * map[0] + map[2], atlas v = v * map[1] + map[3].
     */
    float map[4];
  };

  /**
   * The lookup for a tile drawn with light-space box `tile` into the square viewport at (`originX`, `originY`),
   * `content` texels across, of an atlas `atlas` texels across.
   */
  [[nodiscard]] inline ShadowCascadeLookup FitShadowCascadeLookup(
    const ShadowStableBox& base,
    const ShadowStableBox& tile,
    const float originX,
    const float originY,
    const float content,
    const float atlas,
    const float margin
  ) noexcept
  {
    const float baseWidth = base.maxX - base.minX;
    const float baseHeight = base.maxY - base.minY;
    const float tileWidth = tile.maxX - tile.minX;
    const float tileHeight = tile.maxY - tile.minY;

    ShadowCascadeLookup lookup{};
    const float marginU = margin * (tileWidth / content) / baseWidth;
    const float marginV = margin * (tileHeight / content) / baseHeight;
    lookup.box[0] = std::max(0.0f, (tile.minX - base.minX) / baseWidth + marginU);
    lookup.box[1] = std::max(0.0f, (base.maxY - tile.maxY) / baseHeight + marginV);
    lookup.box[2] = std::min(1.0f, (tile.maxX - base.minX) / baseWidth - marginU);
    lookup.box[3] = std::min(1.0f, (base.maxY - tile.minY) / baseHeight - marginV);

    lookup.map[0] = (baseWidth / tileWidth) * (content / atlas);
    lookup.map[1] = (baseHeight / tileHeight) * (content / atlas);
    lookup.map[2] = (originX + ((base.minX - tile.minX) / tileWidth) * content) / atlas;
    lookup.map[3] = (originY + ((tile.maxY - base.maxY) / tileHeight) * content) / atlas;
    return lookup;
  }

  /**
   * Added in our engine implementation (`ren_ShadowTileOnce`): the casters a tile may leave out, because every point
   * they can darken is looked up in a finer tile, which holds them too.
   */
  struct ShadowTileCovered
  {
    /**
     * How much larger than a mesh's sphere its shadow is taken to be. The sphere stands at the mesh's foot and is that
     * of its nearest model: a tree's flat model for far views reaches 3.05 radii from there, units up to 2.4.
     */
    static constexpr float kReach = 3.25f;
    static constexpr int kMost = 3;

    /**
     * World to light space: x = dot(axisX, position) + axisX[3], y the same way.
     */
    float axisX[4]{};
    float axisY[4]{};
    ShadowStableBox boxes[kMost]{};
    int count = 0;

    /**
     * Adds a finer tile's box to those the tile `drawn` leaves to it: the part of it that lookups use (`margin` texels
     * inside its edge), less what a lookup beside it still reads in `drawn` (`margin` of that tile's larger texels).
     */
    void Add(
      const ShadowStableBox& finer,
      const ShadowStableBox& drawn,
      const float content,
      const float margin
    ) noexcept
    {
      const float roomX = margin * ((finer.maxX - finer.minX) + (drawn.maxX - drawn.minX)) / content;
      const float roomY = margin * ((finer.maxY - finer.minY) + (drawn.maxY - drawn.minY)) / content;
      const ShadowStableBox own{finer.minX + roomX, finer.maxX - roomX, finer.minY + roomY, finer.maxY - roomY};
      if (count < kMost && own.minX < own.maxX && own.minY < own.maxY) {
        boxes[count++] = own;
      }
    }

    /**
     * Whether one finer tile holds all of the shadow of a sphere; never for a sphere that isn't a number.
     */
    [[nodiscard]] bool Holds(
      const float x,
      const float y,
      const float z,
      const float radius
    ) const noexcept
    {
      const float across = axisX[0] * x + axisX[1] * y + axisX[2] * z + axisX[3];
      const float down = axisY[0] * x + axisY[1] * y + axisY[2] * z + axisY[3];
      const float reach = radius * kReach;
      for (int index = 0; index < count; ++index) {
        const ShadowStableBox& box = boxes[index];
        if (
          across - reach >= box.minX && across + reach <= box.maxX && down - reach >= box.minY &&
          down + reach <= box.maxY
        ) {
          return true;
        }
      }
      return false;
    }
  };
} // namespace moho
