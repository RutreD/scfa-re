// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Text.h"

namespace scfa::replays
{
  // Each takes the words behind its name on the command line and returns what the program ends with.

  int PlanCommand(const Words& words);
  int ReportCommand(const Words& words);
  int ShardCommand(const Words& words);
  int PrewarmCommand(const Words& words);
  int PackCommand(const Words& words);
  int StageCommand(const Words& words);
  int SetsCommand(const Words& words);
  int RunnerCommand(const Words& words);
  int PerfReportCommand(const Words& words);
  int ChartsCommand(const Words& words);
  int CorpusCommand(const Words& words);
  int SyncRulesCommand(const Words& words);
  int UnpackCommand(const Words& words);
  int ManifestCommand(const Words& words);
  int ProbeCommand(const Words& words);
  int ViewsCommand(const Words& words);
  int ServerGameCommand(const Words& words);
  int ServerWatchCommand(const Words& words);
} // namespace scfa::replays
