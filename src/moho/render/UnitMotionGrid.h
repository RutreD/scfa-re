// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_TaaMotion`): the units that moved since the last frame, as the temporal
// anti-aliasing's shader reads them (TemporalUpscalerShader.h, `Units` and `UnitTiles`). Each is the box round its mesh
// with what takes a point in it to where that point was a frame ago; the view is divided into squares, and each square
// lists the units that may show in it, so a pixel asks only those.
//
// Numbers only, no device and no mesh: the caller hands the boxes in. Places are kept relative to the camera, because
// a unit moves by thousandths of a world unit a frame and a float is no finer at a map's far corner.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * One moving unit as the shader reads it, each row for a point (x, y, z, 1) relative to the camera.
   */
  struct MovingUnitRows
  {
    float toBox[3][4];  // the point in the unit's box, -1 to 1 along each side
    float before[3][4]; // where it was a frame ago, relative to today's camera
    float ground[4];    // how high the ground lies in the box at its corners, in the order of UnitMotionGrid::Corners
  };
  static_assert(sizeof(MovingUnitRows) == 112, "MovingUnitRows matches the shader's MovingUnit");

  /**
   * A mesh's place: its origin, and where its own three axes point (the second is up).
   */
  struct UnitPlace
  {
    std::array<float, 3> origin{};
    std::array<std::array<float, 3>, 3> axes{};
  };

  class UnitMotionGrid
  {
  public:
    static constexpr int kSquare = 16;          // pixels of the view a side
    static constexpr std::uint32_t kMost = 24U; // units a square lists; the rest follow the camera, as before
    static constexpr float kSmallest = 1.5f;    // half a unit's size in pixels, below which it is left out
    static constexpr float kLeastMove = 0.01f;  // pixels; what moves less stands still
    // What lies no higher than this over the ground stands still: a share of the unit's height, and world units.
    static constexpr float kGroundShare = 0.04f;
    static constexpr float kGroundOver = 0.04f;

    /**
     * Starts a frame: `viewProjection` as rows for (x, y, z, 1), the camera's place, and the view's size in pixels.
     */
    void Begin(
      const float (&viewProjection)[4][4],
      const float (&eye)[3],
      const int width,
      const int height
    )
    {
      std::copy(&viewProjection[0][0], &viewProjection[0][0] + 16, &mView[0][0]);
      std::copy(eye, eye + 3, mEye);
      mWidth = width;
      mHeight = height;
      mColumns = (width + kSquare - 1) / kSquare;
      mRows = (height + kSquare - 1) / kSquare;
      // How many pixels a world unit covers at the distance 1, and how the distance grows across the world.
      const auto length = [this](const int column) {
        return std::sqrt(
          mView[0][column] * mView[0][column] + mView[1][column] * mView[1][column] +
          mView[2][column] * mView[2][column]
        );
      };
      mPixels = 0.5f * std::max(length(0) * static_cast<float>(width), length(1) * static_cast<float>(height));
      mDeepens = length(3);
      mUnits.clear();
      mSpans.clear();
    }

    /**
     * Where the box's four lower corners lie on the map (x, z): -x -z, +x -z, -x +z, +x +z along the unit's axes.
     */
    [[nodiscard]] static std::array<std::array<float, 2>, 4> Corners(
      const UnitPlace& now,
      const std::array<float, 3>& middle,
      const std::array<float, 3>& half
    ) noexcept
    {
      std::array<std::array<float, 2>, 4> corners{};
      for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const float x = (corner & 1U) != 0U ? half[0] : -half[0];
        const float z = (corner & 2U) != 0U ? half[2] : -half[2];
        corners[corner] = {
          middle[0] + now.axes[0][0] * x + now.axes[2][0] * z - now.axes[1][0] * half[1],
          middle[2] + now.axes[0][2] * x + now.axes[2][2] * z - now.axes[1][2] * half[1]
        };
      }
      return corners;
    }

    /**
     * One unit: its place now and a frame ago, its box (`middle` in the world, `half` sides along the axes), and how
     * high the ground, or the water over it, lies at each of `Corners`. Left out when it stood still, is too small to
     * see, lies outside the view, or leapt. `ground` is asked only for a unit that is listed.
     */
    template <class Ground>
    void Add(
      const UnitPlace& now,
      const UnitPlace& before,
      const std::array<float, 3>& middle,
      const std::array<float, 3>& half,
      const Ground& ground
    )
    {
      const float radius = std::sqrt(half[0] * half[0] + half[1] * half[1] + half[2] * half[2]);
      const float w = middle[0] * mView[0][3] + middle[1] * mView[1][3] + middle[2] * mView[2][3] + mView[3][3];
      const float nearest = w - radius * mDeepens;
      if (w + radius * mDeepens <= 0.0f) {
        return; // behind the camera
      }
      const bool close = nearest <= 0.05f * w; // the camera is in it, or almost
      const float size = close ? static_cast<float>(std::max(mWidth, mHeight)) : radius * mPixels / nearest;
      if (!(size >= kSmallest)) {
        return;
      }
      // The furthest any point of the box went: its origin's way, and what the turn adds out to its corners.
      const float reach = radius + Distance(middle, now.origin);
      const float turned = Distance(now.axes[0], before.axes[0]) + Distance(now.axes[1], before.axes[1]) +
        Distance(now.axes[2], before.axes[2]);
      const float moved = (Distance(now.origin, before.origin) + turned * reach) * mPixels / (close ? w : nearest);
      if (!(moved >= kLeastMove) || moved > 0.25f * static_cast<float>(mWidth)) {
        return;
      }

      Span span{0, 0, mColumns - 1, mRows - 1};
      if (!close) {
        const float x = middle[0] * mView[0][0] + middle[1] * mView[1][0] + middle[2] * mView[2][0] + mView[3][0];
        const float y = middle[0] * mView[0][1] + middle[1] * mView[1][1] + middle[2] * mView[2][1] + mView[3][1];
        const float atX = (x / w * 0.5f + 0.5f) * static_cast<float>(mWidth);
        const float atY = (0.5f - y / w * 0.5f) * static_cast<float>(mHeight);
        const float round = size * 1.1f + 2.0f; // two pixels more, as a pixel also asks for its neighbours'
        span.left = Square(atX - round);
        span.top = Square(atY - round);
        span.right = std::min(Square(atX + round), span.right);
        span.bottom = std::min(Square(atY + round), span.bottom);
        if (span.left > span.right || span.top > span.bottom || atX + round < 0.0f || atY + round < 0.0f) {
          return;
        }
        span.left = std::max(span.left, 0);
        span.top = std::max(span.top, 0);
      }
      mSpans.push_back(span);
      std::array<float, 4> heights{};
      const std::array<std::array<float, 2>, 4> corners = Corners(now, middle, half);
      for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        heights[corner] = ground(corners[corner][0], corners[corner][1]);
      }
      mUnits.push_back(RowsOf(now, before, middle, half, heights));
    }

    /**
     * Ends the frame: the squares' lists. False when no unit moved.
     */
    [[nodiscard]] bool Finish()
    {
      if (mUnits.empty()) {
        return false;
      }
      const auto squares = static_cast<std::size_t>(mColumns) * static_cast<std::size_t>(mRows);
      mCounts.assign(squares, 0U);
      const auto walk = [this](const auto& visit) {
        for (std::size_t unit = 0; unit < mSpans.size(); ++unit) {
          const Span& span = mSpans[unit];
          for (int row = span.top; row <= span.bottom; ++row) {
            for (int column = span.left; column <= span.right; ++column) {
              visit(static_cast<std::size_t>(row * mColumns + column), static_cast<std::uint32_t>(unit));
            }
          }
        }
      };
      walk([this](const std::size_t square, std::uint32_t) {
        mCounts[square] += mCounts[square] < kMost ? 1U : 0U;
      });
      // A square's first entry << 8 | its number of them, then all entries.
      mTiles.resize(squares);
      std::uint32_t next = static_cast<std::uint32_t>(squares);
      for (std::size_t square = 0; square < squares; ++square) {
        mTiles[square] = next << 8U;
        next += mCounts[square];
      }
      mTiles.resize(next);
      walk([this](const std::size_t square, const std::uint32_t unit) {
        std::uint32_t& tile = mTiles[square];
        if ((tile & 0xFFU) < kMost) {
          mTiles[(tile >> 8U) + (tile & 0xFFU)] = unit;
          ++tile;
        }
      });
      return true;
    }

    [[nodiscard]] const std::vector<MovingUnitRows>& Units() const noexcept
    {
      return mUnits;
    }
    [[nodiscard]] const std::vector<std::uint32_t>& Tiles() const noexcept
    {
      return mTiles;
    }
    [[nodiscard]] int Columns() const noexcept
    {
      return mColumns;
    }

  private:
    struct Span
    {
      int left;
      int top;
      int right;
      int bottom;
    };

    [[nodiscard]] static float Distance(
      const std::array<float, 3>& a,
      const std::array<float, 3>& b
    ) noexcept
    {
      const float x = a[0] - b[0];
      const float y = a[1] - b[1];
      const float z = a[2] - b[2];
      return std::sqrt(x * x + y * y + z * z);
    }

    [[nodiscard]] static int Square(
      const float pixel
    ) noexcept
    {
      return static_cast<int>(std::floor(std::clamp(pixel, -64.0f, 65536.0f) / static_cast<float>(kSquare)));
    }

    [[nodiscard]] MovingUnitRows RowsOf(
      const UnitPlace& now,
      const UnitPlace& before,
      const std::array<float, 3>& middle,
      const std::array<float, 3>& half,
      const std::array<float, 4>& ground
    ) const noexcept
    {
      MovingUnitRows rows{};
      // A little more all round for the depth's rounding.
      std::array<float, 3> grown{};
      for (int axis = 0; axis < 3; ++axis) {
        const std::array<float, 3>& along = now.axes[axis];
        grown[axis] = half[axis] * 1.01f + 0.01f;
        float at = 0.0f;
        for (int side = 0; side < 3; ++side) {
          rows.toBox[axis][side] = along[side] / grown[axis];
          at += along[side] * (middle[side] - mEye[side]);
        }
        rows.toBox[axis][3] = -at / grown[axis];
      }
      const std::array<std::array<float, 2>, 4> corners = Corners(now, middle, half);
      const float over = 2.0f * half[1] * kGroundShare + kGroundOver;
      for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const float up = now.axes[1][0] * (corners[corner][0] - middle[0]) +
          now.axes[1][1] * (ground[corner] - middle[1]) + now.axes[1][2] * (corners[corner][1] - middle[2]);
        rows.ground[corner] = std::clamp((up + over) / grown[1], -8.0f, 8.0f);
      }
      // before = before.origin + sum over the axes of before.axes * dot(now.axes, point - now.origin)
      for (int side = 0; side < 3; ++side) {
        float at = before.origin[side] - mEye[side];
        for (int in = 0; in < 3; ++in) {
          const float turn = before.axes[0][side] * now.axes[0][in] + before.axes[1][side] * now.axes[1][in] +
            before.axes[2][side] * now.axes[2][in];
          rows.before[side][in] = turn;
          at -= turn * (now.origin[in] - mEye[in]);
        }
        rows.before[side][3] = at;
      }
      return rows;
    }

    float mView[4][4]{};
    float mEye[3]{};
    int mWidth = 0;
    int mHeight = 0;
    int mColumns = 0;
    int mRows = 0;
    float mPixels = 0.0f;
    float mDeepens = 0.0f;
    std::vector<MovingUnitRows> mUnits;
    std::vector<Span> mSpans; // the squares each unit may show in
    std::vector<std::uint32_t> mCounts;
    std::vector<std::uint32_t> mTiles;
  };
} // namespace moho
