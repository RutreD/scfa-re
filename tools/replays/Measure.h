// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <optional>
#include <string>
#include <vector>

namespace scfa::replays
{
  // What a timed run measures of a game beside headless's own times. The numbers of a process are Linux's alone.

  /**
   * Processor time and page faults of the programs that this one started and that have ended.
   */
  struct Spent
  {
    double user = 0;
    double system = 0;
    long long minorFaults = 0;
    long long majorFaults = 0;
  };

  [[nodiscard]] bool CanMeasure();
  [[nodiscard]] Spent UsageOfEnded();

  /**
   * The largest memory that a running program had so far, in MB; nothing when it can't be read.
   */
  [[nodiscard]] std::optional<double> PeakMemory(long long process);
  /**
   * The processor's name: the runners at GitHub differ, so times are compared for each.
   */
  [[nodiscard]] JsonNode Processor();

  /**
   * Times of beats (us, one a line) and of Lua's collections (headless's log), summed up in ms.
   */
  [[nodiscard]] JsonNode TimesOf(const std::string& beats, const std::string& log);

  /**
   * The mass points of the map in <folder>, by the markers in its _save.lua; null when there is no such file.
   */
  [[nodiscard]] JsonNode MassPoints(const fs::path& folder);

  /**
   * Adds each beat's time, the records of --load-trace (the load every ten beats, the collections, the times of
   * dispatch) and each collection that the log has. tools/simspeed reads them.
   */
  void AddSeries(JsonNode& series, const std::string& beats, const std::string& trace, const std::string& log);
} // namespace scfa::replays
