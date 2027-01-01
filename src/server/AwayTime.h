// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

// Added in our engine implementation, dedicated server: how long a player was away from a match, all absences
// together. An absence runs from the last word of the player's game until the player plays again: receiving the game
// and loading it count too.

namespace scfa::server
{
  class CAwayTime
  {
  public:
    /**
     * What a player who is on the way back when the time runs out gets on top, once in a match.
     */
    static constexpr std::uint64_t kGraceUs = 60'000'000u;

    /**
     * The link is gone; the player's game was last heard at `heardUs`. An absence that runs goes on.
     */
    void Lost(
      const std::uint64_t heardUs
    ) noexcept
    {
      mSince = mSince.value_or(heardUs);
      mLinked = false;
    }

    /**
     * The link stands again; the player's game still has to get the match and load it.
     */
    void Linked() noexcept
    {
      mLinked = mSince.has_value();
    }

    void Playing(
      const std::uint64_t nowUs
    ) noexcept
    {
      mUsedUs = UsedUs(nowUs);
      mSince.reset();
      mLinked = false;
      mGraceUntilUs.reset();
    }

    [[nodiscard]] bool Away() const noexcept
    {
      return mSince.has_value();
    }

    [[nodiscard]] bool OnTheWayBack() const noexcept
    {
      return mLinked;
    }

    [[nodiscard]] std::uint64_t UsedUs(
      const std::uint64_t nowUs
    ) const noexcept
    {
      return mUsedUs + (mSince && nowUs > *mSince ? nowUs - *mSince : 0u);
    }

    /**
     * What is left of `limitSeconds`.
     */
    [[nodiscard]] double LeftSeconds(
      const double limitSeconds,
      const std::uint64_t nowUs
    ) const noexcept
    {
      return std::max(0.0, limitSeconds - static_cast<double>(UsedUs(nowUs)) * 1e-6);
    }

    /**
     * Whether the player has to go now. `heard`: the returning game still says something.
     */
    [[nodiscard]] bool RanOut(
      const double limitSeconds,
      const std::uint64_t nowUs,
      const bool heard
    ) noexcept
    {
      if (!mSince || LeftSeconds(limitSeconds, nowUs) > 0.0) {
        return false;
      }
      if (!mLinked || !heard) {
        return true;
      }
      if (!mGraceGiven) {
        mGraceGiven = true;
        mGraceUntilUs = nowUs + kGraceUs;
      }
      return !mGraceUntilUs || nowUs >= *mGraceUntilUs;
    }

  private:
    std::uint64_t mUsedUs = 0;           // the absences that are over
    std::optional<std::uint64_t> mSince; // the one that runs
    bool mLinked = false;                // in it: the link stands again
    bool mGraceGiven = false;
    std::optional<std::uint64_t> mGraceUntilUs;
  };
} // namespace scfa::server
