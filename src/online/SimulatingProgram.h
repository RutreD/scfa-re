// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "platform/Process.h"

// Added in our engine implementation (issue #720, docs/measurements/CARRIED_PLAYERS_MEASUREMENTS.md "A player's Windows
// PC as a simulating one"): the simulating program a player's game runs beside itself. In a game where only some PCs
// simulate, such a PC's game starts this program with the game's match; the program simulates in lockstep with the
// other simulating PCs' programs and serves the players it carries, its own player's game window among them, which
// joins it like any carried player. The program ends with the game. With net_CarryInProcess the same player runs on
// threads of the game's own process instead (headless/SimulateInGame.cpp), given the same arguments.

namespace scfa::online
{
  struct SimulatingProgramSpec
  {
    /**
     * Paths here are UTF-8 text (update/Utf8Path.h), as platform::process takes them.
     */
    std::string program;   ///< the simulating program: the game's own exe, or a program beside it
    std::string matchFile; ///< the game's match: its players, options, tokens and who carries whom
    std::int32_t uid = 0;  ///< this PC's player in the match
    /**
     * Where the program serves its players, as address:port; this PC's own game joins there too.
     */
    std::string listen;
    std::string bindAddress;  ///< the address its links to the other simulating programs start from; empty: any
    std::string signalFolder; ///< where the simulating programs leave each other their link offers
    /**
     * This PC's game as address:port, when it carries the programs' datagrams over the lobby's links; empty: the
     * programs link each other themselves.
     */
    std::string tunnel;
    /**
     * With `tunnel`: the programs link each other as well, and a player's datagrams take that link once it is up.
     */
    bool ownLinks = false;
    std::string iceServersFile; ///< for links of the program's own: the launcher's ICE servers; empty: none
    bool forceRelay = false;    ///< for them: relayed candidates only
    std::string folder;         ///< its log, output and recording
    /**
     * Where the recording goes instead: a file, or a launcher's replay stream; empty: game.scfareplay in `folder`.
     */
    std::string recording;
    /**
     * Where the program keeps the seal of that recording (moho/misc/ReplaySeal.h), for this game's Save Replay; empty:
     * nobody asks.
     */
    std::string recordingSeal;
    /**
     * net_KeepSimulating: this game's process, whose crash the program outlives, and the file that says how to start
     * a new window for it (`WindowStartText`). 0: the program ends with this game's process, however that ends.
     */
    unsigned long window = 0;
    std::string windowStartFile;
    std::vector<std::string> engineArgs; ///< the game's data switches, e.g. "/init", "init_faf.lua"
    /**
     * A simulating program that has held the game up this long is put out by the others; its player goes on as a
     * carried one.
     */
    int ejectSeconds = 10;
    int connectSeconds = 120;     ///< how long the programs wait for each other's links at the start
    int waitPlayersSeconds = 180; ///< how long the first beat waits for this program's players to load
  };

  /**
   * The program's arguments for `spec`: the match, this player, its addresses and folders, then the engine switches.
   */
  [[nodiscard]] std::vector<std::string> SimulatingProgramArgs(const SimulatingProgramSpec& spec);
  /**
   * Where a new window joins the simulation, as its first one did.
   */
  struct WindowSeat
  {
    std::string address;
    std::string token;
    std::int32_t uid = 0;
    std::string fallback; ///< a second simulating PC's address; empty: none
  };

  /**
   * `args` with `init` as the init file: the files a game is on can have changed since its start.
   */
  [[nodiscard]] std::vector<std::string> WithInitFile(std::vector<std::string> args, const std::string& init);

  /**
   * net_KeepSimulating: how to start a window in place of one that crashed, one word a line: `program`, then the
   * arguments of the crashed one (`current`) without what began its session, then the seat it joins. Its log goes to a
   * file of its own beside the crashed one's.
   */
  [[nodiscard]] std::string
  WindowStartText(const std::string& program, const std::vector<std::string>& current, const WindowSeat& seat);

  /**
   * The file the program writes its own log to, under the spec's folder.
   */
  [[nodiscard]] std::string SimulatingProgramLog(const SimulatingProgramSpec& spec);
  /**
   * Whether `output` (what the program printed so far) says that it takes its players now.
   */
  [[nodiscard]] bool SimulatingProgramServes(const std::string& output);

  /**
   * Checks what either way of simulating needs of `spec` (its match, player, address) and makes its folders.
   */
  [[nodiscard]] std::expected<void, std::string> PrepareSimulatingPart(const SimulatingProgramSpec& spec);

  /**
   * This PC's simulating part while a game plays: a program of its own, or threads of the game's process.
   */
  class ISimulatingPart
  {
  public:
    ISimulatingPart() = default;
    virtual ~ISimulatingPart() = default;
    ISimulatingPart(const ISimulatingPart&) = delete;
    ISimulatingPart& operator=(const ISimulatingPart&) = delete;

    /**
     * It hasn't ended.
     */
    [[nodiscard]] virtual bool Running() = 0;
    /**
     * It takes its players: this PC's game can join it.
     */
    [[nodiscard]] virtual bool Serving() = 0;
    /**
     * Where what it said is kept, for the player when it ended early.
     */
    [[nodiscard]] virtual std::string OutputFile() const = 0;
    /**
     * The last it said, for the player when it ended early.
     */
    [[nodiscard]] virtual std::string LastOutputLine() const = 0;
    /**
     * Ends it, and returns once it has ended.
     */
    virtual void Stop() = 0;
  };

  class SimulatingProgram final : public ISimulatingPart
  {
  public:
    /**
     * Makes the folders and starts the program.
     */
    [[nodiscard]] static std::expected<std::unique_ptr<SimulatingProgram>, std::string>
    Start(const SimulatingProgramSpec& spec);
    ~SimulatingProgram() override;

    [[nodiscard]] bool Running() override;
    /**
     * The system's number for it.
     */
    [[nodiscard]] unsigned long ProgramId() const
    {
      return static_cast<unsigned long>(mProgram->Id());
    }
    /**
     * As the program's output says.
     */
    [[nodiscard]] bool Serving() override;
    [[nodiscard]] std::string OutputFile() const override;
    [[nodiscard]] std::string LastOutputLine() const override;
    void Stop() override;

  private:
    SimulatingProgram() = default;

    SimulatingProgramSpec mSpec;
    std::unique_ptr<platform::process::Child> mProgram;
    bool mServing = false;
    std::chrono::steady_clock::time_point mOutputReadAt{};
  };
} // namespace scfa::online
