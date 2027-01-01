// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the way back to a FAF match whose games link to each other directly, after the
// player's game crashed or was closed (src/online/RunningMatch.h remembers the match). For the main thread.

#include <expected>
#include <filesystem>
#include <string>

#include "online/RunningMatch.h"

namespace moho
{
  /**
   * What the launcher shows of the match the player fell out of.
   */
  struct SReturnState
  {
    enum class EStage
    {
      None,      ///< no such match
      Waiting,   ///< the seat waits for the player
      Returning, ///< on the way back
      Ended,     ///< the match is over
      Refused,   ///< the match runs, and the player can't come back
    };
    EStage stage = EStage::None;
    std::string why;           ///< Ended, Refused: a sentence for the player; Waiting: why the last try failed, if any
    double secondsLeft = -1.0; ///< how long the match still waits (SeatSecondsLeft); -1 when nobody knows
  };

  /**
   * Where the match the player is in is remembered: beside the game's preferences.
   */
  [[nodiscard]] std::filesystem::path PEERRETURN_MatchFile();

  [[nodiscard]] SReturnState PEERRETURN_State(const scfa::online::RunningMatch& match);
  /**
   * Starts the way back in this game; the error says why it can't. State tells how it goes on.
   */
  [[nodiscard]] std::expected<void, std::string> PEERRETURN_Begin(const scfa::online::RunningMatch& match);
  /**
   * The player doesn't want back: the match's file and the seat's key go.
   */
  void PEERRETURN_GiveUp(const scfa::online::RunningMatch& match);

  /**
   * The other players' games didn't let the player's game in, for `why` (REJOIN_PollSetup). True when the launcher
   * began this return: the player is back in it and it says why, so nothing else has to.
   */
  [[nodiscard]] bool PEERRETURN_SetupFailed(const std::string& why);
} // namespace moho
