// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "online/HostReach.h"
#include "online/PortMapping.h"
#include "platform/Process.h"
#include "remote/net/MeetingFiles.h"

// Added in our engine implementation (docs/servers/CLIENT_SERVER.md "The master server"): a server game the player's
// own game hosts. The game starts the `server` program beside itself with a match of its own making (the host in seat 1
// with a host's powers in the lobby, the other seats open), joins it over the loopback address like any player, and
// lists it on the master server with the open seats' join lines, which the master hands out one per player who claims a
// seat. The listing is renewed every heartbeat and taken off when the server ends or the player stops hosting.

namespace scfa::online
{
  class ControlServiceClient;
  struct JsonNode;
  struct PlayerGame;

  struct HostedGameSpec
  {
    std::string name;         ///< what the master's list shows
    std::string mapId;        ///< e.g. "scmp_009", for the list
    std::string scenarioFile; ///< e.g. "/maps/scmp_009/scmp_009_scenario.lua"
    int seats = 2;            ///< human seats, the host's included: 2 to 16
    std::string code;         ///< the join code a claim needs; empty: anyone signed in
    std::uint16_t port = 27300;
    /**
     * The address other players reach this machine at; empty: the master server fills in the address the listing
     * comes from (CONTROL_SERVICE.md, `POST /api/v1/games`).
     */
    std::string publicHost;
    std::int32_t hostUid = 0;
    std::string hostName;
    /**
     * Paths here are UTF-8 text (update/Utf8Path.h), as platform::process takes them.
     */
    std::string serverProgram;           ///< the server beside the game (server_x64.exe / server.exe)
    std::vector<std::string> engineArgs; ///< the game's data switches, e.g. "/init", "init_faf.lua"
    std::string folder;                  ///< its match file, the server's output and log
    std::string version;                 ///< the game's version, for the list
    std::string region;
    int lobbyMinutes = 30; ///< how long the server's lobby waits for the game to start
    /**
     * Issue #577: where the host's multiplayer saves are; the host's lobby may restore one (`--restore-folder`).
     */
    std::string saveFolder;
    /**
     * Where the host's maps are; the host may change the map in the lobby (`--host-maps`), also to one that comes
     * there while the server runs. Empty: the game stays on `scenarioFile`.
     */
    std::string mapsFolder;
    /**
     * Issue #802: ask the router to forward `port` (UPnP-IGD, NAT-PMP, PCP) while the game is hosted. Off unless the
     * launcher asks: tests and tools leave the router alone.
     */
    bool portMapping = false;
    /**
     * Issue #802: STUN servers ("name:port") asked which outside address this computer has; none: not checked.
     */
    std::vector<std::string> stunServers;
    /**
     * One more for that check alone, whose answer counts only while fewer than two others answer; empty: none. No
     * other player is told what it saw: around a VPN that may be the player's own address.
     */
    std::string spareStun;
    /**
     * Issue #802: meet players the router lets nobody in for (SeatMeeting.h); needs `stunServers`.
     */
    bool meeting = false;
    /**
     * Issue #977: the player's own try of a server game, without other players: the server serves this computer alone,
     * at a port that the system chooses, the match has `ais` computer players and no lobby. `seats` and `port` say
     * nothing then.
     */
    bool ownTry = false;
    int ais = 1; ///< 0 to 15
    /**
     * net_KeepSimulating: this game's process, whose crash the server outlives once the game runs, and what starts a
     * new window in its place: the program and its arguments, without a session. 0: the server ends with the game.
     */
    unsigned long window = 0;
    std::string windowProgram;
    std::vector<std::string> windowArgs;
    /**
     * Where the game's findings about the network go (the launcher's log); none: nowhere.
     */
    void (*log)(const char* line) = nullptr;
  };

  /**
   * net_KeepSimulating: fills in what a server needs to outlive a crash of this game's window. `init`: the init file
   * whose files the game is on now; empty: as this game was started. Does nothing where a system can't.
   */
  void OutliveThisWindow(HostedGameSpec& spec, const std::string& init);

  struct HostedSeat
  {
    int seat = 0;         ///< 1 up; seat 1 is the host's
    std::int32_t uid = 0; ///< the host's FAF id, or 1001 up for an open seat
    std::string token;
  };

  /**
   * Where other players connect: `<publicHost>:<port>`, or `:<port>` for the master to fill in.
   */
  [[nodiscard]] std::string PublicAddress(const HostedGameSpec& spec);
  /**
   * The seats: the host's, then the open ones, each with a fresh random token.
   */
  [[nodiscard]] std::vector<HostedSeat> MakeHostedSeats(const HostedGameSpec& spec);
  /**
   * The server's match file (as tools/cmd/server-host writes one): a lobby the host runs, the seats, their tokens.
   */
  [[nodiscard]] std::string
  HostedMatchFile(const HostedGameSpec& spec, const std::vector<HostedSeat>& seats, std::uint32_t seed);
  /**
   * A seat's join line at `address` (host:port): `/connectserver <address> /servertoken <token> /serveruid <uid>`.
   */
  [[nodiscard]] std::string HostedJoinLine(const std::string& address, const HostedSeat& seat);
  /**
   * The server's arguments for `spec`: its match, output folder, address and lobby time, then the engine switches.
   */
  [[nodiscard]] std::vector<std::string> HostedServerArgs(const HostedGameSpec& spec, const std::string& matchPath);

