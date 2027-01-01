// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

#include "moho/math/Vector3.h"

namespace scfa::remote::client
{
  /**
   * A led own unit this tick: its place in the data, and how far the screen shows it from there.
   */
  struct SLedOffset
  {
    moho::math::Vector3f dataPos{};
    moho::math::Vector3f offset{};
  };

  /**
   * Added in our engine implementation (docs/servers/CLIENT_SERVER.md "Own units on the client"): where an own shot is
   * drawn while its unit is led. A shot is made where the server has the unit that fired it, beats behind where the
   * screen shows that unit, so it would leave from behind the muzzle drawn. A new shot takes the lead of the led own
   * unit nearest to where it appeared (the one that fired it), and the lead fades over a fade time: the shot leaves the
   * drawn muzzle and is on its real path, and at its real target, from then on.
   */
  class CShotLead
  {
  public:
    /**
     * A shot further than this from every led unit's place in the data isn't taken as theirs.
     */
    static constexpr float kFiredWithin = 12.0f;

    /**
     * The shot appeared at `at`: takes the lead of the nearest led unit. Returns whether one was near.
     */
    bool Start(
      const moho::math::Vector3f& at,
      const std::span<const SLedOffset> units
    ) noexcept
    {
      float best = kFiredWithin * kFiredWithin;
      bool found = false;
      for (const SLedOffset& unit : units) {
        const moho::math::Vector3f d = unit.dataPos - at;
        const float distance = d.x * d.x + d.y * d.y + d.z * d.z;
        if (distance < best) {
          best = distance;
          mOffset = unit.offset;
          found = true;
        }
      }
      return found;
    }

    /**
     * One more shown tick.
     */
    void Advance() noexcept
    {
      ++mTicks;
    }

    /**
     * The shift of the shot's place this tick (`ago` 0) or the tick before (`ago` 1), fading over `fadeTicks`.
     */
    [[nodiscard]] moho::math::Vector3f Shift(
      const float fadeTicks,
      const std::int32_t ago = 0
    ) const noexcept
    {
      const std::int32_t ticks = std::max(0, mTicks - ago);
      const float left = fadeTicks > 0.0f ? std::max(0.0f, 1.0f - static_cast<float>(ticks) / fadeTicks) : 0.0f;
      return mOffset * left;
    }

    [[nodiscard]] bool Faded(
      const float fadeTicks
    ) const noexcept
    {
      return static_cast<float>(mTicks) >= fadeTicks;
    }

    std::int32_t lastBeat = 0; // the beat it was last in a packet

  private:
    moho::math::Vector3f mOffset{};
    std::int32_t mTicks = 0;
  };
} // namespace scfa::remote::client
