// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// What the bench measured in a cell (one profile and configuration, every seed), by the same rules as
// tools/netbench/report.py: delivery percentiles, the pacing recursion over each beat's slowest delivery, bytes.

#include "netmodel/Model.h"
#include "netmodel/Values.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace scfa::netmodel
{
  /**
   * Every run of one cell.
   */
  using Runs = std::vector<const JsonNode*>;

  struct LockstepMeasured
  {
    double p50 = 0.0;
    double p99 = 0.0;
    std::vector<LagStall> byLag;
    std::optional<double> lagNeeded;
    /**
     * The earlier report's pacing (PaceFixed), for the record.
     */
    std::vector<LagStall> byLagFixed;
    std::optional<double> lagNeededFixed;
    double datagramsPerLinkS = 0.0;
    double bytesPerLinkS = 0.0;
    std::vector<double> deliveryQ;
  };

  [[nodiscard]] LockstepMeasured MeasureLockstep(const Runs& runs);

  struct ServerMeasured
  {
    double viewP50 = 0.0;
    double viewP99 = 0.0;
    double orderP50 = 0.0;
    double orderP99 = 0.0;
    std::size_t ordersUnseen = 0;
    double stallPerMin = 0.0;
    double stallRealPerMin = 0.0;
    double stallLeftPerMin = 0.0;
    double meanTarget = 0.0;
    double mostTarget = 0.0;
    double downKbs = 0.0;
    double upKbs = 0.0;
    std::vector<double> orderQ;
  };

  [[nodiscard]] ServerMeasured MeasureServer(const Runs& runs);

  struct ShownStalls
  {
    double allMs = 0.0;
    double leftMs = 0.0;
    double minutes = 0.0;
  };

  /**
   * The picture's stalls from the moments real views were first shown (the lab report's beat_figures): gaps past 100 ms
   * by more than a frame and a half, all of them, and less the made-up beats' cover.
   */
  [[nodiscard]] ShownStalls ShownStallsOf(const std::vector<double>& shownMs, double coverS);

  /**
   * The stall per minute measured at one lag (the bench's 60 s runs: per run is per minute).
   */
  [[nodiscard]] double StallAt(const std::vector<LagStall>& byLag, double lag);
} // namespace scfa::netmodel
