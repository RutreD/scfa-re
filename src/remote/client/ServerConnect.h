// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "remote/ServerGameEnd.h"
#include "remote/client/ServerLinkView.h"
#include "remote/net/RoomSignals.h"
#include "remote/net/UdpSocket.h"
#include "remote/ViewCheck.h"

namespace moho
{
  class INetConnector;
  class RRuleGameRules;
} // namespace moho

// Added in our engine implementation, server mode (docs/reference/SWITCHES.md, "Server mode"): the
// client's entry into a server-authoritative session. Built only with SCFA_SERVER_MODE;
// without `/connectserver` on the command line, the client takes every lockstep startup path
// exactly as before.

namespace scfa::remote
{
  /**
   * What `/connectserver <host:port> /servertoken <token>` asks for.
   */
  struct SServerConnectRequest
  {
    std::string endpoint;     // as given on the command line, for messages
    net::IpAddress address{}; // IPv6, or IPv4 as ::ffff:a.b.c.d (remote/net/UdpSocket.h)
    std::uint16_t port{};
    std::string token;
    std::int32_t uid{}; // `/serveruid`: the player the token was made for (the handshake names both)
    /**
     * The player's own name, as the launcher they signed in with knows it: their name in a player-hosted lobby, where
     * the server's is the seat's ("Player 2"). Empty: the server's.
     */
    std::string playerName;
    /**
     * Issue #721, `/fallbackserver`: a second simulating player that serves this player too, as address and port; the
     * game goes on with it when its own host falls silent. Empty: none.
     */
    std::string fallback;
    /**
     * Issue #721: the players whose PCs `endpoint` and `fallback` are, for messages. Empty: their addresses.
     */
    std::string hostName;
    std::string fallbackName;
    /**
     * Issue #720: another player's PC simulates for this one, which has no simulating program of its own.
     */
    bool carried = false;
  };

  enum class EServerConnectArgs
  {
    Absent, // no `/connectserver`: a lockstep session
    Valid,
    Invalid, // the error text says why
  };

  /**
   * Reads `/connectserver` and `/servertoken` from the command line. `/servertoken` without `/connectserver` counts as
   * absent.
   */
  [[nodiscard]] EServerConnectArgs ReadServerConnectArgs(SServerConnectRequest& request, std::string& error);

  /**
   * Plan WP12.2: one connection string's parts, as a launcher hands them over (the switches, or launcher link's
   * `JoinServer address token uid`), checked as the switches are: an IPv4 `a.b.c.d:port`.
   */
  [[nodiscard]] std::expected<void, std::string> MakeServerConnectRequest(
    std::string_view endpoint,
    std::string_view token,
    std::int32_t uid,
    SServerConnectRequest& request
  );

  /**
   * Plan WP12.2: a launcher command that makes.
   */
  [[nodiscard]] bool IsPeerLinkCommand(std::string_view command);

  /**
   * The launcher link command a launcher sends in place of `CreateLobby` to put this game on a game server (plan
   * WP12.2).
   */
  inline constexpr const char* kJoinServerCommand = "JoinServer";
  /**
   * The game's answer to it: `ServerSession <"connected" | "failed" | "refused"> <why>`, never the token.
   */
  inline constexpr const char* kServerSessionCommand = "ServerSession";

  enum class EServerSessionStart
  {
    NotRequested, // no `/connectserver`: the caller continues with the lockstep paths
    Started,
    Failed, // the player has been told why; the caller exits
  };

  /**
   * Called first by the startup session selection (`InitializeSessionFromCommandLine`). Once `/connectserver` is given,
   * startup never falls back to a lockstep path.
   */
  [[nodiscard]] EServerSessionStart StartServerSessionFromCommandLine(bool (*startLobbyUi)());

  /**
   * Plan WP12.2: the same from a checked request (`MakeServerConnectRequest`), for a launcher's `JoinServer`: the
   * channel to the server (waiting up to 15 s for its answer), then `startLobbyUi`.
   */
  [[nodiscard]] EServerSessionStart
  StartServerSession(const SServerConnectRequest& request, bool (*startLobbyUi)(), std::string& error);

  /**
   * Added in our engine implementation (in-game launcher): the same start in steps, so the game's frames go on while
   * the server answers.
   */
  [[nodiscard]] bool BeginServerSession(const SServerConnectRequest& request, std::string& error);
  [[nodiscard]] EServerSessionStart PollServerSession(bool (*startLobbyUi)(), std::string& error);
  /**
   * Added in our engine implementation (issue #802): while that start waits for a server a player hosts: the STUN
   * servers its socket asks and where else the server may be reached; what the STUN servers saw. Each frame.
   */
  [[nodiscard]] std::vector<net::SEndpoint>
  MeetServerSession(const std::vector<net::SEndpoint>& stunServers, const std::vector<net::SEndpoint>& host);

  /**
   * Added in our engine implementation (issue #854): leaves the session's server, a lobby's, for the game server in
   * `request`, under the same player name. `PollServerSession` goes on with it each frame. Until it says Started or
   * Failed, the session counts as started and up, so that nobody takes the change for a lost connection.
   */
  [[nodiscard]] bool MoveServerSession(SServerConnectRequest request, std::string& error);
  /**
   * Why the last `MoveServerSession` didn't reach its game server, once; empty when it did, or none was tried.
   */
  [[nodiscard]] std::string TakeServerMoveFailure();

  /**
   * A server session was started in this process (from the command line or a launcher's `JoinServer`).
   */
  [[nodiscard]] bool ServerSessionStarted();

  /**
   * Added in our engine implementation (in-game launcher): the session ends without the process: what the game still
   * has for the server (the driver's `Leaving`) goes out for up to `flushMs`, the channel closes.
   */
  void EndServerSession(int flushMs = 300);

