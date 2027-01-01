// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

#include "moho/render/FrameRateRules.h"

/**
 * Added in our engine implementation (issue #1355): what a benchmark says about the frames it counted. Numbers alone,
 * so tests/render/FrameTimesTests.cpp holds them without a window. The slowest frames and the limit are named by the
 * rules of the performance panel, so the two never disagree.
 */
namespace moho::benchmark
{
  struct Result
  {
    std::size_t frames = 0U;
    double seconds = 0.0;
    double fps = 0.0;        ///< frames by seconds
    double lowFps = 0.0;     ///< what 99 % of the frames reach
    double longestMs = 0.0;  ///< the longest frame
    double cardWait = -1.0;  ///< the share of the time spent waiting for the card; below 0: not measured
    double worldShare = 1.0; ///< the share of each side the world was drawn at, on average
  };

  /**
   * The frames of one scene.
   */
  class FrameTimes
  {
  public:
    /**
     * @param frameMs How long the frame took; one that is no time at all is left out.
     * @param cardWaitMs How much of it the game waited for the card; below 0: not measured.
     * @param worldShare The share of each side the world was drawn at.
     */
    void Add(
      const float frameMs,
      const float cardWaitMs,
      const float worldShare
    )
    {
      if (!(frameMs > 0.0f) || !std::isfinite(frameMs)) {
        return;
      }
      mFramesMs.push_back(frameMs);
      mWorldShares += worldShare;
      if (cardWaitMs >= 0.0f && std::isfinite(cardWaitMs)) {
        mCardWaitMs += std::min(cardWaitMs, frameMs);
        mWaitKnownMs += frameMs;
      }
    }

    [[nodiscard]] Result Summary() const
    {
      Result result;
      result.frames = mFramesMs.size();
      if (mFramesMs.empty()) {
        return result;
      }
      const double totalMs = std::accumulate(mFramesMs.begin(), mFramesMs.end(), 0.0);
      result.seconds = totalMs / 1000.0;
      result.fps = 1000.0 * static_cast<double>(mFramesMs.size()) / totalMs;
      result.longestMs = std::ranges::max(mFramesMs);
      // the panel names none below 100 frames: the longest one stands for them then
      result.lowFps = framerate::OnePercentLow(mFramesMs).value_or(1000.0 / result.longestMs);
      result.cardWait = mWaitKnownMs > 0.0 ? mCardWaitMs / mWaitKnownMs : -1.0;
      result.worldShare = mWorldShares / static_cast<double>(mFramesMs.size());
      return result;
    }

  private:
    std::vector<float> mFramesMs;
    double mWorldShares = 0.0;
    double mCardWaitMs = 0.0;
    double mWaitKnownMs = 0.0; ///< the time of the frames whose wait was measured
  };

  /**
   * @brief What kept the frame rate from being higher; never the frame rate limit, which a benchmark is without.
   * @param displayHz The refresh rate of a display that may hold the frames, 0 when none does or it isn't known.
   */
  [[nodiscard]] inline framerate::Limit LimitOf(
    const Result& result,
    const double displayHz
  ) noexcept
  {
    // Vertical sync is off while a benchmark runs, but a phone's system can hold the frames to the display anyway. The
    // wait for the display then shows up as one for the card, so this is asked first.
    // Held so, a game that misses every other picture of the display runs at half its rate.
    const auto heldTo = [&result](const double hz) {
      return hz > 0.0 && std::abs(result.fps - hz) <= hz * 0.02;
    };
    if (heldTo(displayHz) || heldTo(displayHz / 2.0)) {
      return framerate::Limit::Display;
    }
    if (result.cardWait < 0.0 || result.frames == 0U) {
      return framerate::Limit::Unknown;
    }
    const double frameMs = 1000.0 / result.fps;
    return framerate::LimitOf(frameMs, 0.0, 0.0, result.cardWait * frameMs);
  }
} // namespace moho::benchmark