  /**
   * The address in the server's line "Listening on <address:port>, ..." of `line`; empty: it is another line.
   */
  [[nodiscard]] std::string ListeningAt(std::string_view line);
  /**
   * Where the server program of a game this player hosts belongs, beside the game's own: a UTF-8 path.
   */
  [[nodiscard]] std::expected<std::string, std::string> ServerProgramPath();
  /**
   * Why this computer can host no game with the server program `program` (UTF-8 path); empty: it can.
   */
  [[nodiscard]] std::string WhyNoServer(const std::string& program);

  class HostedGame
  {
  public:
    /**
     * Writes the match, starts the server and, with `control`, lists the game (its first listing is made here: an
     * error there stops the server again). `control` must outlive the game.
     */
    [[nodiscard]] static std::expected<std::unique_ptr<HostedGame>, std::string>
    Start(const HostedGameSpec& spec, ControlServiceClient* control);
    ~HostedGame();
    HostedGame(const HostedGame&) = delete;
    HostedGame& operator=(const HostedGame&) = delete;

    /**
     * The host's own join line, on the loopback address; of an own try only once `LobbyOpen` says so.
     */
    [[nodiscard]] const std::string& HostJoinLine() const noexcept
    {
      return mHostJoin;
    }
    /**
     * The open seats' join lines, at the public address (fixed from the first listing on).
     */
    [[nodiscard]] std::vector<std::string> OpenJoinLines() const;
    /**
     * Whether other players can reach the server, and the line the player is told; Unknown until it was checked.
     */
    [[nodiscard]] SHostReach Reach() const;
    /**
     * When the outside address was decided (before the first listing); empty until then.
     */
    [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> ReachDecidedAt() const;
    /**
     * The master's id for the listing; empty without one.
     */
    [[nodiscard]] std::string ListingId() const;
    /**
     * The server still runs.
     */
    [[nodiscard]] bool Running();
    /**
     * What the server's program ended with, once `Running` says that it did; -1: none.
     */
    [[nodiscard]] int ExitCode() const;
    /**
     * The process of a server that goes on when this game's window crashes; 0: it ends with it.
     */
    [[nodiscard]] unsigned long ServerThatGoesOn();
    /**
     * The server's lobby is open, or its port in an own try (its log says so): the host can join.
     */
    [[nodiscard]] bool LobbyOpen();
    /**
     * The server's output.
     */
    [[nodiscard]] std::string LogFile() const;
    /**
     * The last line the server wrote that says something: why it ended, when it did.
     */
    [[nodiscard]] std::string LastOutputLine() const;
    /**
     * One line for the player: listed or not, seats claimed, the server's end.
     */
    [[nodiscard]] std::string Status() const;
    /**
     * The game left its lobby (the listing says "playing" from the next heartbeat).
     */
    void SetPlaying(
      bool playing
    ) noexcept
    {
      mPlaying.store(playing);
    }
    [[nodiscard]] bool Playing() const noexcept
    {
      return mPlaying.load();
    }
    /**
     * The game is on another map now (its folder's name): the listing shows it from the next renewal on.
     */
    void SetMap(std::string mapId);
    /**
     * Takes the listing off and ends the server.
     */
    void Stop();

  private:
    HostedGame() = default;
    void Heartbeats();
    void SetStatus(std::string text);
    void Log(const std::string& line) const;
    /**
     * Before the first listing: the outside address and port, from the router's forward and the STUN servers.
     */
    void DecideAddress();
    /**
     * Issue #802: the STUN servers looked up, for the server to ask from its own socket.
     */
    void PrepareMeeting();
    void WriteMeeting() const;
    /**
     * Issue #802: `listing` with where the server is seen from outside, as it left it in its folder.
     */
    void AddMeeting(PlayerGame& listing) const;
    /**
     * Issue #802: the players on their way, from the master's answer, left for the server.
     */
    void TakePlayers(const JsonNode& answer);

    /**
     * How the server starts a new window, which joins it at `address`; nothing without `HostedGameSpec::window`.
     */
    [[nodiscard]] bool WriteWindowStart(const std::string& address) const;

    HostedGameSpec mSpec;
    ControlServiceClient* mControl = nullptr;
    std::unique_ptr<platform::process::Child> mServer;
    mutable std::mutex mServerLock;
    std::vector<HostedSeat> mSeats;
    std::string mHostJoin;
    std::unique_ptr<PortMapping> mMapping; // the router's forward of the server's port; none: not asked or can't
    std::vector<SStunAnswer> mStun;
    remote::net::SMeetingAsk mMeetingAsk; // on the heartbeat thread, as last written
    bool mMeets = false;                  // asked for, and the master server passes the addresses on
    mutable std::mutex mLock;
    std::vector<std::string> mOpenLines; // the open seats' join lines at the public address
    std::string mListedAddress;          // host:port, or :port for the master to fill in
    std::string mListedMap;
    SHostReach mReach;
    std::optional<std::chrono::steady_clock::time_point> mReachDecidedAt;
    std::string mListingId;
    std::string mStatus;
    int mClaimed = 0;
    bool mLobbyOpen = false;
    std::chrono::steady_clock::time_point mLogReadAt;
    std::atomic<bool> mPlaying{false};
    std::atomic<bool> mStop{false};
    std::thread mThread;
  };
} // namespace scfa::online
