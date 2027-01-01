// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_GrassCullView, ren_GrassCarpetFar): the part of the ground, and the part of
// the picture, outside which the grass's passes surely find nothing, so that they run over no more than that. Both
// come from the four rays through the corners of the view; whatever can't be measured makes them the whole.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace moho
{
  /**
   * A rectangle of the ground in world units.
   */
  struct GrassGround
  {
    double low[2]; // x, z
    double high[2];
  };

  /**
   * Cells from `first`, `count` across and down; none when either count is 0.
   */
  struct GrassCells
  {
    double first[2];
    std::uint32_t count[2];
  };

  /**
   * The ray from the eye through a point of the view (-1..1 across and up), not of length 1.
   */
  struct GrassRay
  {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    /**
     * `fromClip` takes clip space to the world with the eye at its origin, for row vectors, row by row.
     */
    GrassRay(
      const float* const fromClip,
      const double across,
      const double up
    ) noexcept
    {
      const auto at = [&](const int column) {
        return across * fromClip[column] + up * fromClip[4 + column] + 0.5 * fromClip[8 + column] +
          fromClip[12 + column];
      };
      const double w = at(3);
      x = at(0) / w;
      y = at(1) / w;
      z = at(2) / w;
    }

    [[nodiscard]] double Length() const noexcept
    {
      return std::sqrt(x * x + y * y + z * z);
    }
  };

  /**
   * The ground whose tufts GrassCullCS may keep: feet between `lowest` and `highest`, within `reach` of the eye and
   * in the view with the room that shader leaves round it.
   */
  [[nodiscard]] inline GrassGround GrassGroundInView(
    const float* const fromClip,
    const float eye[3],
    const double lowest,
    const double highest,
    const double reach
  ) noexcept
  {
    const GrassGround all{{-1.0e9, -1.0e9}, {1.0e9, 1.0e9}};
    // past the shader's own 1.02 to the sides and up and 1.08 down
    const GrassRay rays[4] = {
      {fromClip, -1.03, -1.09},
      {fromClip, 1.03, -1.09},
      {fromClip, -1.03, 1.03},
      {fromClip, 1.03, 1.03},
    };
    double ahead[3]{};
    double longest[4]{};
    for (int k = 0; k < 4; ++k) {
      longest[k] = rays[k].Length();
      if (!std::isfinite(longest[k]) || longest[k] <= 0.0) {
        return all;
      }
      ahead[0] += rays[k].x / longest[k];
      ahead[1] += rays[k].y / longest[k];
      ahead[2] += rays[k].z / longest[k];
    }
    GrassGround ground{{1.0e9, 1.0e9}, {-1.0e9, -1.0e9}};
    const auto include = [&](const double x, const double z) {
      ground.low[0] = std::min(ground.low[0], eye[0] + x);
      ground.low[1] = std::min(ground.low[1], eye[2] + z);
      ground.high[0] = std::max(ground.high[0], eye[0] + x);
      ground.high[1] = std::max(ground.high[1], eye[2] + z);
    };
    const double toLowest = eye[1] - lowest;
    const double toHighest = eye[1] - highest;
    bool landsAll = toLowest > 0.0;
    for (int k = 0; k < 4 && landsAll; ++k) {
      landsAll = rays[k].y < 0.0 && toLowest * longest[k] / -rays[k].y < 2.0 * reach;
    }
    if (landsAll) {
      // what the view shows between the two heights: a solid whose corners lie on the four rays
      for (const GrassRay& ray : rays) {
        const double end = toLowest / -ray.y;
        const double start = std::max(toHighest, 0.0) / -ray.y;
        include(ray.x * end, ray.z * end);
        include(ray.x * start, ray.z * start);
      }
      return ground;
    }
    // Some of the view looks past the ground: all of it as far as `reach`, cut off square, whatever the heights.
    const double length = std::sqrt(ahead[0] * ahead[0] + ahead[1] * ahead[1] + ahead[2] * ahead[2]);
    include(0.0, 0.0);
    for (const GrassRay& ray : rays) {
      const double depth = (ray.x * ahead[0] + ray.y * ahead[1] + ray.z * ahead[2]) / length;
      if (!(depth > 1.0e-3 * ray.Length())) {
        return all;
      }
      include(ray.x * reach / depth, ray.z * reach / depth);
    }
    return ground;
  }

  /**
   * The cells, `size` wide, of the square of `side` cells from `first` that lie in `ground`, with one more round it.
   */
  [[nodiscard]] inline GrassCells GrassCellsIn(
    const GrassGround& ground,
    const double first[2],
    const std::uint32_t side,
    const double size
  ) noexcept
  {
    GrassCells cells{{first[0], first[1]}, {side, side}};
    for (int axis = 0; axis < 2; ++axis) {
      const double low = std::max(first[axis], std::floor(ground.low[axis] / size) - 1.0);
      const double end = std::min(first[axis] + side, std::floor(ground.high[axis] / size) + 2.0);
      cells.first[axis] = low;
      cells.count[axis] = end > low ? static_cast<std::uint32_t>(end - low) : 0U;
    }
    return cells;
  }

  /**
   * The part of a view the meadow's carpet can't lie in: in each of kBands bands of `rows` rows, from the top, the
   * pixels from the first of `without` up to, not including, the second (GrassCarpetCS, GrassCarpetVS).
   */
  struct GrassCarpetCut
  {
    static constexpr int kBands = 32;
    int rows = 0;
    int last = 0; // the rows of the view down to the end of the last band with any carpet
    float without[kBands][2]{};
  };

  /**
   * Nothing cut from a view of `width` by `height` pixels.
   */
  [[nodiscard]] constexpr GrassCarpetCut GrassCarpetWhole(
    const int width,
    const int height
  ) noexcept
  {
    GrassCarpetCut cut;
    cut.rows = (height + GrassCarpetCut::kBands - 1) / GrassCarpetCut::kBands;
    cut.last = height;
    for (auto& without : cut.without) {
      without[0] = without[1] = static_cast<float>(width);
    }
    return cut;
  }

  /**
   * Leaves out what shows only ground nearer than `from` to an eye at `eyeHeight`, over ground no lower than `lowest`,
   * give or take what GrassCarpetCS lets it lie off the heightfield.
   */
  [[nodiscard]] inline GrassCarpetCut GrassCarpetFarPart(
    const float* const fromClip,
    const double eyeHeight,
    const double lowest,
    const double from,
    const int width,
    const int height
  ) noexcept
  {
    GrassCarpetCut cut = GrassCarpetWhole(width, height);
    // The shader takes ground up to 0.25 and 0.004 of its distance under the heightfield.
    const double above = eyeHeight - lowest + 0.25;
    if (!(above > 0.0)) {
      return cut;
    }
    const auto isNear = [&](const double across, const double up) {
      const GrassRay ray(fromClip, across, up);
      const double length = ray.Length();
      return std::isfinite(length) && above * length < 0.99 * from * (-ray.y - 0.004 * length);
    };
    // room for rounding and for the four blocks a pixel is blended from
    constexpr double kRoom = 4.0;
    // How far from the middle a row is near to one side (-1 or 1), 0..1; past 1 all the way.
    const auto nearTo = [&](const double side, const double up) {
      if (isNear(side * 1.01, up)) {
        return 1.01;
      }
      double inside = 0.0;
      double outside = 1.01;
      for (int k = 0; k < 14; ++k) {
        const double middle = 0.5 * (inside + outside);
        (isNear(side * middle, up) ? inside : outside) = middle;
      }
      return inside;
    };
    cut.last = 0;
    for (int band = 0; band < GrassCarpetCut::kBands; ++band) {
      const int top = band * cut.rows;
      const int bottom = std::min(top + cut.rows, height);
      if (top >= height) {
        break;
      }
      // The rays that meet the ground nearer than that fill a round cone, so a rectangle of the view whose corners they
      // reach holds no other.
      const double high = 1.0 - 2.0 * (top - kRoom) / height;
      const double low = 1.0 - 2.0 * (bottom + kRoom) / height;
      if (isNear(0.0, high) && isNear(0.0, low)) {
        const double left = std::min(nearTo(-1.0, high), nearTo(-1.0, low));
        const double right = std::min(nearTo(1.0, high), nearTo(1.0, low));
        const double first = left > 1.0 ? 0.0 : std::ceil(0.5 * (1.0 - left) * width + kRoom);
        const double end = right > 1.0 ? width : std::floor(0.5 * (1.0 + right) * width - kRoom);
        if (end > first) {
          cut.without[band][0] = static_cast<float>(first);
          cut.without[band][1] = static_cast<float>(end);
        }
      }
      if (cut.without[band][0] > 0.0f || cut.without[band][1] < static_cast<float>(width)) {
        cut.last = bottom;
      }
    }
    return cut;
  }

  /**
   * The rows of blocks of 2x2 pixels GrassCarpetPS reads for the first `rows` rows of pixels.
   */
  [[nodiscard]] constexpr int GrassCarpetBlockRows(
    const int rows,
    const int height
  ) noexcept
  {
    return std::min(rows / 2 + 1, (height + 1) / 2);
  }
} // namespace moho
