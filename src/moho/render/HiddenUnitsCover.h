// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_HiddenUnits`, HiddenUnits.h): whether the ground hides a part of a unit
// from the eye. The pass draws every unit on screen once more and a triangle over the whole view, and most views have
// no unit behind a hill; this asks the height field first, on the processor.

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace moho
{
  /**
   * A unit's box in the world.
   */
  struct HiddenUnitsBox
  {
    float lowX, lowY, lowZ;
    float highX, highY, highZ;
  };

  /**
   * Whether the ground covers a part of the unit in `box`, seen from (`eyeX`, `eyeY`, `eyeZ`), that stands on or above
   * its own ground, at least `bias` nearer to the eye than that part: what the shader draws. A hidden sliver narrower
   * than the points it looks at (a world unit apart, for a large unit a third of its width) can go unseen; a unit
   * that is just not covered can count as one.
   *
   * `ground` gives heights of the map: Height(x, z), the highest one, Top(), and of a rectangle the lowest and the
   * highest, or bounds of them: Lowest(x0, z0, x1, z1), Highest(...).
   */
  template <typename Ground>
  [[nodiscard]] bool IsBehindGround(
    const HiddenUnitsBox& box,
    const float eyeX,
    const float eyeY,
    const float eyeZ,
    const float bias,
    const Ground& ground
  )
  {
    const auto reach = [](const float eye, const float low, const float high) {
      return std::max(std::abs(eye - low), std::abs(eye - high));
    };
    const float reachX = reach(eyeX, box.lowX, box.highX);
    const float reachY = reach(eyeY, box.lowY, box.highY);
    const float reachZ = reach(eyeZ, box.lowZ, box.highZ);
    const float farthest = std::sqrt(reachX * reachX + reachY * reachY + reachZ * reachZ);
    // Numbers that are none, or a place far off every map, for which the halving below would not end: no guess.
    const bool isBox = box.lowX <= box.highX && box.lowY <= box.highY && box.lowZ <= box.highZ;
    if (!isBox || !(farthest > 0.0f && farthest < 1.0e6f)) {
      return true;
    }
    const auto towards = [](const float point, const float eye, const float way) {
      return point + way * (eye - point);
    };
    // The shader leaves out what is under its own ground by more than this.
    const float buried = 0.05f + farthest * 0.001f;
    // The first place on the way to the eye that is near enough to it: the bias, and half of what the shader adds with
    // the distance (HiddenUnitsConstants), as that goes by the view's depth.
    const float first = std::max(bias, 0.0f) / farthest + 0.002f;
    // From a height on, a line of sight is above the whole map.
    const auto last = [&](const float height) {
      return std::min((ground.Top() - height) / (eyeY - height), 1.0f);
    };
    // The highest ground under a stretch of the way of a rectangle, which shrinks towards the eye.
    const auto highest = [&](const HiddenUnitsBox& area, const float from, const float to) {
      return ground.Highest(
        std::min(towards(area.lowX, eyeX, from), towards(area.lowX, eyeX, to)),
        std::min(towards(area.lowZ, eyeZ, from), towards(area.lowZ, eyeZ, to)),
        std::max(towards(area.highX, eyeX, from), towards(area.highX, eyeX, to)),
        std::max(towards(area.highZ, eyeZ, from), towards(area.highZ, eyeZ, to))
      );
    };

    // The whole box at once, from its lowest ground: enough on a plain, or with a hill far off the way. A stretch that
    // fails is looked at in halves.
    const float low = std::max(box.lowY, ground.Lowest(box.lowX, box.lowZ, box.highX, box.highZ) - buried);
    if (!(eyeY > low)) {
      return true;
    }
    const auto boxClear = [&](const auto& self, const float from, const float to, const int halvings) -> bool {
      if (highest(box, from, to) <= towards(low, eyeY, from)) {
        return true;
      }
      const float middle = 0.5f * (from + to);
      return halvings > 0 && self(self, from, middle, halvings - 1) && self(self, middle, to, halvings - 1);
    };
    if (last(low) <= first || boxClear(boxClear, first, last(low), 3)) {
      return false;
    }

    // Then the lines of sight from points of its ground.
    const auto steps = [](const float width) {
      return std::clamp(static_cast<int>(std::ceil(width)), 1, 3);
    };
    const int across = steps(box.highX - box.lowX);
    const int down = steps(box.highZ - box.lowZ);
    const float level = std::sqrt(reachX * reachX + reachZ * reachZ);
    for (int point = 0; point < (across + 1) * (down + 1); ++point) {
      const float x = std::lerp(box.lowX, box.highX, static_cast<float>(point % (across + 1)) / across);
      const float z = std::lerp(box.lowZ, box.highZ, static_cast<float>(point / (across + 1)) / down);
      const float y = std::max(box.lowY, ground.Height(x, z) - buried);
      if (!(eyeY > y)) {
        return true;
      }
      const auto lineClear = [&](const auto& self, const float from, const float to) -> bool {
        const float sight = towards(y, eyeY, from);
        if ((to - from) * level <= 1.0f) {
          return ground.Height(towards(x, eyeX, from), towards(z, eyeZ, from)) <= sight;
        }
        if (highest({x, y, z, x, y, z}, from, to) <= sight) {
          return true;
        }
        const float middle = 0.5f * (from + to);
        return self(self, from, middle) && self(self, middle, to);
      };
      if (last(y) > first && !lineClear(lineClear, first, last(y))) {
        return true;
      }
    }
    return false;
  }

  /**
   * Which units of a view are asked in a frame: all of a few, and of many as many in turn, so that a large battle
   * costs no more time. A view's pass then runs until a whole round has found no hidden unit.
   */
  class HiddenUnitsRound
  {
  public:
    static constexpr std::size_t kUnitsPerFrame = 64U;

    /**
     * Whether the `index`-th unit of the view is asked in this frame.
     */
    [[nodiscard]] bool Asks(
      const std::size_t index
    ) const noexcept
    {
      return index >= mNext && index - mNext < kUnitsPerFrame;
    }

    /**
     * The frame's units are through: `count` of them, one of those asked `hidden`. Whether the pass runs.
     */
    [[nodiscard]] bool EndFrame(
      const std::size_t count,
      const bool hidden
    ) noexcept
    {
      mNext = mNext + kUnitsPerFrame < count ? mNext + kUnitsPerFrame : 0U;
      const std::size_t round = count / kUnitsPerFrame + 1U;
      mFramesLeft = hidden ? round + 1U : (mFramesLeft > 0U ? mFramesLeft - 1U : 0U);
      return mFramesLeft > 0U;
    }

  private:
    std::size_t mNext = 0U;
    std::size_t mFramesLeft = 0U;
  };
} // namespace moho
