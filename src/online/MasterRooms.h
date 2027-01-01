// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (#853): the rooms of the master server (docs/servers/CLIENT_SERVER.md, "Rooms"),
// in which players gather before their game has a server. The launcher lists them, makes and joins one, and gets the
// player's join line once the room's game stands on a server.

#include <condition_variable>
#include <deque>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "online/Json.h"

namespace scfa::online
{
  struct RoomMember
  {
    std::string uid; ///< the FAF id's digits
    std::string name;
    bool ready = false;
    bool owner = false;
    bool you = false;
  };

  /**
   * One room as the master shows it to this player.
   */
  struct MasterRoom
  {
    std::string id;
    std::string name;
    std::string map;
    std::string region;
    std::string state;   ///< open, launching, handed, failed, closed
    std::string waiting; ///< why an open room can't start on a server now; empty when it can
    std::string error;
    std::string join; ///< this player's join line, once the room's lobby or its game stands on a server
    int gameVersion = 0;
    int maxPlayers = 0;
    bool needsCode = false;
    bool lobby = false;  ///< its players set the game up in a lobby on a server, which is up or about to be (#854)
    bool member = false; ///< this player is in it
    bool yours = false;  ///< this player owns it
    std::vector<RoomMember> members;

    /**
     * Whether everyone is ready and there are enough players for a game.
     */
    [[nodiscard]] bool AllReady() const;
  };

  [[nodiscard]] MasterRoom ReadMasterRoom(const JsonNode& node);

  /**
   * What a new room is made of.
   */
  struct NewRoom
  {
    std::string name;
    std::string map;
    std::string region;
    std::string code; ///< empty: anyone signed in may join
    int gameVersion = 0;
    int maxPlayers = 0;
  };

  /**
   * Follows the master's rooms on a thread of its own and does what the player asks, in order.
   */
  class MasterRooms
  {
  public:
    /**
     * One call of the master's API with the player's sign-in: its answer when it says `ok`, else why not.
     */
    using Caller = std::function<
      std::expected<JsonNode, std::string>(const char* method, const std::string& path, const std::string& body)>;

    enum class State
    {
      Connecting,
      Live,
      Failed,
    };

    /**
     * What the launcher draws.
     */
    struct View
    {
      State state = State::Connecting;
      std::string message;              ///< why it failed
      std::vector<std::string> regions; ///< the ones that take games now
      std::vector<MasterRoom> rooms;
      std::optional<MasterRoom> own; ///< the room the player is in, or was until it failed or closed
      std::string ownCode;           ///< its join code; empty for a room from before this start of the game
      std::string refusal;           ///< why the last thing the player asked for didn't go; empty when it did
      bool busy = false;             ///< something the player asked for is on its way
    };

    explicit MasterRooms(Caller call);
    /**
     * Leaves an open room: a member who isn't there would keep the others from starting.
     */
    ~MasterRooms();
    MasterRooms(const MasterRooms&) = delete;
    MasterRooms& operator=(const MasterRooms&) = delete;

    [[nodiscard]] View Look() const;

    void Make(const NewRoom& room);
    void Join(const std::string& id, const std::string& code, int gameVersion);
    void Leave();
    void SetReady(bool ready);
    void StartGame();
    /**
     * The launcher has taken the own room's end (its join line, or why it failed): it is no longer shown.
     */
    void Forget();
    /**
     * While a game runs nothing is asked.
     */
    void SetPaused(bool paused);

  private:
    struct Wish
    {
      enum class Kind
      {
        Enter, ///< make or join
        Leave,
        Change,
      };
      Kind kind = Kind::Change;
      const char* method = "POST";
      std::string path;
      std::string body;
      std::string code; ///< Enter: the room's join code
    };

    void Ask(Wish wish);
    void AskOwn(Wish::Kind kind, const char* what, std::string body);
    void Run();
    void Fulfil(const Wish& wish);
    void Poll();

    Caller mCall;
    mutable std::mutex mLock;
    std::condition_variable mWake;
    std::deque<Wish> mWishes;
    View mView;
    bool mPaused = false;
    bool mStop = false;
    std::thread mThread;
  };

  /**
   * The calls over HTTP. `tokens`: where the player's FAF access token comes from.
   */
  [[nodiscard]] MasterRooms::Caller CallMasterOverHttp(
    std::string baseUrl,
    std::string userAgent,
    std::function<std::expected<std::string, std::string>()> tokens
  );
} // namespace scfa::online
