// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_HdrUiRect, ren_RefractionCopyRect): the rectangle of a view that surely holds
// everything some shapes in the world cover, for a pass that works on the pixels around them and no others
// (HdrRenderer::BeginInterface, WRenViewport::RenderRefractingEffects).
// Shapes are cut at the eye's plane and at the view's sides before they are measured, so one that reaches behind the
// camera counts with what the view shows of it. Whatever can't be measured, a number that isn't one or a volume round
// the camera, makes it the whole view.

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace moho
{
  /**
   * Pixels from left and top up to, not including, right and bottom.
   */
  struct ScreenRect
  {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    [[nodiscard]] bool Empty() const noexcept
    {
      return right <= left || bottom <= top;
    }

    /**
     * The smallest rectangle round both.
     */
    [[nodiscard]] ScreenRect With(
      const ScreenRect& other
    ) const noexcept
    {
      if (Empty()) {
        return other;
      }
      if (other.Empty()) {
        return *this;
      }
      return {
        std::min(left, other.left),
        std::min(top, other.top),
        std::max(right, other.right),
        std::max(bottom, other.bottom),
      };
    }

    [[nodiscard]] bool operator==(const ScreenRect&) const = default;
  };

  class ScreenCover
  {
  public:
    /**
     * Room round the shapes, pixels: the temporal jitter, the half pixel of the older passes and rounding on the card.
     */
    static constexpr int kRoom = 8;

    /**
     * `worldToClip` is the view-projection for row vectors, row by row; `eye` the camera's place.
     */
    ScreenCover(
      const float* const worldToClip,
      const float* const eye
    ) noexcept
    {
      std::copy_n(worldToClip, 16, mMatrix);
      std::copy_n(eye, 3, mEye);
    }

    void AddWholeView() noexcept
    {
      mLow[0] = mLow[1] = -1.0;
      mHigh[0] = mHigh[1] = 1.0;
      mWhole = true;
    }

    [[nodiscard]] bool IsWholeView() const noexcept
    {
      return mWhole;
    }

    /**
     * A flat convex polygon of up to four corners, in order round it.
     */
    void AddPolygon(
      const float (*const corners)[3],
      const std::size_t count
    ) noexcept
    {
      Point points[kMaxCorners]{};
      for (std::size_t i = 0; i < count; ++i) {
        points[i] = Transform(corners[i][0], corners[i][1], corners[i][2]);
      }
      AddClipped(points, count);
    }

    /**
     * Everything inside a box along the world's axes.
     */
    void AddBox(
      const float low[3],
      const float high[3]
    ) noexcept
    {
      constexpr float kNear = 1.0f;
      bool outside = false;
      for (int axis = 0; axis < 3; ++axis) {
        outside = outside || mEye[axis] < low[axis] - kNear || mEye[axis] > high[axis] + kNear;
      }
      if (!outside) {
        AddWholeView();
        return;
      }
      Point corners[8]{};
      for (int i = 0; i < 8; ++i) {
        corners[i] =
          Transform((i & 1) != 0 ? high[0] : low[0], (i & 2) != 0 ? high[1] : low[1], (i & 4) != 0 ? high[2] : low[2]);
      }
      if (AddWhenSimple(corners, 8U, false)) {
        return;
      }
      // Seen from outside, what a box covers is what its sides cover.
      constexpr int kSides[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
      for (const auto& side : kSides) {
        Point polygon[kMaxCorners]{};
        for (int i = 0; i < 4; ++i) {
          polygon[i] = corners[side[i]];
        }
        AddClipped(polygon, 4U);
      }
    }

    /**
     * Everything inside a ball.
     */
    void AddBall(
      const float middle[3],
      const float radius
    ) noexcept
    {
      const Point point = Transform(middle[0], middle[1], middle[2]);
      double reach[3]{}; // how far x, y and w can be from the middle's in the ball
      for (int i = 0; i < 3; ++i) {
        const int c = i == 2 ? 3 : i;
        reach[i] =
          std::hypot(
            static_cast<double>(mMatrix[c]), static_cast<double>(mMatrix[4 + c]), static_cast<double>(mMatrix[8 + c])
          ) *
          radius;
      }
      if (!std::isfinite(point.x + point.y + point.w + reach[0] + reach[1] + reach[2])) {
        AddWholeView();
        return;
      }
      if (point.w + reach[2] < 0.0) {
        return; // behind the eye
      }
      if (point.w - reach[2] < kEyePlane) {
        AddWholeView();
        return;
      }
      // The least and the most of a quotient: over the smallest or the largest w, by the sign of what is divided.
      const auto over = [&point, &reach](const double at, const bool least) {
        return at / ((at < 0.0) == least ? point.w - reach[2] : point.w + reach[2]);
      };
      const double low[2] = {over(point.x - reach[0], true), over(point.y - reach[1], true)};
      const double high[2] = {over(point.x + reach[0], false), over(point.y + reach[1], false)};
      if (low[0] > kReach || low[1] > kReach || high[0] < -kReach || high[1] < -kReach) {
        return;
      }
      Include(low[0], low[1]);
      Include(high[0], high[1]);
    }

    /**
     * Four flat tiles, one at each of `places`, with the corners `offsets` from it (in order round the tile).
     */
    void AddTiles(
      const float places[4][3],
      const float offsets[4][3]
    ) noexcept
    {
      Point points[16]{};
      Point sides[4]{};
      const Point origin = Transform(0.0f, 0.0f, 0.0f);
      for (int k = 0; k < 4; ++k) {
        const Point moved = Transform(offsets[k][0], offsets[k][1], offsets[k][2]);
        sides[k] = {moved.x - origin.x, moved.y - origin.y, moved.w - origin.w};
      }
      for (int i = 0; i < 4; ++i) {
        const Point place = Transform(places[i][0], places[i][1], places[i][2]);
        for (int k = 0; k < 4; ++k) {
          points[i * 4 + k] = {place.x + sides[k].x, place.y + sides[k].y, place.w + sides[k].w};
        }
      }
      if (AddWhenSimple(points, 16U, true)) {
        return;
      }
      for (int i = 0; i < 4; ++i) {
        Point polygon[kMaxCorners]{};
        std::copy_n(points + i * 4, 4, polygon);
        AddClipped(polygon, 4U);
      }
    }

    /**
     * The pixels of a view at (`x`, `y`), `width` by `height`, that hold what was added; empty for nothing in view.
     */
    [[nodiscard]] ScreenRect Pixels(
      const int x,
      const int y,
      const int width,
      const int height
    ) const noexcept
    {
      if (mWhole) {
        return {x, y, x + width, y + height};
      }
      if (!(mLow[0] <= mHigh[0]) || !(mLow[1] <= mHigh[1])) {
        return {};
      }
      const auto across = [&](const double at) {
        return static_cast<int>(std::floor((at * 0.5 + 0.5) * width));
      };
      const auto down = [&](const double at) {
        return static_cast<int>(std::floor((0.5 - at * 0.5) * height));
      };
      return {
        x + std::clamp(across(mLow[0]) - kRoom, 0, width),
        y + std::clamp(down(mHigh[1]) - kRoom, 0, height),
        x + std::clamp(across(mHigh[0]) + 1 + kRoom, 0, width),
        y + std::clamp(down(mLow[1]) + 1 + kRoom, 0, height),
      };
    }

  private:
    static constexpr std::size_t kMaxCorners = 16U; // four, and one more for each plane that cuts them
    static constexpr double kEyePlane = 1.0e-3;     // nearer than any camera's near plane
    static constexpr double kReach = 1.02;          // a little past the view's sides, for what rounding brings in

    /**
     * A point in clip space; doubles, as the world's coordinates cancel in a float's last digits.
     */
    struct Point
    {
      double x = 0.0;
      double y = 0.0;
      double w = 0.0;
    };

    [[nodiscard]] Point Transform(
      const double x,
      const double y,
      const double z
    ) const noexcept
    {
      const auto column = [&](const int c) {
        return x * mMatrix[c] + y * mMatrix[4 + c] + z * mMatrix[8 + c] + mMatrix[12 + c];
      };
      return {column(0), column(1), column(3)};
    }

    void Include(
      const double x,
      const double y
    ) noexcept
    {
      mLow[0] = std::min(mLow[0], std::clamp(x, -1.0, 1.0));
      mLow[1] = std::min(mLow[1], std::clamp(y, -1.0, 1.0));
      mHigh[0] = std::max(mHigh[0], std::clamp(x, -1.0, 1.0));
      mHigh[1] = std::max(mHigh[1], std::clamp(y, -1.0, 1.0));
    }

    /**
     * Takes a convex shape by its corners alone where that is right: all behind the eye, all on one side of the view or
     * all inside it; with `loose` also across its sides. False when it has to be cut.
     */
    [[nodiscard]] bool AddWhenSimple(
      const Point* const corners,
      const std::size_t count,
      const bool loose
    ) noexcept
    {
      double low[2] = {kFar, kFar};
      double high[2] = {-kFar, -kFar};
      std::size_t ahead = 0U;
      for (std::size_t i = 0; i < count; ++i) {
        const Point& p = corners[i];
        if (!std::isfinite(p.x + p.y + p.w)) {
          AddWholeView();
          return true;
        }
        if (p.w >= kEyePlane) {
          ++ahead;
          low[0] = std::min(low[0], p.x / p.w);
          low[1] = std::min(low[1], p.y / p.w);
          high[0] = std::max(high[0], p.x / p.w);
          high[1] = std::max(high[1], p.y / p.w);
        }
      }
      if (ahead == 0U) {
        return true;
      }
      if (ahead < count) {
        return false;
      }
      if (low[0] > kReach || low[1] > kReach || high[0] < -kReach || high[1] < -kReach) {
        return true;
      }
      if (!loose && (low[0] < -1.0 || low[1] < -1.0 || high[0] > 1.0 || high[1] > 1.0)) {
        return false;
      }
      Include(low[0], low[1]);
      Include(high[0], high[1]);
      return true;
    }

    /**
     * Cuts the polygon at the eye's plane and a little past the view's sides, then takes the corners that are left.
     */
    void AddClipped(
      Point (&points)[kMaxCorners],
      std::size_t count
    ) noexcept
    {
      for (std::size_t i = 0; i < count; ++i) {
        if (!std::isfinite(points[i].x + points[i].y + points[i].w)) {
          AddWholeView();
          return;
        }
      }
      for (int plane = 0; plane < 5 && count != 0U; ++plane) {
        const auto inside = [plane](const Point& p) {
          switch (plane) {
          case 0:
            return p.w - kEyePlane;
          case 1:
            return p.w * kReach + p.x;
          case 2:
            return p.w * kReach - p.x;
          case 3:
            return p.w * kReach + p.y;
          default:
            return p.w * kReach - p.y;
          }
        };
        Point kept[kMaxCorners]{};
        std::size_t left = 0U;
        for (std::size_t i = 0; i < count; ++i) {
          const Point& a = points[i];
          const Point& b = points[(i + 1U) % count];
          const double da = inside(a);
          const double db = inside(b);
          if (da >= 0.0) {
            kept[left++] = a;
          }
          if ((da >= 0.0) != (db >= 0.0)) {
            const double t = da / (da - db);
            kept[left++] = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.w + (b.w - a.w) * t};
          }
        }
        std::copy_n(kept, left, points);
        count = left;
      }
      for (std::size_t i = 0; i < count; ++i) {
        const double w = std::max(points[i].w, kEyePlane);
        Include(points[i].x / w, points[i].y / w);
      }
    }

    static constexpr double kFar = 1.0e30;

    float mMatrix[16]{};
    float mEye[3]{};
    double mLow[2] = {kFar, kFar};
    double mHigh[2] = {-kFar, -kFar};
    bool mWhole = false;
  };

  /**
   * Adds what lies in the box `low` to `high` and not in the box `innerLow` to `innerHigh`, which has the same height:
   * the four strips round the inner one. The whole view when the inner box isn't inside the outer one.
   */
  inline void CoverBoxAround(
    ScreenCover& cover,
    const float low[3],
    const float high[3],
    const float innerLow[3],
    const float innerHigh[3]
  ) noexcept
  {
    const bool inside = innerLow[0] >= low[0] && innerLow[2] >= low[2] && innerHigh[0] <= high[0] &&
      innerHigh[2] <= high[2] && innerLow[0] <= innerHigh[0] && innerLow[2] <= innerHigh[2];
    if (!inside) {
      cover.AddWholeView();
      return;
    }
    const float strips[4][4] = {
      // x from and to, z from and to
      {low[0], innerLow[0], low[2], high[2]},
      {innerHigh[0], high[0], low[2], high[2]},
      {innerLow[0], innerHigh[0], low[2], innerLow[2]},
      {innerLow[0], innerHigh[0], innerHigh[2], high[2]},
    };
    for (const auto& strip : strips) {
      if (strip[1] > strip[0] && strip[3] > strip[2]) {
        const float from[3] = {strip[0], low[1], strip[2]};
        const float to[3] = {strip[1], high[1], strip[3]};
        cover.AddBox(from, to);
      }
    }
  }
} // namespace moho