  /**
   * At the end of the program: a carried game's host hears that the player leaves, if nothing said so yet. The session
   * stays for what still points at it, but nothing keeps its link up any more.
   */
  void StopServerSessionThreads();

  /**
   * Plan WP2.12: the server's next lobby signal (remote/net/RoomSignals.h), if it is next in line: the lobby's own
   * frames after it wait until it has been taken. False outside a server session.
   */
  [[nodiscard]] bool TakeServerLobbySignal(net::SRoomSignal& signal);
  /**
   * The lobby's connection to `uid` ends (`ConnLostEof`): the server said that participant left.
   */
  void EndServerLobbyPeer(std::int32_t uid);
  /**
   * Plan WP2.14: the lobby's host asks the server to launch this configuration (its Lua bytes, as
   * `LuaObject::ToByteStream` writes them). False outside a server session.
   */
  bool SendServerLaunchRequest(std::span<const std::uint8_t> configuration);
  /**
   * The lobby's host picked the map of scenario file `scenario`: the server answers whether it can play it
   * (`ERoomSignal::MapTaken`, `MapRefused`). False outside a server session.
   */
  bool SendServerMapPick(std::string_view scenario);
  /**
   * This player's lobby changed the game's setup: a launch that waits for a game server doesn't go on with the old one.
   */
  bool SendServerSetupChange();
  /**
   * Added in our engine implementation (issue #717): when the link read a message from the server, in seconds of this
   * PC's steady clock, and how long the link had gone unread before that (the message may have waited that long).
   */
  struct SMessageArrival
  {
    double seconds = 0.0;
    double readGap = 0.0;
    std::uint32_t session = 0; // issue #721: `ServerSessionReconnects` when it came
  };

  /**
   * Plan WP11: the next message from the server for the game's session (`LaunchInfo`, `GameInfo`, `View`, `Beat`,
   * `CommandAnswer`, `ViewCheck`; not a lobby frame), in arrival order, and when the link read it.
   */
  [[nodiscard]] bool TakeServerGameMessage(std::vector<std::uint8_t>& message, SMessageArrival* arrival = nullptr);
  /**
   * The link to the server moves without taking anything from it (keepalives, acknowledgements): every frame while
   * the map loads, when neither the lobby nor the session's driver reads the channel. Its 10 s timeout would end it.
   */
  void KeepServerSessionAlive();
  /**
   * Plan WP11: one message from the game's session to the server (a `Command`, `Loaded`, `Leaving`...), reliably.
   */
  bool SendServerGameMessage(std::span<const std::uint8_t> message);
  /**
   * Issue #721: a player's order, reliably, only while the link is up with its session `session`
   * (`ServerSessionReconnects`). False: not taken, and it may go again.
   */
  [[nodiscard]] bool SendServerOrder(std::span<const std::uint8_t> message, std::uint32_t session);
  /**
   * This player's uid in the server session, or 0 outside one.
   */
  [[nodiscard]] std::int32_t ServerSessionUid();
  /**
   * The session's `SServerConnectRequest::playerName`: empty when the launcher gave none.
   */
  [[nodiscard]] std::string ServerSessionPlayerName();
  /**
   * The channel to the server is connected or reconnecting.
   */
  [[nodiscard]] bool ServerSessionUp();
  /**
   * Issue #190: how long nothing has come from the server, keepalives included (they go every 250 ms on an idle
   * link), or 0 outside a session.
   */
  [[nodiscard]] std::uint64_t ServerSessionQuietUs();
  /**
   * Whether the session with the server is over for good: `why` gets the server's reason when it closed the game.
   */
  [[nodiscard]] EServerGameEnd ServerSessionEnd(std::string* why = nullptr);
  /**
   * Issue #529: the new sessions with the server started on their own (after a lost link or a changed address).
   */
  [[nodiscard]] std::uint32_t ServerSessionReconnects();

  /**
   * The link's view, or none outside a connected server session.
   */
  [[nodiscard]] std::optional<SServerLinkView> ServerSessionLinkView();

  /**
   * Added in our engine implementation (issue #721): what this player holds after a checked beat's view, for the
   * comparison with the second host. `settled`: false while a whole view is awaited for frames damaged here.
   */
  void NoteServerViewHeld(const SViewCheck& held, bool settled);

  /**
   * Issue #721: two hosts of one game that differ, by their players' names (their addresses without one).
   */
  struct SServerHostsDiffer
  {
    std::string host;  // the one this player's view comes from
    std::string other; // the second one
  };
  /**
   * Added in our engine implementation (issue #721): once in a session, when the two hosts first differ.
   */
  [[nodiscard]] std::optional<SServerHostsDiffer> TakeServerHostsDiffer();

  struct SServerHostChecks
  {
    std::uint64_t compared = 0; // beats both hosts' checks came for
    std::uint64_t differing = 0;
  };
  /**
   * Added in our engine implementation (issue #721): the session's comparison with the second host so far.
   */
  [[nodiscard]] SServerHostChecks ServerSessionHostChecks();

  /**
   * Plan WP2.13, WP12.1: once a server session has its channel, the connector the lobby is made with
   * (`InternalCreateLobby`): every participant a virtual connection over that channel (ServerRelayConnector.h).
   */
  [[nodiscard]] moho::INetConnector* TakeServerLobbyConnector();

  /**
   * Plan WP2.6: the session's game has loaded its rules: what they hold goes to the server (remote/ContentCheck.h),
   * ahead of `Loaded`. `gameMods`: the launch's `GameMods` in its byte form (`LaunchInfoBase::mGameMods`).
   */
  void ReportServerContent(moho::RRuleGameRules& rules, const std::string& gameMods);
} // namespace scfa::remote
