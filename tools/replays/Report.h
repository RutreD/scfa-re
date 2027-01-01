// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Text.h"

#include <optional>
#include <string>
#include <vector>

namespace scfa::replays
{
  /**
   * Seconds that replays took: <start> + ticks x (<perTick> + <perTickPlayer> x players).
   */
  struct TimeModel
  {
    double start = 0;
    double perTick = 0;
    double perTickPlayer = 0;
    std::size_t replays = 0;
  };

  /**
   * Fitted by least squares to the results that passed without M28AI, to replace the numbers of SecondsFor.
   */
  [[nodiscard]] std::optional<TimeModel> FitTimeModel(const std::vector<JsonNode>& results);

  struct Report
  {
    std::string text;                   ///< report.md
    JsonNode json;                      ///< report.json
    std::vector<long long> regressions; ///< the failures that nobody expects
  };

  /**
   * Judges a run.
   * @param results Of each replay the last one counts.
   * @param expected Failures that are no fault of this engine, by id: {"<id>": {"verdict": ..., "note": ...}}, a desync
   *        with its "beat" too. Failure when one has none.
   */
  [[nodiscard]] Report
  Judge(const JsonNode& plan, std::vector<JsonNode> results, const JsonNode& expected, const std::string& title);
} // namespace scfa::replays
