// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Added in our engine implementation (ren_ShieldRipples): the geometry of a wave on a shield dome that carries on into
// a dome overlapping it. No engine types, so the tests build it alone.

namespace moho::shieldripple
{
  struct Ball
  {
    float center[3];
    float radius;
  };

  [[nodiscard]] inline float Dot(
    const float (&a)[3],
    const float (&b)[3]
  ) noexcept
  {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  }

  /**
   * Makes `v` one long; false, and `v` untouched, when it has no length to speak of.
   */
  [[nodiscard]] inline bool Normalize(
    float (&v)[3]
  ) noexcept
  {
    const float length = std::sqrt(Dot(v, v));
    if (!(length > 1.0e-6f)) {
      return false;
    }
    for (float& part : v) {
      part /= length;
    }
    return true;
  }

  /**
   * How large the wave of a hit is, 0 to 1, by the damage the shield took from it: 0 at 10 and less, 1 at 5000 and
   * more, by the damage's logarithm between, so a rifle, a tank and a heavy shell each look their size. Damage below 0
   * is not known and gives a middling wave.
   */
  [[nodiscard]] inline float WaveSize(
    const float damage
  ) noexcept
  {
    constexpr float kLeast = 10.0f;
    constexpr float kMost = 5000.0f;
    if (!(damage >= 0.0f)) {
      return 0.4f;
    }
    return std::clamp(std::log(std::max(damage, kLeast) / kLeast) / std::log(kMost / kLeast), 0.0f, 1.0f);
  }

  /**
   * The most game ticks between two looks at a dome's health for a drop between them to count as a hit's damage.
   */
  inline constexpr std::int32_t kLongestGap = 5;

  /**
   * The tick a drop in a dome's health, seen in tick `now`, is lost in, when the health was last looked at in tick
   * `last`. Looked at every tick, that is `now`. After a few ticks without a look (a slow frame, a fast game) the
   * drop is that of the ticks between, whose impacts show now: the tick before `now`. Below 0: not looked at for
   * longer than that, or not in this game, so it is no hit's damage.
   */
  [[nodiscard]] inline std::int32_t LossTick(
    const std::int32_t last,
    const std::int32_t now
  ) noexcept
  {
    const std::int32_t gap = now - last;
    if (last < 0 || gap < 0 || gap > kLongestGap) {
      return -1;
    }
    return gap >= 2 ? now - 1 : now;
  }

  /**
   * What a dome's health lost in the last few game ticks, kept tick by tick. The game lowers the health when a hit
   * lands and shows the hit's impact a tick later, so an impact's damage is what was lost before the tick it shows in.
   */
  struct LostHealth
  {
    float lost[4] = {};
    std::int32_t at[4] = {-1000, -1000, -1000, -1000}; // the tick each amount was lost in

    void Add(
      const std::int32_t tick,
      const float amount
    ) noexcept
    {
      const std::size_t slot = static_cast<std::size_t>(tick) & 3U;
      if (at[slot] != tick) {
        at[slot] = tick;
        lost[slot] = 0.0f;
      }
      lost[slot] += amount;
    }

    /**
     * Takes what was lost in the `ticks` ticks before `now`, and forgets what is older. What was lost in `now` itself
     * stays for the impacts of the next tick; it is taken, with `sameTick` set, only when nothing older is there.
     */
    [[nodiscard]] float Take(
      const std::int32_t now,
      const std::int32_t ticks,
      bool& sameTick
    ) noexcept
    {
      float before = 0.0f;
      float thisTick = 0.0f;
      for (std::size_t slot = 0U; slot < 4U; ++slot) {
        const std::int32_t age = now - at[slot];
        if (age == 0) {
          thisTick += lost[slot];
          continue;
        }
        if (age > 0 && age <= ticks) {
          before += lost[slot];
        }
        lost[slot] = 0.0f;
      }
      sameTick = !(before > 0.0f) && thisTick > 0.0f;
      if (sameTick) {
        lost[static_cast<std::size_t>(now) & 3U] = 0.0f;
        return thisTick;
      }
      return before;
    }
  };

