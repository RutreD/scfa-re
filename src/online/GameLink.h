// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP4): the launcher's side of one FAF match's launcher
// link, in this process. The game's link (moho::LAUNCHLINK_AttachInProcess) hands each command it sends to FromGame,
// and ToGame takes the lobby's messages back into it: no socket, no port, no GPGNet. On the game's GameState Idle,
// IceServers then CreateLobby; the lobby's messages for the game held until the game's GameState Lobby, as FAF's
// adapter holds them; every game message passed to the lobby as {"command", "target": "game", "args"}. It also notes
// who the match's other players are, which a game that comes back after a crash needs (online/ReturnPlan.h).

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "online/link/LinkWire.h"
#include "online/Json.h"
#include "online/RunningMatch.h"

namespace scfa::online
{
  struct GameLinkSettings
  {
    std::string login;
    std::int32_t playerId = 0;
    /**
     * CreateLobby's first argument: 1 for matchmaker games, else 0.
     */
    int initMode = 0;
    /**
     * IceServers' text: the API's ICE session object or a list of {urls, username, credential}.
     */
    std::string iceServersJson = "[]";
  };

  /**
   * What the link has heard of the match so far.
   */
  struct GameLinkNotes
  {
    std::uint64_t revision = 0; ///< changes with every other member
    bool launched = false;      ///< the game left its lobby
    bool over = false;          ///< the game told FAF that the match has ended
    int source = -1;            ///< the player's own place in the order stream, from the game's RejoinOffer
    std::vector<RunningMatchPeer> peers;
  };

  class GameLink
  {
  public:
    using ToLobby = std::function<void(const JsonNode& message)>;
    /**
     * Into the game's link, queued for its pull task (moho::LAUNCHLINK_FromLauncher).
     */
    using ToGame = std::function<void(const link::LinkMessage& message)>;

    GameLink() = default;
    ~GameLink();
    GameLink(const GameLink&) = delete;
    GameLink& operator=(const GameLink&) = delete;

    void SetLog(std::function<void(const char*)> log);
    /**
     * The game's messages go to `toLobby`, the lobby's to `toGame`.
     */
    void Start(GameLinkSettings settings, ToLobby toLobby, ToGame toGame);
    /**
     * As Start, for a game that comes back to the running match `match`: it has no lobby, so the lobby's messages wait
     * for SendReturn, and the game's own lobby states never reach FAF, which would take the match for a lobby again.
     */
    void StartReturn(GameLinkSettings settings, const RunningMatch& match, ToLobby toLobby, ToGame toGame);
    /**
     * Tells a returning game its links, once its own end is attached, then what the lobby has sent since.
     */
    void SendReturn(const RunningMatch& match, const std::string& iceServersJson);
    /**
     * One command the game's link sends (its GameState, GpgNetSend's messages, ...).
     */
    void FromGame(const link::LinkMessage& message);
    /**
     * A lobby message for the game ("target": "game"): sent once the game's lobby is up, held until then.
     */
    void FromLobby(const JsonNode& message);
    void Stop();

    [[nodiscard]] bool Connected() const noexcept
    {
      return mConnected.load();
    }
    [[nodiscard]] std::string GameState() const;
    [[nodiscard]] GameLinkNotes Notes() const;
    /**
     * Notes().revision alone, for a check each frame.
     */
    [[nodiscard]] std::uint64_t NotesRevision() const;

  private:
    /**
     * Who the lobby names in `message`; mLock held.
     */
    void NoteLobbyMessage(const link::LinkMessage& message);
    /**
     * The match's state and seats from the game's own message; mLock held.
     */
    void NoteGameMessage(const link::LinkMessage& message);
    void Write(const link::LinkMessage& message);
    void Log(const std::string& line) const;

    GameLinkSettings mSettings;
    ToLobby mToLobby;
    ToGame mToGame;
    std::function<void(const char*)> mLog;
    std::atomic<bool> mConnected{false};
    mutable std::mutex mLock; ///< the callbacks, the state, the held messages
    std::string mGameState;
    bool mInLobby = false;
    bool mReturning = false; ///< StartReturn's
    std::vector<link::LinkMessage> mHeld;
    GameLinkNotes mNotes;
    std::vector<std::pair<std::int64_t, int>> mPlaces; ///< every player's place, from the game's RejoinOffer
  };

  /**
   * A lobby message for the game as launcher link: its args' numbers as ints, the rest as strings.
   */
  [[nodiscard]] link::LinkMessage LobbyToLink(const JsonNode& message);
  /**
   * A game's launcher link message as the lobby takes it, the game's "/t" and "/n" as a tab and a newline (the
   * adapter's).
   */
  [[nodiscard]] JsonNode LinkToLobby(const link::LinkMessage& message);
} // namespace scfa::online
