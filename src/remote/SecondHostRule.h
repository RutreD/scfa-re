// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace scfa::remote
{
  /**
   * Added in our engine implementation (issue #721): when a game carried by a simulating player leaves a silent host
   * for the second one that serves it. Silence counts only while this end reads its link: after a stall of the
   * game's thread nothing was read, which says nothing about the host.
   */
  class CSecondHostRule
  {
  public:
    /**
     * Longer than this between two checks, and the time before the later one doesn't count as silence.
     */
    static constexpr std::uint64_t kCheckGapUs = 500'000;

    /**
     * Called whenever the link is read. `sinceReceivedUs`: since the link last got anything; `linkUp`: connected or
     * connecting; `afterUs`: the silence that makes a host gone, 0 for never. True once when the game should go on
     * with the other host, which then gets the same time before the game goes back.
     */
    [[nodiscard]] bool Due(
      const std::uint64_t nowUs,
      const std::uint64_t sinceReceivedUs,
      const bool linkUp,
      const bool connected,
      const std::uint64_t afterUs
    ) noexcept
    {
      if (!mChecked || nowUs - mLastCheckUs > kCheckGapUs) {
        mSilenceFromUs = nowUs;
      }
      mChecked = true;
      mLastCheckUs = nowUs;
      mEverConnected = mEverConnected || connected;
      if (!mEverConnected || !linkUp || afterUs == 0u) {
        return false;
      }
      const std::uint64_t silentUs = std::min(sinceReceivedUs, nowUs - mSilenceFromUs);
      if (silentUs <= afterUs || (mChanged && nowUs - mChangedAtUs <= afterUs)) {
        return false;
      }
      mChanged = true;
      mChangedAtUs = nowUs;
      return true;
    }

  private:
    bool mChecked = false;
    bool mEverConnected = false;
    bool mChanged = false;
    std::uint64_t mLastCheckUs = 0;
    std::uint64_t mSilenceFromUs = 0;
    std::uint64_t mChangedAtUs = 0;
  };
} // namespace scfa::remote
