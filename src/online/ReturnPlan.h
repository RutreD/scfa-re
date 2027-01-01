// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: how a player comes back to a FAF match whose games link to each other directly,
// as far as it can be said without the game (moho/app/PeerReturn.h does it): whether there is a way back, the
// restarted game's switches, and what its launcher link is told in place of a lobby.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "online/RunningMatch.h"
#include "online/link/LinkWire.h"

namespace scfa::online
{
  enum class ReturnStage
  {
    None,      ///< no match of this player to return to
    Waiting,   ///< the seat waits for the player
    Returning, ///< on the way back
    Ended,     ///< the match is over
    Refused,   ///< the match runs, and the player can't come back
  };

  /**
   * What is known of the match now.
   */
  struct ReturnFacts
  {
    std::string account;     ///< the signed-in player's FAF id; empty while signing in
    bool gamesKnown = false; ///< FAF has sent its list of games to this sign-in
    bool playing = false;    ///< the list has the match as a running game
    bool keyThere = false;   ///< the seat's private key is on this computer
    bool returning = false;  ///< this game is on its way back to it, or in it again
    std::int64_t now = 0;    ///< seconds since 1970; 0: how long the seat waits plays no part
    std::string refused;     ///< why the other players, or FAF, won't have the player back; empty: nobody said so
    std::string failed;      ///< why the last try to come back failed, when another one may work
  };

  struct ReturnAnswer
  {
    ReturnStage stage = ReturnStage::None;
    std::string why; ///< Ended, Refused: a sentence for the player; Waiting: why the last try failed, if any
  };

  /**
   * A match's kRejoinWaitOption as seconds: 300 without one, 0 when the match has no such limit.
   */
  [[nodiscard]] int RejoinWaitSeconds(const std::string& option);
  /**
   * How long the match still waits for the player at `now`: its limit less every absence so far. Every player's game
   * counts the same. 0 once it is used up; -1 when the match has no limit or it isn't known since when the player is
   * away.
   */
  [[nodiscard]] double SeatSecondsLeft(const RunningMatch& match, std::int64_t now);
  /**
   * The player plays again at `now`: the absence that ends is used up for good.
   */
  void EndAbsence(RunningMatch& match, std::int64_t now);

  /**
   * Whether FAF's lists of games tell if the match still runs. The lobby server and the game service each send one as
   * the player signs in, and only one of them has the match: without it, the others get a few seconds after the last
   * one (`listAge` in seconds, below 0 before the first).
   */
  [[nodiscard]] bool GamesKnown(bool playing, double listAge);

  [[nodiscard]] ReturnAnswer DecideReturn(const RunningMatch& match, const ReturnFacts& facts);

  /**
   * Asked each frame of a match: its game has run and is gone. `ran` is the match's own note of the first half.
   */
  [[nodiscard]] bool GameIsGone(bool& ran, bool runs);

  /**
   * What the returning game does otherwise than the first time.
   */
  struct ReturnLocal
  {
    std::uint16_t replayPort = 0; ///< this start's replay relay; 0: no /savereplay
    bool forceRelay = false;      ///< the new ICE session's forceRelay
  };

  /**
   * The match's switches for the restarted game: its own again, with /rejoin and this start's replay port.
   */
  [[nodiscard]] std::vector<std::string> BuildReturnArgs(const RunningMatch& match, const ReturnLocal& local);
  /**
   * /rejoin's list of players, "<FAF id>=<place in the order stream>,...": the first sends the recording.
   */
  [[nodiscard]] std::string ReturnPeers(const RunningMatch& match);
  /**
   * What the game's launcher link gets at once: the ICE servers, who the player is, and the links the lobby once
   * named. The host's comes first, as JoinGame drops the links made before it.
   */
  [[nodiscard]] std::vector<link::LinkMessage>
  ReturnLinkMessages(const RunningMatch& match, const std::string& iceServersJson);

  /**
   * The players' places from the game's RejoinOffer ("<own>", "<id>=<place>,...", and since then the match's
   * kRejoinWaitOption, which the launcher reads from the running game); nothing for another text.
   */
  struct SeatPlaces
  {
    int own = -1;
    std::vector<std::pair<std::int64_t, int>> players;
  };
  [[nodiscard]] std::optional<SeatPlaces> ReadRejoinOffer(const link::LinkMessage& message);

  /**
   * The private key of `player`'s seat in match `uid` (/rejoinkeyfile), in `folder`: one file for each match.
   */
  [[nodiscard]] std::filesystem::path
  SeatKeyFile(const std::filesystem::path& folder, const std::string& uid, const std::string& player);
  /**
   * Removes the keys of matches long over: every key file in `folder` older than a day but `keep`.
   */
  void DropOldSeatKeys(const std::filesystem::path& folder, const std::filesystem::path& keep);
} // namespace scfa::online
