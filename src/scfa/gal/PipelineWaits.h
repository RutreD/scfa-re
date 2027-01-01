// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// `ren_PipelineWaitLog`: how long a player waits for something drawn for the first time. A draw whose pipeline a worker
// still builds is left out (PipelineDefer.h); this measures from the first frame that lacked it to the first that drew
// with it, which is what the class of the worker's thread changes on a busy processor (issue #1059).

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/PipelineDefer.h"

namespace scfa::gal
{
  /**
   * `ren_PipelineWaitLog`: 1 writes a line for each pipeline that a draw had to wait for; 0 (the default) none.
   */
  inline bool gPipelineWaitLog = false;

  /**
   * The waits of one device's draws (render thread only).
   */
  class PipelineWaits
  {
  public:
    using Clock = std::chrono::steady_clock;

    /**
     * A draw that comes back after more than both of these was out of view meanwhile, which was no wait. The time
     * alone would leave out the longest waits, those with a stalled frame in them.
     */
    static constexpr std::chrono::seconds kOutOfView{1};
    static constexpr std::uint32_t kFramesOutOfView = 30U;

    /**
     * When a draw asked for its pipeline.
     */
    struct Moment
    {
      Clock::time_point time;
      std::uint32_t frame = 0U;
    };

    /**
     * A draw was left out, as its pipeline is not there yet.
     */
    void LeftOut(
      const std::string& key,
      const Moment& now
    )
    {
      const auto [wait, isNew] = mWaiting.try_emplace(key, Wait{now, now});
      if (!isNew && WasOutOfView(wait->second.last, now)) {
        wait->second.first = now;
        ++mOutOfView;
      }
      wait->second.last = now;
    }

    /**
     * A draw has its pipeline: how many milliseconds it had waited, or nothing when it did not.
     */
    std::optional<double> Drawn(
      const std::string& key,
      const Moment& now
    )
    {
      const auto wait = mWaiting.find(key);
      if (wait == mWaiting.end()) {
        return std::nullopt;
      }
      const Wait waited = wait->second;
      mWaiting.erase(wait);
      if (WasOutOfView(waited.last, now)) {
        ++mOutOfView;
        return std::nullopt;
      }
      const double milliseconds = std::chrono::duration<double, std::milli>(now.time - waited.first.time).count();
      ++mCount;
      mTotal += milliseconds;
      mLongest = std::max(mLongest, milliseconds);
      return milliseconds;
    }

    /**
     * The pipeline could not be built, so nothing will be drawn with it.
     */
    void Failed(
      const std::string& key
    )
    {
      mWaiting.erase(key);
    }

    /**
     * Whether anything was noted.
     */
    [[nodiscard]] bool Used() const noexcept
    {
      return !mWaiting.empty() || mCount != 0U || mOutOfView != 0U;
    }
    /**
     * Whether a draw waits for a pipeline.
     */
    [[nodiscard]] bool Any() const noexcept
    {
      return !mWaiting.empty();
    }
    [[nodiscard]] std::uint32_t Count() const noexcept
    {
      return mCount;
    }
    /**
     * Waits that were not counted, as the draw went out of view.
     */
    [[nodiscard]] std::uint32_t OutOfView() const noexcept
    {
      return mOutOfView;
    }
    [[nodiscard]] double Mean() const noexcept
    {
      return mCount == 0U ? 0.0 : mTotal / mCount;
    }
    [[nodiscard]] double Longest() const noexcept
    {
      return mLongest;
    }

  private:
    struct Wait
    {
      Moment first;
      Moment last;
    };

    [[nodiscard]] static bool WasOutOfView(
      const Moment& last,
      const Moment& now
    ) noexcept
    {
      return now.time - last.time > kOutOfView && now.frame - last.frame > kFramesOutOfView;
    }

    std::unordered_map<std::string, Wait> mWaiting;
    std::uint32_t mCount = 0U;
    std::uint32_t mOutOfView = 0U;
    double mTotal = 0.0;
    double mLongest = 0.0;
  };

  /**
   * Notes a draw that is left out for want of its pipeline (render thread).
   */
  inline void NotePipelineMissing(
    PipelineWaits& waits,
    const std::string& key
  )
  {
    if (gPipelineWaitLog) {
      waits.LeftOut(key, {PipelineWaits::Clock::now(), gPipelineFrame});
    } else if (waits.Used()) {
      waits = PipelineWaits{}; // turned off: turned on again, it counts anew
    }
  }

  /**
   * Notes that a draw's pipeline is there, or failed to build; a draw that had waited gets a line in the log.
   */
  inline void NotePipelineBuilt(
    PipelineWaits& waits,
    const std::string& key,
    const bool succeeded,
    const char* const api
  )
  {
    if (!gPipelineWaitLog) {
      if (waits.Used()) {
        waits = PipelineWaits{}; // turned off: turned on again, it counts anew
      }
      return;
    }
    if (!waits.Any()) {
      return;
    }
    if (!succeeded) {
      waits.Failed(key);
      return;
    }
    if (const std::optional<double> waited = waits.Drawn(key, {PipelineWaits::Clock::now(), gPipelineFrame})) {
      scfa::Logf(
        "%s: a draw waited %.1f ms for its pipeline (%u so far: %.1f ms on average, %.1f ms at most; %u went out of "
        "view)",
        api,
        *waited,
        waits.Count(),
        waits.Mean(),
        waits.Longest(),
        waits.OutOfView()
      );
    }
  }
} // namespace scfa::gal
