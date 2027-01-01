// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (replay timeline): how far apart the keyframes the viewer saves itself are.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace moho
{
  /**
   * The keyframe the viewer last saved itself: when it was asked for and how long the save took. A save stops the
   * viewer's sim until it is written, so the next keyframe waits until that is at most 5% of the time.
   */
  struct SReplayKeyframePacing
  {
    using Clock = std::chrono::steady_clock;

    /**
     * 5%: from the start of one save to the next is at least twenty times as long as the save took.
     */
    static constexpr int kTimePerSaveTime = 20;
    /**
     * At normal speed.
     */
    static constexpr int kTicksPerSecond = 10;

    Clock::time_point asked{};
    double seconds = 0.0;

    /**
     * Ticks from the last keyframe to the next: `configured`, or more after a slow save, the 5% at normal speed.
     */
    [[nodiscard]] std::int32_t MinimumTicks(
      const std::int32_t configured
    ) const
    {
      return std::max(configured, static_cast<std::int32_t>(seconds * (kTicksPerSecond * kTimePerSaveTime)));
    }

    /**
     * Whether the next keyframe waits for the time as well, the 5% at any speed, unless that would leave more than
     * `mostTicks` without one.
     */
    [[nodiscard]] bool TooSoon(
      const Clock::time_point now,
      const std::int32_t ticksSinceLast,
      const std::int32_t mostTicks
    ) const
    {
      return ticksSinceLast < mostTicks && now - asked < std::chrono::duration<double>(seconds * kTimePerSaveTime);
    }
  };
} // namespace moho
