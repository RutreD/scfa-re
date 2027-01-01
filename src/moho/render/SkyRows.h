// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_SkySimRows): which rows of a view the computed sky and its clouds can show
// in. The sky's shader gives black to a direction that points further down than kSkyDark of its length, and the clouds'
// march gives nothing to one that points down at all, so the rows under those need neither. A row counts as dark only
// when every direction from it to the view's bottom is: the directions that point down by at least a share of their
// length form a convex cone, and those of a rectangle of the view lie between its corners', so its four corners tell.

#include <algorithm>
#include <cmath>

namespace moho
{
  /**
   * The sky is black below this slope: SkyPS's `saturate(1 + dir.y / 0.05)`.
   */
  inline constexpr float kSkyDark = 0.05f;

  /**
   * Whether every direction seen in the rows from `first` to the bottom of a view of `height` rows points down by more
   * than `drop` of its length. `inverse` is the eye-relative inverse view-projection, row by row.
   */
  [[nodiscard]] inline bool RowsLookDown(
    const float* const inverse,
    const int height,
    const int first,
    const float drop
  ) noexcept
  {
    // what the shader's arithmetic may differ from this one's
    constexpr float kMargin = 1.0e-4f;
    const float top = 1.0f - 2.0f * static_cast<float>(first) / static_cast<float>(height);
    float side = 0.0f;
    for (const float x : {-1.0f, 1.0f}) {
      for (const float y : {top, -1.0f}) {
        const auto column = [&](const int c) {
          return x * inverse[c] + y * inverse[4 + c] + 0.5f * inverse[8 + c] + inverse[12 + c];
        };
        const float w = column(3);
        side = side == 0.0f ? w : side;
        if (!(w * side > 0.0f)) {
          return false; // corners on both sides of the eye: the ones between them are not
        }
        const float direction[3] = {column(0) / w, column(1) / w, column(2) / w};
        const float length =
          std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
        if (!(direction[1] < -(drop + kMargin) * length)) {
          return false;
        }
      }
    }
    return true;
  }

  /**
   * How many rows from the top hold a direction that does not point down by more than `drop` of its length.
   */
  [[nodiscard]] inline int RowsAbove(
    const float* const inverse,
    const int height,
    const float drop
  ) noexcept
  {
    int low = 0;
    int high = height;
    while (low < high) {
      const int middle = (low + high) / 2;
      if (RowsLookDown(inverse, height, middle, drop)) {
        high = middle;
      } else {
        low = middle + 1;
      }
    }
    return low;
  }

  /**
   * Rows from the view's top: with sky in them, with clouds in them, and of the clouds' half-size march.
   */
  struct SkyRows
  {
    int sky = 0;
    int clouds = 0;
    int cloudSamples = 0;

    [[nodiscard]] static SkyRows All(
      const int height
    ) noexcept
    {
      return {height, height, (height + 1) / 2};
    }

    [[nodiscard]] static SkyRows Of(
      const float* const inverse,
      const int height
    ) noexcept
    {
      SkyRows rows{};
      rows.sky = RowsAbove(inverse, height, kSkyDark);
      const int rising = RowsAbove(inverse, height, 0.0f);
      if (rising > 0) {
        // The blend up reads samples up to two rows of them (four of the view's) away: one above for the rows that
        // still see a cloud, two below for the rows to march.
        rows.clouds = std::min(rising + 3, height);
        rows.cloudSamples = std::min((rows.clouds - 1) / 2 + 3, (height + 1) / 2);
      }
      return rows;
    }
  };
} // namespace moho
