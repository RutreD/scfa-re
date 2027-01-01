// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #779): the report a player may send after a played game, so the lobby's
// sim-speed prediction can be checked against real games on real PCs. It holds this PC's probe curve, the kind of game
// with its online id, and how its beats ran: by unit count, by game minute, and as the outcome the prediction names. No
// player names, player ids, paths or orders. The prediction itself isn't in it: tools/simspeed/lobby.py makes it from
// the curve and the game.

#include "headless/SimSpeedPredict.h"
#include "moho/sim/SimBeatTimes.h"

#include <string>
#include <vector>

namespace scfa::headless
{
  /**
   * What a report says besides the beats.
   */
  struct SSimSpeedReportGame
  {
    std::string id;  // the online game's id, or "" for a game without one
    std::string map; // the map's folder name
    int simMods = 0; // active mods that change the sim
    int logicalCpus = 0;
    std::string build; // PROBE_Build()
    SSimSpeedGame game;
  };

  /**
   * A game with fewer dispatched beats than this (5 game minutes) sends no report.
   */
  inline constexpr std::size_t kSimSpeedReportMinBeats = 3000;
  /**
   * The game minutes a report lists at most; the rest of a longer game counts in its other parts only.
   */
  inline constexpr std::size_t kSimSpeedReportMaxMinutes = 600;

  /**
   * The folder name of a map's file ("/maps/SCMP_009/SCMP_009.scmap" gives "SCMP_009"), or "" without one.
   */
  [[nodiscard]] std::string SIMSPEED_MapFolder(const std::string& mapFile);

  /**
   * The report as one line of JSON, or "" for a game too short to say anything. `curve` is the stored curve's text and
   * `correction` the played games' correction before this game.
   */
  [[nodiscard]] std::string SIMSPEED_ReportJson(
    const SSimSpeedReportGame& game,
    const std::string& curve,
    const SSimSpeedCorrection& correction,
    const std::vector<moho::SSimLoadRecord>& records
  );
} // namespace scfa::headless
