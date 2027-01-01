// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// How the map environment (Environment.h) gets from one wish to the next without a jump: a number that glides to a new
// one, and the hour of the day on its way to an hour that was picked. Both start and end slowly and take a new wish on
// their way without a corner. Pure arithmetic, so tests/environment/GlideTests.cpp can run it without a game.

#include <algorithm>
#include <cmath>

namespace moho::environment
{
  /**
   * What is left of a way, pulled to 0 as a weight on a damped spring: a hundredth of it is left after `seconds`.
   */
  struct Remainder
  {
    float left = 0.0f;
    float speed = 0.0f; // a second

    [[nodiscard]] bool Any() const noexcept
    {
      return left != 0.0f || speed != 0.0f;
    }

    /**
     * Moves on by `step` seconds; under `enough` it is over. It never swings past 0.
     */
    void Shrink(
      const float step,
      const float seconds,
      const float enough
    ) noexcept
    {
      if (seconds <= 0.0f || !Any()) {
        *this = Remainder{};
        return;
      }
      const float pull = 6.64f / seconds; // (1 + 6.64) e^-6.64 is a hundredth
      const float fade = std::exp(-pull * step);
      const float push = speed + pull * left;
      const float before = left;
      left = (before + push * step) * fade;
      speed = (speed - pull * push * step) * fade;
      if (before * left < 0.0f || (std::fabs(left) < enough && std::fabs(speed) < enough * pull)) {
        *this = Remainder{};
      }
    }
  };

  /**
   * A number that glides to what is asked of it. The first one asked counts at once.
   */
  class Glide
  {
  public:
    /**
     * One frame of `step` seconds towards `wish`, which takes `seconds` to reach (0: at once).
     */
    float To(
      const float wish,
      const float step,
      const float seconds
    ) noexcept
    {
      if (!mSet || seconds <= 0.0f || !std::isfinite(mWish + mRest.left)) {
        mSet = true;
        mRest = Remainder{};
      } else {
        mRest.left += mWish - wish;
        mRest.Shrink(step, seconds, 1.0e-4f * std::max(1.0f, std::fabs(wish)));
      }
      mWish = wish;
      return Now();
    }

    [[nodiscard]] float Now() const noexcept
    {
      return mWish + mRest.left;
    }

  private:
    float mWish = 0.0f;
    Remainder mRest;
    bool mSet = false;
  };

  /**
   * The hour shown, while it travels to an hour that was picked. An hour that runs by itself is followed without delay.
   */
  class HourTravel
  {
  public:
    /**
     * One frame of `step` seconds. `hour` is the hour to show, `picked` says that it is not the next moment of the day
     * shown so far. The way there is the shorter one round the clock and takes `seconds` (0: at once).
     */
    float To(
      const float hour,
      const bool picked,
      const float step,
      const float seconds
    ) noexcept
    {
      if (picked) {
        mRest.left = ShortWay(mShown - hour);
      }
      mRest.Shrink(step, seconds, 0.002f);
      mShown = Wrap(hour + mRest.left);
      return mShown;
    }

    [[nodiscard]] bool Travels() const noexcept
    {
      return mRest.Any();
    }

  private:
    [[nodiscard]] static float Wrap(
      const float hour
    ) noexcept
    {
      const float wrapped = hour - 24.0f * std::floor(hour / 24.0f);
      return wrapped < 24.0f ? wrapped : 0.0f;
    }

    /**
     * From -12 up to 12: half a day away the hour goes forward.
     */
    [[nodiscard]] static float ShortWay(
      const float hours
    ) noexcept
    {
      return Wrap(hours + 12.0f) - 12.0f;
    }

    float mShown = 12.0f;
    Remainder mRest;
  };
} // namespace moho::environment
