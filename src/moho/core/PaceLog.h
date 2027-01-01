// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <string>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation: called each frame on the main thread; once a minute of a match it returns
   * the frame, sync-beat and sim-tick times (on Linux also the threads' CPU use) for the log, else an empty string.
   */
  [[nodiscard]] std::string PACE_Frame(bool inMatch, float seconds);

  /**
   * Counts one beat's data as taken over on the main thread while it lives.
   */
  class CPaceBeat
  {
  public:
    CPaceBeat() = default;
    CPaceBeat(const CPaceBeat&) = delete;
    CPaceBeat& operator=(const CPaceBeat&) = delete;
    ~CPaceBeat();

  private:
    std::chrono::steady_clock::time_point mStart = std::chrono::steady_clock::now();
  };

  /**
   * Counts one tick of the sim, on its thread.
   */
  void PACE_SimTick(float milliseconds);

  /**
   * For what shows the sim's pace while a game runs: from now on the ticks of the last seconds are kept, or no longer,
   * and what was kept is forgotten. Off, a tick costs one look at a flag.
   */
  void PACE_KeepRecentTicks(bool keep);

  struct SPaceTick
  {
    float mAge = 0.0f;          ///< seconds since it ended
    float mMilliseconds = 0.0f; ///< how long the sim worked on it
  };

  /**
   * Each tick kept that ended in the `seconds` before `now`, oldest first.
   */
  [[nodiscard]] std::vector<SPaceTick> PACE_RecentTicks(float seconds, std::chrono::steady_clock::time_point now);
} // namespace moho
