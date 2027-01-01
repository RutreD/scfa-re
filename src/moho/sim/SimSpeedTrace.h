// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * Added in our engine implementation (`/simspeedtrace <file>`, issue #779): a game's pacing, for timing the sim-speed
   * model against real games. While a session runs, the load trace (moho/sim/SimBeatTimes.h) records every dispatch
   * with the time it ended, and the display records the time it took each beat with the game's rate then. The records
   * go to the file every 2 s in the headless `--load-trace` format, plus `T index tick at_us rate` lines.
   */
  void SIMSPEEDTRACE_SessionBegin(bool isReplay);

  /**
   * The display took a beat showing `tick` at sim rate `rate`, in the frame's beat loop. Beats taken outside it (a
   * replay's seek, the first beat, a held beat) get no record. One relaxed atomic load when the trace is off.
   */
  void SIMSPEEDTRACE_Take(std::int32_t tick, float rate);

  /**
   * Once a frame: writes what was recorded, every 2 s.
   */
  void SIMSPEEDTRACE_Frame();

  /**
   * Writes the rest and stops recording.
   */
  void SIMSPEEDTRACE_SessionEnd();

  /**
   * Added in our engine implementation (issue #779): the session's UI says it is a played game (not a replay or the
   * launcher's background battle), so its load trace is recorded for gSimSpeedPlayedGame until the session ends.
   */
  void SIMSPEEDTRACE_PlayedGameBegin();

  struct SSimLoadRecord;

  /**
   * Added in our engine implementation (issue #779, refinement from played games): a played game
   * (SIMSPEEDTRACE_PlayedGameBegin) records its load trace when this is set, and its records are handed here when the
   * session ends (headless/SimProbeLua.cpp sets it). Not with `/simspeedtrace`, which takes the records itself.
   */
  using SimSpeedPlayedGameHook = void (*)(const std::vector<SSimLoadRecord>& records);
  extern SimSpeedPlayedGameHook gSimSpeedPlayedGame;
} // namespace moho
