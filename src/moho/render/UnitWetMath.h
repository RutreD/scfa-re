// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_UnitWet`, UnitWet.h): how far up a unit the water reached, how long ago each
// height of it came out, how much water runs off it and where that wets the ground. Plain arithmetic without a device,
// for the tests as well. All heights count from the unit's own position along its own upright, so that a unit that
// tilts on a slope keeps them; all times are seconds of the game.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho::unitwet
{
  inline constexpr float kLongestHold = 1.2f; // hollows stay wet this many times as long as the drying time
  inline constexpr float kLongestGap = 2.5f;  // not looked at for longer: what it did meanwhile isn't known
  inline constexpr double kStillRising = 1.5; // seen half out for longer: it has stood there
  inline constexpr double kLeastJump = 0.5;   // less is no step back in time, only an uneven clock
  inline constexpr float kDripFade = 3.5f;    // the drops thin out to a third in this time
  inline constexpr float kDripLast = 14.0f;   // and none falls after this
  inline constexpr std::uint32_t kMostDrops = 320U;
  inline constexpr std::size_t kSpots = 16U; // damp patches of one unit

  /**
   * How a unit stands now: how deep in the water (below 0: over it), and where its lowest and highest points are.
   */
  struct Stance
  {
    float depth = 0.0f;
    float bottom = 0.0f;
    float top = 0.0f;

    [[nodiscard]] float Tall() const noexcept
    {
      return std::max(top - bottom, 0.01f);
    }

    /**
     * The water's surface on the unit itself: its lowest point when it stands clear of the water.
     */
    [[nodiscard]] float Level() const noexcept
    {
      return std::clamp(depth, bottom, std::max(top, bottom));
    }
  };

  [[nodiscard]] inline float Smooth(
    const float from,
    const float to,
    const float value
  ) noexcept
  {
    const float share = std::clamp((value - from) / (to - from), 0.0f, 1.0f);
    return share * share * (3.0f - 2.0f * share);
  }

  /**
   * How much of a unit the water must leave before it counts as coming out: more than waves or a slope move it.
   */
  [[nodiscard]] inline float LeastBand(
    const float tall
  ) noexcept
  {
    return 0.06f + 0.05f * tall;
  }

  /**
   * What is wet on a unit: from the water's surface `level` up to `line`. The line came out `topAge` ago, the lowest
   * wet part `lowAge` ago, and the heights between in between.
   */
  class Wetness
  {
  public:
    /**
     * Moves on to the game's `now` with the unit as it stands there. A pause and the second view of a frame change
     * nothing; a step back in time (a replay) starts over.
     */
    void Advance(
      const Stance& stance,
      const double now,
      const float drySeconds
    ) noexcept
    {
      const float level = stance.Level();
      const float tall = stance.Tall();
      if (mSeenAt < 0.0 || now < mSeenAt - kLeastJump) {
        *this = Wetness{};
        mSeenAt = now;
        StartAt(level, stance);
        return;
      }
      const auto step = static_cast<float>(now - mSeenAt);
      if (step <= 0.0f) {
        return;
      }
      mSeenAt = now;
      if (step > kLongestGap && mLine - mLevel <= LeastBand(tall)) {
        StartAt(level, stance);
        return;
      }
      mShown = std::min(mShown + 2.0f * step, 1.0f);
      if (!mKnown) {
        if (level > mFirst + LeastBand(tall) || level >= stance.top) {
          mKnown = true; // it went in while it was seen
        } else if (now - mFirstAt > kStillRising) {
          mKnown = true; // it stands there, as far as is known
        } else if (level < mFirst - LeastBand(tall)) {
          // First seen half out of the water and still rising: all of it was in there a moment ago.
          mKnown = true;
          mShown = 0.0f;
          mLine = stance.top;
          mTopAge = 1.0f;
        }
      }
      mTopAge += step;
      mLowAge += step;
      // where the water's surface moved along the unit, the part next to it has just been under
      mLowAge *= std::exp(-std::fabs(level - mLevel) / (0.06f * tall));
      mLevel = level;
      const float dry = drySeconds * kLongestHold;
      if (mLevel >= mLine || mLowAge >= dry) {
        mLine = mLevel;
        mTopAge = 0.0f;
        mLowAge = 0.0f;
      } else if (mTopAge > dry) {
        // the top is dry: the line sinks to what still is wet, whose age it takes
        mLine = mLevel + (mLine - mLevel) * (dry - mLowAge) / (mTopAge - mLowAge);
        mTopAge = dry;
      }
    }

    /**
     * How much of its wet look a unit shows, 0..1: none for one that only bobs, all soon after it starts to come out.
     */
    [[nodiscard]] float Strength(
      const float tall
    ) const noexcept
    {
      const float least = LeastBand(tall);
      return Smooth(least, 2.2f * least, mLine - mLevel) * mShown;
    }

    /**
     * Whether the water was over all of it, 0..1: then no uneven line is left at its top.
     */
    [[nodiscard]] float Whole(
      const Stance& stance
    ) const noexcept
    {
      return Smooth(stance.top - 0.15f * stance.Tall(), stance.top - 0.01f * stance.Tall(), mLine);
    }

    /**
     * How much water it has to shed, 0..1: less for one that was in to its knees.
     */
    [[nodiscard]] float Pour(
      const float tall
    ) const noexcept
    {
      return Strength(tall) * std::min((mLine - mLevel) / (0.35f * tall), 1.0f);
    }

    [[nodiscard]] float Line() const noexcept
    {
      return mLine;
    }
    [[nodiscard]] float Level() const noexcept
    {
      return mLevel;
    }
    [[nodiscard]] float TopAge() const noexcept
    {
      return mTopAge;
    }
    [[nodiscard]] float LowAge() const noexcept
    {
      return mLowAge;
    }
    [[nodiscard]] double SeenAt() const noexcept
    {
      return mSeenAt;
    }

  private:
    void StartAt(
      const float level,
      const Stance& stance
    ) noexcept
    {
      mFirst = level;
      mFirstAt = mSeenAt;
      mLevel = level;
      mLine = level;
      mTopAge = 0.0f;
      mLowAge = 0.0f;
      mShown = 1.0f;
      mKnown = level >= stance.top;
    }

    float mLevel = 0.0f;
    float mLine = 0.0f;
    float mTopAge = 0.0f;
    float mLowAge = 0.0f;
    float mFirst = 0.0f; // where the water stood on it when it was first seen
    float mShown = 1.0f; // comes in softly where the look starts at once
    bool mKnown = false; // it was seen going in, or all of it under the water
    double mFirstAt = 0.0;
    double mSeenAt = -1.0;
  };

  /**
   * How many of a unit's drops still fall, 0..1, `age` after the water left it (Drip in UnitWetShader.h).
   */
  [[nodiscard]] inline float Drip(
    const float age
  ) noexcept
  {
    return std::exp(-age / kDripFade) * std::clamp((kDripLast - age) / 3.0f, 0.0f, 1.0f);
  }

  /**
   * The drops a unit has when it has just come out, by its half width and half length. `pixels` is a drop's width on
   * the screen: fewer as it gets under a pixel, none under a fifth of one.
   */
  [[nodiscard]] inline std::uint32_t DropsOf(
    const float halfX,
    const float halfZ,
    const float pixels,
    const float amount
  ) noexcept
  {
    const float seen = std::clamp((pixels - 0.2f) / 0.25f, 0.0f, 1.0f);
    const float drops = (24.0f + 72.0f * (halfX + halfZ)) * seen * std::max(amount, 0.0f);
    return static_cast<std::uint32_t>(std::clamp(drops, 0.0f, static_cast<float>(kMostDrops)));
  }

  /**
   * The size of the draw that a unit with so many drops goes into: each of a draw's units has the same.
   */
  inline constexpr std::array<std::uint32_t, 3> kDropClasses{64U, 128U, kMostDrops};

  [[nodiscard]] inline std::size_t DropClass(
    const std::uint32_t drops
  ) noexcept
  {
    std::size_t index = 0U;
    while (index + 1U < kDropClasses.size() && drops > kDropClasses[index]) {
      ++index;
    }
    return index;
  }

  /**
   * Pixels of a view: the first ones and those after the last.
   */
  struct Area
  {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    [[nodiscard]] std::int64_t Size() const noexcept
    {
      return right > left && bottom > top ? static_cast<std::int64_t>(right - left) * (bottom - top) : 0;
    }

    [[nodiscard]] Area With(
      const Area& other
    ) const noexcept
    {
      return {
        std::min(left, other.left),
        std::min(top, other.top),
        std::max(right, other.right),
        std::max(bottom, other.bottom)
      };
    }
  };

  /**
   * Joins areas where one for both has hardly more pixels than the two: units in a group then cost one pass together.
   */
  inline void JoinAreas(
    std::vector<Area>& areas
  )
  {
    for (std::size_t i = 0U; i < areas.size(); ++i) {
      for (std::size_t j = i + 1U; j < areas.size();) {
        const Area both = areas[i].With(areas[j]);
        if (both.Size() * 4 > (areas[i].Size() + areas[j].Size()) * 5) {
          ++j;
          continue;
        }
        areas[i] = both;
        areas[j] = areas.back();
        areas.pop_back();
        j = i + 1U; // the larger one may take one that stayed
      }
    }
  }

  /**
   * The damp patches a unit that sheds water leaves on the ground it crosses. They belong to it: the oldest goes when
   * it has laid all it may.
   */
  class DampTrail
  {
  public:
    struct Spot
    {
      float x = 0.0f;
      float z = 0.0f;
      float radius = 0.0f;
      float much = 0.0f;    // how wet it got, 0..1
      double laidAt = -1.0; // below 0: none
      double wetAt = 0.0;   // when water last fell on it
    };

    /**
     * Water falls at (`x`, `z`), `much` of it (0..1): on the newest patch while that is within `apart`, else on a new
     * one of `radius`.
     */
    void Wet(
      const float x,
      const float z,
      const float radius,
      const float much,
      const float apart,
      const double now
    ) noexcept
    {
      if (much < 0.08f) {
        return;
      }
      Spot& newest = mSpots[mNewest];
      const float dx = newest.x - x;
      const float dz = newest.z - z;
      if (newest.laidAt >= 0.0 && dx * dx + dz * dz < apart * apart) {
        if (much >= newest.much * 0.6f) {
          newest.wetAt = now;
        }
        newest.much = std::max(newest.much, much);
        return;
      }
      mNewest = newest.laidAt >= 0.0 ? (mNewest + 1U) % kSpots : mNewest;
      mSpots[mNewest] = {.x = x, .z = z, .radius = radius, .much = much, .laidAt = now, .wetAt = now};
    }

    /**
     * How dark a patch is now, 0..1: in within a second, out over the drying time.
     */
    [[nodiscard]] static float Damp(
      const Spot& spot,
      const double now,
      const float drySeconds
    ) noexcept
    {
      if (spot.laidAt < 0.0 || now < spot.laidAt) {
        return 0.0f;
      }
      const float in = Smooth(0.0f, 1.2f, static_cast<float>(now - spot.laidAt));
      const float out = 1.0f - Smooth(0.25f, 1.0f, static_cast<float>(now - spot.wetAt) / std::max(drySeconds, 0.1f));
      return in * out * std::min(1.4f * spot.much, 1.0f);
    }

    [[nodiscard]] const std::array<Spot, kSpots>& Spots() const noexcept
    {
      return mSpots;
    }

    /**
     * Whether any patch still shows.
     */
    [[nodiscard]] bool Any(
      const double now,
      const float drySeconds
    ) const noexcept
    {
      return std::any_of(mSpots.begin(), mSpots.end(), [&](const Spot& spot) {
        return spot.laidAt >= 0.0 && now - spot.wetAt < static_cast<double>(drySeconds);
      });
    }

  private:
    std::array<Spot, kSpots> mSpots{};
    std::size_t mNewest = 0U;
  };
} // namespace moho::unitwet
