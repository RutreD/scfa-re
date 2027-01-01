// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <limits>
#include <string_view>

/**
 * Which trees stay in view past the distance their blueprint gives (ren_FarTrees). No graphics types, for the tests.
 */
namespace moho::fartrees
{
  /**
   * A tree this many times wider on screen than the narrowest that is drawn is always drawn; narrower ones go one
   * after another.
   */
  inline constexpr float kBand = 3.0f;

  /**
   * Where a tree stands, for the choice of a frame.
   */
  struct Place
  {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float radius = 0.0f;
    float turn = 0.0f; ///< from `Turn`: how early in the band this tree goes
  };

  /**
   * The box around the places of a model's trees.
   */
  struct Around
  {
    static constexpr float kNone = std::numeric_limits<float>::max();
    float least[3] = {kNone, kNone, kNone};
    float most[3] = {-kNone, -kNone, -kNone};

    void Take(
      const Place& place
    ) noexcept
    {
      const float at[3] = {place.x, place.y, place.z};
      for (int axis = 0; axis < 3; ++axis) {
        least[axis] = std::min(least[axis], at[axis]);
        most[axis] = std::max(most[axis], at[axis]);
      }
    }

    /**
     * The largest distance of any place in it: `x`, `y`, `z` and `w` are the plane that distances are measured from.
     */
    [[nodiscard]] float Farthest(
      const float x,
      const float y,
      const float z,
      const float w
    ) const noexcept
    {
      return std::max(least[0] * x, most[0] * x) + std::max(least[1] * y, most[1] * y) +
        std::max(least[2] * z, most[2] * z) + w;
    }
  };

  /**
   * Whether a model is a tree's: by the folder, which the game's and the maps' own trees share.
   */
  [[nodiscard]] bool IsTreeModel(std::string_view blueprintId) noexcept;

  /**
   * A tree's number from 0 to below 1, from its place alone, so that it leaves and comes back at the same zoom.
   */
  [[nodiscard]] float Turn(float x, float z) noexcept;

  /**
   * Whether a tree `pixels` wide on screen is drawn when the narrowest has `least` pixels.
   */
  [[nodiscard]] constexpr bool WideEnough(
    const float pixels,
    const float turn,
    const float least
  ) noexcept
  {
    return pixels >= least * (1.0f + turn * (kBand - 1.0f));
  }
} // namespace moho::fartrees
