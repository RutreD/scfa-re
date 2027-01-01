// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho::water
{
  /**
   * Added in our engine implementation (ren_WaterSimRest): which view of a frame moves the waves, and whether they move
   * at all while no view shows water. Out of sight they run on, first as ever, then with nothing pushing them, until
   * what hulls and hits left has faded; then they stand still with their clock, and go on from there when seen again.
   */
  class WaterRest
  {
  public:
    enum class Phase
    {
      Running, // as ever
      Fading,  // the waves move, and nothing new pushes them
      Still,   // nothing moves
    };

    /**
     * Seconds of the water's own time out of sight. A look away of two seconds changes nothing, and after eight more
     * about a twentieth of the foam of a wake is left (kFoamKept a step).
     */
    static constexpr float kPushed = 2.0f;
    static constexpr float kFading = 8.0f;

    void BeginFrame()
    {
      mLargeShowedLast = mLargeShows;
      mSmallShowedLast = mSmallShows;
      mLargeShows = false;
      mSmallShows = false;
      mTaken = false;
    }

    /**
     * A view asks for the frame: the first large one that shows water gets it, or any large one where none does.
     */
    [[nodiscard]] bool Take(
      const bool large,
      const bool shows
    )
    {
      (large ? mLargeShows : mSmallShows) |= shows;
      if (!large || mTaken || (!shows && mLargeShowedLast)) {
        return false;
      }
      mTaken = true;
      mSeen = shows || mSmallShowedLast;
      if (mSeen) {
        mUnseen = 0.0f;
      }
      return true;
    }

    /**
     * The water's time went on by this much in the frame that was taken.
     */
    void Pass(
      const float seconds
    )
    {
      if (!mSeen) {
        mUnseen += seconds;
      }
    }

    [[nodiscard]] Phase Now() const
    {
      return mUnseen < kPushed ? Phase::Running : mUnseen < kPushed + kFading ? Phase::Fading : Phase::Still;
    }

    /**
     * Whether the frame needs no step: the waves stand still, or the game is `paused` and no view shows them.
     */
    [[nodiscard]] bool Stands(
      const bool paused
    ) const
    {
      return Now() == Phase::Still || (paused && !mSeen);
    }

  private:
    float mUnseen = 0.0f;
    bool mSeen = true;
    bool mTaken = false;
    bool mLargeShows = false;
    bool mSmallShows = false;
    bool mLargeShowedLast = false;
    bool mSmallShowedLast = false;
  };
} // namespace moho::water
