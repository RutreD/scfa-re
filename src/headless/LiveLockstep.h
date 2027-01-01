// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #529): headless as one player of a live lockstep game, for
// measuring the peer-to-peer design against the dedicated server in the same runs. Every player is a
// headless process started with the same match file the server takes (`server --match`); each builds the
// launch itself as a lobby does (`BuildLaunchInfo`), links every other player over the game's own native
// links (netlink::Link on libjuice, as /nativenet does), and plays from beat 1. Its own orders come from a
// schedule file shared with the server's test player (`scfa_server_probe --orders`), and it logs, per order,
// when it was given, the beat it was put in and when that beat was shown, and per beat, when it was shown.
//
// Signalling goes through files in a folder every player can read (`--live-signal-dir`): the lab runs all
// players on one machine, in network namespaces that share the file system. Built only where headless links
// scfa_netlink (SCFA_HEADLESS_LIVE); elsewhere `LIVE_Available` is false.

#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>

namespace moho
{
  struct SWldSessionInfo;
  class ISTIDriver;
  class RRuleGameRules;
  struct SSyncData;
} // namespace moho

namespace scfa::remote::wire
{
  struct SContentTables;
}

namespace scfa::headless
{
  /**
   * Added in our engine implementation (issue #720): what a live player on threads of the game's own process
   * (headless/SimulateInGame.cpp) and the game tell each other. The game reads and writes it from its main thread.
   */
  struct SLiveInGame
  {
    std::atomic<bool> stop{false};    // the game wants the player to end; also `SReplayOptions::stop`
    std::atomic<bool> serving{false}; // the port takes players
  };

  struct SLiveOptions
  {
    std::string matchPath; // --live-match: the server's match file
    int uid = 0;           // --live-uid: this player's OwnerID in it
    std::string signalDir; // --live-signal-dir: ICE signalling, one file per message
    // --live-tunnel address:port (issue #720): this PC's game, which carries the datagrams for the other simulating
    // players over the links its lobby had, in place of links of this program's own.
    std::string tunnel;
    // --live-own-links: with --live-tunnel this program links to the others as well, and a player's datagrams take that
    // link once it is up, so the game goes on without this PC's window. A player whose program makes none stays on it.
    bool ownLinks = false;
    std::string bindAddress;    // --live-bind: host candidates bind here (empty: every interface)
    std::string iceServersPath; // --live-ice-servers: JSON, {urls, username, credential} each, as a launcher sends
    bool forceRelay = false;    // --live-relay: relayed candidates only
    double connectSeconds = 90; // --live-connect-seconds: give up if a link isn't up by then
    std::string ordersPath;     // --orders: the order schedule (tools/netcompare/schedule.py)
    std::string orderLogPath;   // --order-log: one line per order
    std::string beatLogPath;    // --beat-log: one line per beat shown
    std::string linkLogPath;    // --link-log: each link's figures every second
    int stopBeat = 0;           // --stop-beat: end after this beat (0: the game's end)
    std::string recordPath; // --record: record this player's replay there (a restored game's goes on from its save's)
    std::string recordSeal; // --record-seal: keep the seal of that replay in this file, for the game that started this
    /**
     * Issue #719. The match's `MatchCarried = { [uid] = hostUid }` names the players who don't simulate; no process
     * plays them, and their host gives their orders from this schedule under their armies.
     */
    std::string carriedOrdersPath; // --live-carried-orders
    // --live-carried-leave <uid> <beat>: that carried player leaves the game at that beat (its host ends its source)
    int carriedLeaveUid = 0;
    int carriedLeaveBeat = 0;
    /**
     * Issue #720. --live-host-listen <ip:port>: this player serves the match's carried players there, as a game server
     * serves its players: each gets its army's view and sends its commands (`scfa_server_probe` plays one). The
     * players the match gives this player are expected from the start; another host's get a whole view when they
     * come. Their tokens are the match's `MatchTokens`.
     */
    std::string hostListen;
    // --live-own-seat: with --live-host-listen, this player's own army is served there too. Its player is a game
    // window beside this program, which joins as this player's uid and gives the orders; this program gives none.
    bool ownSeat = false;
    // --live-window <process id>, --live-window-start <file>: that game window's process and how to start another. This
    // program outlives a crash of the window and starts a new one (headless/GameWindow.h). 0: it ends with the game.
    int window = 0;
    std::string windowStart;
    // --live-wait-players <seconds>: with --live-host-listen, this player says it is ready for the first beat only
    // once the players the match gives it (its own game among them) have loaded, or after this long. 0: at once.
    double waitPlayersSeconds = 0.0;
    std::string hostDigests;    // --live-host-digests <csv>: each view message's beat, army, size and hash
    bool hostBeatClock = false; // --live-host-beat-clock: the views carry the beat's time, not this host's clock
    int hostAlterBeat = 0; // --live-host-alter-beat: from this beat this host's views carry altered values (a test)
    int quitBeat = 0;      // --live-quit-beat: the process ends at once when this beat is shown, as a crash
    // --live-beat-work-ms: this player's PC takes this much longer over every beat, as a slow PC late in a game does
    // (issue #724: one slow PC in plain lockstep against the same PC carried).
    int beatWorkMs = 0;
    // --live-alter-state-beat: at this beat this player's game takes one random number more, so its state leaves the
    // others' (a test of the simulating players' vote, issue #723).
    int alterStateBeat = 0;
    // --live-eject-seconds: a player whose link has been down this long, or who has held the game up this long, is
    // ejected, as a player's vote does in the game (0: never, and the game waits for it)
    double ejectSeconds = 0.0;
    // --live-carried-gone-seconds: the simulating player that serves a carried player ends its command source when it
    // has had no link to it for this long, as a lockstep player that stays away is ejected. 0: never.
    double carriedGoneSeconds = 30.0;
    // --live-keep-ejected: a simulating player that is ejected keeps its army and becomes a carried player, which may
    // come back to any simulating player (issue #723). Every simulating player of a game takes it or none does.
    bool keepEjected = false;
    /**
     * Issue #725. --live-takeover-port <port>: this simulating player's game port, where a carried player of the match
     * may ask for the seat kept for it (0: any port, which the player's output names). The match's
     * `MatchSeatKeys = { [uid] = "<64 hex digits>" }` gives each carried player's public key (`--make-seat-key`).
     */
    int takeoverPort = 0;
    // --live-takeover-from <uid@ip:port,...>: this player is a carried player of the match and becomes a simulating
    // one: it asks those simulating players (all that are still in the game; the first sends the save) for its seat,
    // loads the save and plays from the beat they name. Its key is the file `/rejoinkeyfile` names.
    std::string takeoverFrom;
    /**
     * A carried player that was given its seat and holds the game up this long is ejected from it again (0: never).
     */
    double takeoverSeconds = 120.0;
    /**
     * Issue #720, no switch: set when the player runs inside the game. Its lines go to the game's log then, and its
     * peers' transports belong to its own game port, as the lobby's use the same addresses.
     */
    SLiveInGame* inGame = nullptr;
  };

