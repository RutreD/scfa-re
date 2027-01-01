// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

// Added in our engine implementation, server mode: the sim's tick from the server's beats. The server counts a beat
// whether the sim ticked in it or not (a pause, the game over), and the session's game tick is the sim's: the beat less
// the beats the game stood (wire/BeatState.h). The view buffer keeps counting beats (InterpBuffer.h).
//
// Pure logic with no engine types, so the unit tests run the code the game client does.

namespace scfa::remote::client
{
  class CGameTick
  {
  public:
    struct SStamp
    {
      std::int32_t tick = 0; // `SSyncData::mCurTick`
      bool advanced = true;  // `SSyncData::mAdvanced`
    };

    /**
     * A view's beat: `stood` as the server said it, or -1. A server that doesn't say: each unticked beat this client
     * sees is counted, save the game's first (beat 0, at tick 0 before the sim has run).
     */
    void OnView(
      const std::int32_t beat,
      const bool ticked,
      const std::int32_t stood
    ) noexcept
    {
      if (stood >= 0) {
        mStood = stood;
      } else if (!ticked && beat > 0) {
        ++mStood;
      }
    }
    /**
     * The sim's tick of `beat`, by what the last view said.
     */
    [[nodiscard]] std::int32_t Of(
      const std::int32_t beat
    ) const noexcept
    {
      return beat - mStood;
    }
    /**
     * A packet the view buffer stamped: ticks never go back, and a beat the game stood in, or one whose tick was shown
     * already (made up before a pause), gets no display time.
     */
    [[nodiscard]] SStamp Stamp(
      const std::int32_t displayTick,
      const bool advanced
    ) noexcept
    {
      const std::int32_t tick = std::max(Of(displayTick), mLast);
      const SStamp stamp{tick, advanced && tick > mLast};
      mLast = tick;
      return stamp;
    }

  private:
    std::int32_t mStood = 0;
    std::int32_t mLast = -1; // the last tick stamped
  };
} // namespace scfa::remote::client
