// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "online/Json.h"

#include <string>

/**
 * Whether a nightly may be published, from the report of its replay checks (tools/replay-parity).
 *
 * Only new desyncs count: a crash, a timeout, an error or a desync that the list of expected ones has does not. They
 * are divided by the replays whose checksums were compared to the end; a report without one proves nothing.
 */
namespace scfa::release::parity
{
  inline constexpr double kMostPercent = 5.0;

  struct Verdict
  {
    bool publish = false;
    std::string line; ///< for the summary of the job
  };

  [[nodiscard]] Verdict Decide(const online::JsonNode& report);
} // namespace scfa::release::parity
