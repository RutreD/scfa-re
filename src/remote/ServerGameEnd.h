// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace scfa::remote
{
  /**
   * How a game on a game server ended for this end of the link.
   */
  enum class EServerGameEnd : std::uint8_t
  {
    /**
     * It runs, or the link is still being won back.
     */
    None,
    /**
     * The server closed the game's link for good and said why.
     */
    Closed,
    /**
     * The link is lost and isn't tried again; the server may still run the game.
     */
    Lost,
  };

  inline constexpr std::string_view kGameDone = "the game is done";
  inline constexpr std::string_view kGameStopped = "the game stopped";
  inline constexpr std::string_view kGameStoppedBy = "stopped by ";

  /**
   * The words a server closes its game with (`ESeatMessage::Closing`): the fault itself when one ended it.
   */
  [[nodiscard]] inline std::string ClosingWords(
    const bool ended,
    const std::string& error,
    const std::string& stoppedBy
  )
  {
    if (ended) {
      return std::string(kGameDone);
    }
    if (!error.empty()) {
      return error;
    }
    return stoppedBy.empty() ? std::string(kGameStopped) : std::string(kGameStoppedBy) + stoppedBy;
  }

  /**
   * Whether those words end the match for good. After a fault its host may still take the game up again: a server that
   * fails before it wrote its result is started once more.
   */
  [[nodiscard]] inline bool ClosedForGood(
    const std::string_view words
  ) noexcept
  {
    return words == kGameDone || words == kGameStopped || words.starts_with(kGameStoppedBy);
  }

  /**
   * Added in our engine implementation: when a player reads that their game's server is gone for good.
   */
  class CServerGameEndRule
  {
  public:
    /**
     * The game's own end, and the score screen with it, comes in the last views: they go first.
     */
    static constexpr std::uint64_t kQuietUs = 3'000'000;
    /**
     * Views that still wait to be shown hold it up for this long at the most.
     */
    static constexpr std::uint64_t kViewsWaitUs = 10'000'000;

    /**
     * Called every frame. `left`: the player ended their game themselves. True once.
     */
    [[nodiscard]] bool Due(
      const EServerGameEnd end,
      const std::uint64_t quietUs,
      const bool viewsWait,
      const bool left
    ) noexcept
    {
      if (mTold || left || end == EServerGameEnd::None || quietUs < (viewsWait ? kViewsWaitUs : kQuietUs)) {
        return false;
      }
      mTold = true;
      return true;
    }

  private:
    bool mTold = false;
  };
} // namespace scfa::remote
