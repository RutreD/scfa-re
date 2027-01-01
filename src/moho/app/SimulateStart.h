// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Added in our engine implementation (issues #720 and #722, docs/network/CARRIED_PLAYERS_LOBBY.md): this PC's part of a
// game in which only some PCs simulate. A simulating PC's game starts its simulating program, its own exe again
// without a window (online/SimulatingProgram.h), with the game's match and joins it as the program's own player; a
// carried PC's game joins the simulating PC that carries it. Either goes on with a second simulating PC when its own
// ends.
//
// With net_CarryInProcess 1, or `/simulateinprocess`, the simulating part runs on threads of the game's own process
// instead of a second program (headless/SimulateInGame.cpp); when it can't start there, the program is started.
//
// A lobby starts it at launch (`SIMULATE_StartFromLobby`, moho/net/MatchLobbyCarry.h). `/simulate <match file>` starts
// a simulating PC's part from the command line, for tests; with it go:
//
//   /serveruid <uid> /servertoken <token>   this PC's player in the match and its token there
//   /simulatelisten <address:port>          where the program serves its players
//   /simulatesignal <folder>                where the simulating programs leave each other their link offers
//   /simulatebind <address>                 the address the programs' links start from (optional)
//   /simulateout <folder>                   the program's log, output and recording (optional)
//   /simulateprogram <file>                 the program, when it isn't beside the game (optional)
//   /fallbackserver <address:port>          the second simulating PC (optional)

namespace scfa::online
{
  class ISimulatingPart;
  struct SimulatingProgramSpec;
} // namespace scfa::online

namespace moho
{
  class INetConnection;
  class INetConnector;

  enum class ESimulateStart
  {
    NotRequested, // no `/simulate`, or nothing new this frame
    Started,
    Failed, // the player has been told why; the caller exits
  };

  /**
   * What a lobby hands over when its game starts with carried players.
   */
  struct SSimulateLaunch
  {
    std::int32_t uid = 0;
    std::string token;
    bool simulating = false;
    std::string matchText; ///< a simulating PC: its program's match file
    std::string listen;    ///< a simulating PC: where its program serves, as address:port
    std::string join;      ///< where this PC's game joins: its own program, or the simulating PC that carries it
    std::string fallback;  ///< a second simulating PC, as address:port; empty: none
    /**
     * Issue #720: the PCs reach each other over the lobby's links (`links`), not at `join` and `fallback`; then
     * `hostUid` and `secondUid` say whose programs those two were.
     */
    bool tunnel = false;
    std::int32_t hostUid = 0;
    std::int32_t secondUid = 0;
    /**
     * Issue #721: the players those two simulating PCs are, for messages about them.
     */
    std::string hostName;
    std::string secondName;
    /**
     * A simulating PC: the lobby's connector and its links to the other simulating PCs, by their player. The
     * programs' link offers travel over them; both are this module's from here on.
     */
    INetConnector* connector = nullptr;
    std::vector<std::pair<std::int32_t, INetConnection*>> links;
    /**
     * A simulating PC: the other programs' link offers that came before this launch, each (from, number and text).
     */
    std::vector<std::pair<std::int32_t, std::vector<char>>> earlySignals;
  };

  /**
   * The game's entry says whether this exe has the simulating part, which `--live-match` starts.
   */
  void SIMULATE_SetOwnExeSimulates(bool simulates) noexcept;
  /**
   * Starts a simulating part on threads of this process; an error says why it can't run there now.
   */
  using SimulateInProcessStart = std::expected<std::unique_ptr<scfa::online::ISimulatingPart>, std::string> (*)(
    const scfa::online::SimulatingProgramSpec& spec
  );
  /**
   * Issue #720: the game's entry gives the start for net_CarryInProcess, when this exe has one.
   */
  void SIMULATE_SetInProcessStart(SimulateInProcessStart start) noexcept;
  /**
   * What this game starts to simulate: its own exe, or a program beside it; empty when this game can't simulate.
   */
  [[nodiscard]] std::string SIMULATE_ProgramPath();
  /**
   * Whether this game tells a lobby that it can simulate for others (`net_CarrySimulateOwnExe`).
   */
  [[nodiscard]] bool SIMULATE_OffersToSimulate();
  /**
   * This PC's own simulating program at `port`: where it serves (`listen`), or where this PC's game joins it.
   */
  [[nodiscard]] std::string SIMULATE_OwnEndpoint(std::uint16_t port, bool listen);

  /**
   * Startup: reads `/simulate` and its switches and starts the program. Started: startup takes no other path.
   */
  [[nodiscard]] ESimulateStart SIMULATE_StartFromCommandLine();
  /**
   * A lobby's launch: starts this PC's part; false with `error` when it can't.
   */
  [[nodiscard]] bool SIMULATE_StartFromLobby(SSimulateLaunch launch, std::string& error);
  /**
   * Each frame: the game joins once its host serves. Failed is returned once, when the start can't go on.
   */
  [[nodiscard]] ESimulateStart SIMULATE_Frame();
  /**
   * A simulating program plays this game's match, on this PC or on the one that carries it.
   */
  [[nodiscard]] bool SIMULATE_PlaysMatch() noexcept;
  /**
   * The game ends: so do its program and its links.
   */
  void SIMULATE_Stop();
} // namespace moho
