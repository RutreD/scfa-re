// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Api.h"

namespace scfa::replays
{
  /**
   * Asks <api> for the games of the featured mod faf from <first> to <last> that have a recording and lasted five
   * minutes. Writes them to <out>/games.jsonl, one a line, and the versions of their maps to <out>/maps.json.
   */
  void ExportGames(Api& api, long long first, long long last, const fs::path& out);
} // namespace scfa::replays
