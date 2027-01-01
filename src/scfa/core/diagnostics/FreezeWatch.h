// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

/**
 * Added in our engine implementation: a report of what every thread does when the game's window stops responding in a
 * match (`scfa_freeze_<time>.txt` beside the exe). A freeze leaves nothing in the log, and it rarely happens twice.
 */
namespace scfa::diag
{
  /**
   * Console variable `dbg_FreezeReportSeconds`: how long the window may stand still before the report; 0 = never.
   */
  inline int dbg_FreezeReportSeconds = 10;

  /**
   * Decides from one look a second whether the window stands still. Only the watching thread uses it.
   */
  class FreezeJudge
  {
  public:
    enum class Verdict
    {
      Fine,
      Frozen,    ///< to be reported now, once for each freeze
      Recovered, ///< frames go on after a reported freeze
    };

    /**
     * So many freezes of one run get a report.
     */
    static constexpr int kMaxReports = 3;

    /**
     * One look. It counts looks and not time, so a PC that slept for an hour has not frozen for one.
     *
     * @param frames how many frames the window's thread has begun
     * @param watched a match is played, and no debugger holds the program
     * @param limit looks without a new frame until a freeze, 0 = never
     * @param windowAnswers asked only past the limit: a window that is dragged draws no frame but answers
     */
    template <typename WindowAnswers>
    [[nodiscard]] Verdict Look(
      const std::uint64_t frames,
      const bool watched,
      const int limit,
      WindowAnswers&& windowAnswers
    )
    {
      if (frames != mFrames) {
        mFrames = frames;
        mSilent = 0;
        const bool recovered = mReported;
        mReported = false;
        return recovered ? Verdict::Recovered : Verdict::Fine;
      }
      if (!watched || limit <= 0) {
        if (!mReported) {
          mSilent = 0;
        }
        return Verdict::Fine;
      }
      ++mSilent;
      if (mReported || mSilent < limit || mReports >= kMaxReports || windowAnswers()) {
        return Verdict::Fine;
      }
      mReported = true;
      ++mReports;
      return Verdict::Frozen;
    }

    /**
     * Looks since the last new frame.
     */
    [[nodiscard]] int Silent() const noexcept
    {
      return mSilent;
    }

  private:
    std::uint64_t mFrames = 0;
    int mSilent = 0;
    int mReports = 0;
    bool mReported = false;
  };

  /**
   * Starts the watching thread. Called by the thread that owns the window; Windows only, elsewhere nothing.
   */
  void StartFreezeWatch();

  /**
   * Ends the watching thread and waits for it.
   */
  void StopFreezeWatch();

  /**
   * The window's thread begins a frame. `window` is its HWND; only a match is watched.
   */
  void FreezeWatchFrame(void* window, bool inMatch) noexcept;
} // namespace scfa::diag
