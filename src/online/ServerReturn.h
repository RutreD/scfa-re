// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: whether the player can go back to a match on one of our servers that their game
// fell out of, as the control services' lists tell it.

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "online/ControlService.h"
#include "online/RunningMatch.h"

namespace scfa::online
{
  /**
   * What one control service has told so far.
   */
  struct ServerListing
  {
    bool known = false; ///< its whole list came on the connection that is open now
    std::vector<ServerRoom> lobbies;
    std::vector<ServerHost> hosts;
    std::vector<PlayerGame> games;
  };

  /**
   * A match on our servers, for the player who fell out of it.
   */
  struct ServerReturn
  {
    enum class Stage
    {
      Unknown, ///< not known yet: the service or its host hasn't answered
      Waiting, ///< the match runs and the player's seat is theirs
      Ended,
      Refused, ///< the match runs without the player's seat
    };
    Stage stage = Stage::Unknown;
    std::string why;                ///< Ended, Refused: a sentence for the player
    std::optional<ServerRoom> room; ///< the match in the list, when it is there
  };

  /**
   * The start of the key of a match on another player's PC; the rest is its id in the service's list of games.
   */
  inline constexpr const char* kPlayerGameKey = "player/";

  /**
   * Reads the lists for one match. A lobby that is missing counts as ended only after its host has answered without it
   * for a few seconds: after a restart of the service the hosts' lobbies come in one after another. A match on another
   * player's PC is over once every service has answered without it for as long.
   */
  class ServerReturnWatch
  {
  public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds kMissingFor{4};

    [[nodiscard]] ServerReturn
    Look(const RunningMatch& match, const std::vector<ServerListing>& listings, Clock::time_point now);

  private:
    std::string mKey;
    std::optional<Clock::time_point> mMissingSince;
  };

  /**
   * Seconds the server still keeps the player's seat; -1 while it isn't counting or doesn't say.
   */
  [[nodiscard]] double SeatSecondsLeft(const ServerRoom& room, std::chrono::steady_clock::time_point now);
} // namespace scfa::online