  /**
   * The game's own test for shields that share a hit: the middles closer than the two radii together.
   */
  [[nodiscard]] inline bool Overlap(
    const Ball& a,
    const Ball& b
  ) noexcept
  {
    const float apart[3] = {b.center[0] - a.center[0], b.center[1] - a.center[1], b.center[2] - a.center[2]};
    const float both = a.radius + b.radius;
    return Dot(apart, apart) < both * both;
  }

  /**
   * The way along a ball's surface between two directions from its middle (each one long).
   */
  [[nodiscard]] inline float Arc(
    const float (&a)[3],
    const float (&b)[3],
    const float radius
  ) noexcept
  {
    return radius * std::acos(std::clamp(Dot(a, b), -1.0f, 1.0f));
  }

  /**
   * Where a wave that starts on `source` at `hit` (a direction from its middle, one long) enters `other`: the point of
   * the circle the two surfaces share that is nearest to the hit, as a direction from `other`'s middle, and the way the
   * wave has run on `source` by then. With one ball inside the other there is no such circle; the wave then enters at
   * `other`'s point nearest to the hit, after the straight way there. False when the two don't overlap.
   */
  [[nodiscard]] inline bool Entry(
    const Ball& source,
    const float (&hit)[3],
    const Ball& other,
    float (&entry)[3],
    float& run
  ) noexcept
  {
    if (!Overlap(source, other) || !(source.radius > 0.0f) || !(other.radius > 0.0f)) {
      return false;
    }
    float axis[3] = {
      other.center[0] - source.center[0], other.center[1] - source.center[1], other.center[2] - source.center[2]
    };
    const float apart = std::sqrt(Dot(axis, axis));
    const float along = apart > 1.0e-4f
      ? (apart * apart + source.radius * source.radius - other.radius * other.radius) / (2.0f * apart)
      : 0.0f;
    const float ring = source.radius * source.radius - along * along; // the shared circle's radius, squared
    if (!Normalize(axis) || !(ring > 1.0e-6f)) {
      // one inside the other
      const float at[3] = {
        source.center[0] + hit[0] * source.radius - other.center[0],
        source.center[1] + hit[1] * source.radius - other.center[1],
        source.center[2] + hit[2] * source.radius - other.center[2]
      };
      entry[0] = at[0];
      entry[1] = at[1];
      entry[2] = at[2];
      if (!Normalize(entry)) {
        entry[0] = 0.0f;
        entry[1] = 1.0f;
        entry[2] = 0.0f;
      }
      run = std::fabs(std::sqrt(Dot(at, at)) - other.radius);
      return true;
    }
    // the hit's side of the circle; a hit on the line through both middles is as near to all of it, so the top is taken
    const float lean = Dot(hit, axis);
    float outwards[3] = {hit[0] - lean * axis[0], hit[1] - lean * axis[1], hit[2] - lean * axis[2]};
    if (!Normalize(outwards)) {
      outwards[0] = -axis[1] * axis[0];
      outwards[1] = 1.0f - axis[1] * axis[1];
      outwards[2] = -axis[1] * axis[2];
      if (!Normalize(outwards)) {
        outwards[0] = 1.0f;
        outwards[1] = 0.0f;
        outwards[2] = 0.0f;
      }
    }
    const float across = std::sqrt(ring);
    float onSource[3];
    for (int i = 0; i < 3; ++i) {
      const float point = source.center[i] + along * axis[i] + across * outwards[i];
      onSource[i] = point - source.center[i];
      entry[i] = point - other.center[i];
    }
    if (!Normalize(onSource) || !Normalize(entry)) {
      return false;
    }
    run = Arc(hit, onSource, source.radius);
    return true;
  }
} // namespace moho::shieldripple