  struct SLiveSetup
  {
    std::unique_ptr<moho::SWldSessionInfo> sessionInfo;
    int army = -1; // this player's army, the session's focus
  };

  [[nodiscard]] bool LIVE_Available() noexcept;
  /**
   * One line of the live player: in the game's log when it runs inside the game, else on the program's output.
   */
  void LIVE_Say(const std::string& line);

  /**
   * Loads the match, links every other player and builds this player's session. Blocks until every link is up.
   */
  [[nodiscard]] std::expected<SLiveSetup, std::string> LIVE_Setup(const SLiveOptions& options);

  /**
   * Issue #720, once the game's rules are loaded and before its driver is made: with `--live-host-listen` and carried
   * players in the match, opens the players' network and puts their views on the sim. `tables` outlive the game.
   * `poseCheck`: every view's pose lane is applied to a copy of its client's poses and compared (`--pose-check`).
   * `parallelViews`: the views are built on the sim's workers (`--parallel-views`), a test of what that changes.
   */
  [[nodiscard]] std::expected<void, std::string> LIVE_HostCarried(
    const remote::wire::SContentTables& tables,
    moho::RRuleGameRules& rules,
    float mapSizeX,
    float mapSizeZ,
    int viewThreads,
    bool poseCheck,
    bool parallelViews
  );

  /**
   * Main thread, every pass of the runner's loop: gives the orders that are due.
   */
  void LIVE_OnFrame(moho::ISTIDriver& driver);

  /**
   * Main thread, each sync packet (a beat this player now shows).
   */
  void LIVE_OnSync(const moho::SSyncData& packet);

  /**
   * Main thread, before this player says it is ready for the first beat: the players it waits for have loaded.
   */
  [[nodiscard]] bool LIVE_PlayersLoaded();

  /**
   * True once `--stop-beat` has been shown.
   */
  [[nodiscard]] bool LIVE_Done() noexcept;

  /**
   * Writes the logs' summaries and closes the links; does nothing the second time.
   */
  void LIVE_Finish();

  /**
   * Issue #720, a player inside the game, once its driver is gone: drops all it holds, for the process's next one.
   */
  void LIVE_Forget();
} // namespace scfa::headless
