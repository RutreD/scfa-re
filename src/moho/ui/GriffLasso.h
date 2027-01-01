// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): Griff Enhanced's lasso (docs/playing/TOUCH_CONTROLS.md, "The rail"):
// a selection box's drag that goes around units and back towards its start selects what its line goes around, not its
// box. FAF's own dragger carries it (SelectionDragger2D), which collects, prunes and selects as for a box; here the
// line's shape alone, for its tests (tests/touch/GriffLassoTests.cpp).

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <vector>

#include "platform/touch/Numbers.h"

namespace moho::griff::lasso
{
  /**
   * How wide a line that is a lasso is at least on its way, in the picture's pixels: a finger's wobble is none, nor a
   * box's drag that comes back on its way to make its box smaller. 0: every drag is a box's, as without Griff
   * Enhanced.
   */
  inline std::atomic<float> gLeastWidth{0};

  /**
   * How near its start the line has come back, as a part of its bounds' diagonal: half of it, as after three quarters
   * of a circle. A box's drag that turns a corner on its way ends at the other end of that diagonal.
   */
  constexpr float kBack = 0.5f;

  struct Point
  {
    float x = 0;
    float y = 0;
  };

  struct Bounds
  {
    float left = 0;
    float top = 0;
    float right = 0;
    float bottom = 0;
  };

  /**
   * How far the line from a place in front of the camera to another is seen, 1 all of it: a place on the map that a
   * scroll brought beside or behind the camera has none on the screen, and the line towards it ends this near to the
   * camera's plane, a part of the first place's distance from that plane (their `distance`s).
   */
  [[nodiscard]] inline float SeenPart(
    const float distance,
    const float otherDistance
  )
  {
    constexpr float kNearest = 0.1f;
    const float nearest = kNearest * distance;
    return otherDistance >= nearest ? 1 : (distance - nearest) / (distance - otherDistance);
  }

  /**
   * Whether a place is so far before the camera's plane that a scroll may still go on with it (`distance`s as above):
   * well before the line to it is cut, as the camera follows its pan for a while.
   */
  [[nodiscard]] inline bool InSight(
    const float distance,
    const float otherDistance
  )
  {
    constexpr float kNearest = 0.25f;
    return otherDistance >= kNearest * distance;
  }

  /**
   * How far a place on the map is before the camera's plane, through the camera's view and projection.
   */
  template <class Matrix, class Place>
  [[nodiscard]] float DistanceFromPlane(
    const Matrix& viewProjection,
    const Place& place
  )
  {
    return (viewProjection.r[0].w * place.x) + (viewProjection.r[1].w * place.y) + (viewProjection.r[2].w * place.z) +
      viewProjection.r[3].w;
  }

  /**
   * The line a drag has gone so far.
   */
  class Line
  {
  public:
    explicit Line(
      const float leastWidth
    )
      : mLeastWidth(leastWidth)
    {}

    void Add(
      const float x,
      const float y
    )
    {
      if (mPoints.empty()) {
        mBounds = {.left = x, .top = y, .right = x, .bottom = y};
      } else if (mPoints.back().x == x && mPoints.back().y == y) {
        return;
      } else {
        mBounds = {
          .left = std::min(mBounds.left, x),
          .top = std::min(mBounds.top, y),
          .right = std::max(mBounds.right, x),
          .bottom = std::max(mBounds.bottom, y)
        };
        mTwiceArea += (mPoints.back().x * y) - (x * mPoints.back().y);
        mLength += static_cast<float>(platform::touch::Hypot(x - mPoints.back().x, y - mPoints.back().y));
      }
      mPoints.push_back({x, y});
    }

    /**
     * Begins again, for the same line elsewhere on the screen: the camera moved over the map it was drawn on.
     */
    void Clear()
    {
      mPoints.clear();
      mTwiceArea = 0;
      mLength = 0;
    }

    /**
     * Whether the line, closed from its end to its start, is the selection as it is now.
     */
    [[nodiscard]] bool Loops() const
    {
      if (mPoints.size() < 3) {
        return false;
      }
      const Point& start = mPoints.front();
      const Point& end = mPoints.back();
      const float gap = static_cast<float>(platform::touch::Hypot(end.x - start.x, end.y - start.y));
      const float diagonal =
        static_cast<float>(platform::touch::Hypot(mBounds.right - mBounds.left, mBounds.bottom - mBounds.top));
      // Its width is what it goes around over the half of its length, whichever way it lies.
      const float twiceArea = std::fabs(mTwiceArea + (end.x * start.y) - (start.x * end.y));
      return gap <= kBack * diagonal && twiceArea >= mLeastWidth * (mLength + gap);
    }

    /**
     * Whether the closed line goes around this place, in either direction and however often.
     */
    [[nodiscard]] bool GoesAround(
      const float x,
      const float y
    ) const
    {
      int turns = 0;
      for (std::size_t at = 0; at < mPoints.size(); ++at) {
        const Point& from = mPoints[at];
        const Point& to = mPoints[(at + 1) % mPoints.size()];
        if ((from.y <= y) == (to.y <= y)) {
          continue;
        }
        // Which side of the edge the place is on.
        const float side = ((to.x - from.x) * (y - from.y)) - ((x - from.x) * (to.y - from.y));
        if (from.y <= y ? side > 0 : side < 0) {
          turns += from.y <= y ? 1 : -1;
        }
      }
      return turns != 0;
    }

    [[nodiscard]] const std::vector<Point>& Points() const
    {
      return mPoints;
    }

    [[nodiscard]] const Bounds& Box() const
    {
      return mBounds;
    }

  private:
    float mLeastWidth;
    std::vector<Point> mPoints;
    Bounds mBounds;
    /**
     * Twice the signed area between the line so far and the picture's corner.
     */
    float mTwiceArea = 0;
    float mLength = 0;
  };
} // namespace moho::griff::lasso
