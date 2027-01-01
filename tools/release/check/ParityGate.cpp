// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ParityGate.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <vector>

namespace scfa::release::parity
{
  Verdict Decide(
    const online::JsonNode& report
  )
  {
    constexpr std::size_t kMostNamed = 20;
    std::size_t played = 0;
    std::vector<std::string> desyncs;
    if (const online::JsonNode* const replays = report.Get("replays")) {
      for (const online::JsonNode& replay : replays->items) {
        const std::string verdict = replay.String("verdict");
        played += verdict == "pass" || verdict == "desync" || verdict == "expected-desync" ? 1 : 0;
        if (verdict == "desync") {
          desyncs.push_back(replay.String("id"));
        }
      }
    }
    if (played == 0) {
      return {false, "No replay reached a checksum verdict: nothing to publish."};
    }
    std::ranges::sort(desyncs, [](const std::string& left, const std::string& right) { // numbers, as text
      return left.size() != right.size() ? left.size() < right.size() : left < right;
    });
    const double percent = 100.0 * static_cast<double>(desyncs.size()) / static_cast<double>(played);
    std::string line = std::format(
      "{} new desyncs in {} replays played ({:.2f} %, limit {:g} %)", desyncs.size(), played, percent, kMostPercent
    );
    for (std::size_t index = 0; index < std::min(desyncs.size(), kMostNamed); ++index) {
      line += (index == 0 ? ": " : ", ") + desyncs[index];
    }
    line += desyncs.size() > kMostNamed ? ", ..." : "";
    const bool publish = percent <= kMostPercent;
    return {publish, line + (publish ? ": publishing." : ": nothing to publish.")};
  }
} // namespace scfa::release::parity
