// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the match the player is in, kept in a small file from its start to its proper
// end. After a crash the next start finds the file and can offer the way back.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scfa::online
{
  /**
   * One other player of a match whose games link to each other directly.
   */
  struct RunningMatchPeer
  {
    std::int64_t id = 0; ///< FAF's player id, which the link's messages carry
    std::string login;
    int source = -1;    ///< the player's place in the running game's order stream; -1 until the game said it
    bool offer = false; ///< this side offers the link (the lobby's ConnectToPeer), else it answers
    bool host = false;  ///< the lobby's JoinGame named this player

    bool operator==(const RunningMatchPeer&) const = default;
  };

  /**
   * The match's option for how long a player may be away, in seconds as text; 300 in a match without it.
   */
  inline constexpr const char* kRejoinWaitOption = "ScfaRejoinWait";

  /**
   * What a restarted game needs to know of the match it fell out of.
   */
  struct RunningMatch
  {
    enum class Kind
    {
      Server, ///< on a game server: the server's list gives the join line again
      Peers,  ///< the players' games link to each other: the seat's key and the peers give the way back
    };

    Kind kind = Kind::Server;
    std::string key;     ///< Server: the lobby's key in the launcher's list. Peers: FAF's game number
    std::string account; ///< the signed-in player's FAF id: another account is never asked
    std::string title;
    std::string map;               ///< the map's folder name
    std::int64_t startedUnix = 0;  ///< when the game began, seconds since 1970
    bool put = false;              ///< the player chose "Not now": shown, but not asked again
    std::string featuredMod;       ///< Peers: whose files the match runs on
    std::string login;             ///< Peers: the player's own name in the match
    int source = -1;               ///< Peers: the player's own place in the order stream; -1 until the game said it
    std::string keyFile;           ///< Peers: where the game wrote the seat's private key (/rejoinkeyfile)
    std::vector<std::string> args; ///< Peers: the match's switches (BuildLaunchArgs)
    std::vector<RunningMatchPeer> peers;
    std::int64_t aliveUnix = 0; ///< Peers: when the player was last known to play it; 0: not yet
    int waitLimit = 300;        ///< Peers: the seconds a player may be away in all (kRejoinWaitOption); 0: no such rule
    int awayUsed = 0;           ///< Peers: the seconds used up by the absences the player came back from

    /**
     * True once the game itself said that every player's engine takes a returning player.
     */
    [[nodiscard]] bool CanReturn() const;

    bool operator==(const RunningMatch&) const = default;
  };

  /**
   * `match` as the file's text.
   */
  [[nodiscard]] std::string RunningMatchText(const RunningMatch& match);
  /**
   * The file's text read back; the error for text of another format or without a match's key.
   */
  [[nodiscard]] std::expected<RunningMatch, std::string> ReadRunningMatchText(const std::string& text);

  // The game that writes the file holds a lock beside it until it forgets the match, lets it go, or ends in any way. A
  // second window of the game sees no match while the first one plays it, and can't write over it.

  /**
   * Writes the file whole or not at all, and holds the match; the error when another window plays one.
   */
  [[nodiscard]] std::expected<void, std::string>
  SaveRunningMatch(const std::filesystem::path& file, const RunningMatch& match);
  /**
   * The file's match; nothing when there is no file, it can't be read, or another window plays the match.
   */
  [[nodiscard]] std::optional<RunningMatch> LoadRunningMatch(const std::filesystem::path& file);
  /**
   * The match ended properly, or the player gave the seat up. Another window's match stays.
   */
  void ForgetRunningMatch(const std::filesystem::path& file);
  /**
   * "Not now": the match is shown from now on, but not asked about again.
   */
  void PutRunningMatch(const std::filesystem::path& file);
  /**
   * This game doesn't play the match any more, but the way back stays open: the file stays, the lock goes.
   */
  void LetRunningMatchGo(const std::filesystem::path& file);
  /**
   * The file whose lock says that a game still plays the match.
   */
  [[nodiscard]] std::filesystem::path RunningMatchLockFile(const std::filesystem::path& file);
} // namespace scfa::online
