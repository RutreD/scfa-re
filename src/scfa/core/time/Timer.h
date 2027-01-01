// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/Platform.h"

namespace scfa::time
{
  /**
   * GUARDED(platform): what measures, waits or draws asks this clock, and nothing of the game follows from it.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
   * - **Differs:** each system has clocks of its own, with other steps, and some go back when the time is set.
   * - **Right:** a clock that only goes forward.
   * - **Use:** scfa::time::Timer. In a file of the simulation the line with this address stands before it.
   * - **Never:** a decision of the simulation by it: the number of the tick says how late it is in the game.
   * - **Test:** ScfaTimer.GetCycleNeverGoesBack
   */
  class Timer
  {
  public:
    LONGLONG mTime;

    /**
     * Captures the current monotonic cycle counter as the timer baseline.
     */
    Timer();

    /**
     * Replaces the timer baseline with the current monotonic cycle counter.
     */
    void Reset();
    /**
     * Returns elapsed cycle count since last stored timestamp and updates the timer baseline.
     */
    LONGLONG ElapsedCyclesAndReset();
    /**
     * Returns elapsed cycle count since the timer baseline without mutating state.
     */
    LONGLONG ElapsedCycles() const;
    LONGLONG ElapsedMicroseconds() const;
    /**
     * Returns elapsed wall-clock time in seconds since the timer baseline.
     */
    float ElapsedSeconds() const;
    /**
     * Returns elapsed wall-clock time in milliseconds since the timer baseline.
     */
    float ElapsedMilliseconds() const;
  };

  /**
   * Returns a monotonic process cycle value derived from
   * `QueryPerformanceCounter`, clamped to never move backward.
   */
  LONGLONG GetCycle();

  /**
   * Converts performance-counter cycles to microseconds using cached
   * frequency state.
   */
  LONGLONG CyclesToMicroseconds(LONGLONG cycles);

  /**
   * Converts performance-counter cycles to milliseconds.
   */
  float CyclesToMilliseconds(LONGLONG cycles);

  /**
   * Converts performance-counter cycles to seconds.
   */
  float CyclesToSeconds(LONGLONG cycles);
  /**
   * Returns process-wide system timer singleton with one-time baseline initialization.
   */
  Timer const& GetSystemTimer();

  /**
   * Converts microseconds to performance-counter cycles.
   */
  LONGLONG MicrosecondsToCycles(LONGLONG microseconds);

  /**
   * Converts milliseconds to performance-counter cycles.
   */
  LONGLONG MillisecondsToCycles(float milliseconds);

  /**
   * Converts seconds to performance-counter cycles.
   */
  LONGLONG SecondsToCycles(float seconds);
} // namespace scfa::time
