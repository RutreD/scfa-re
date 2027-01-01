// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Prepare.h"

namespace scfa::replays
{
  /**
   * Makes the replays that <sets>/replays.tsv names ready for tools/retail-recorder/check_replay_sets.ps1: <pool> gets
   * their .scfareplay files, and the pack the init file of each. Returns whether all of them are.
   */
  [[nodiscard]] bool ReadySets(const fs::path& sets, const fs::path& pool, Preparer& preparer);
} // namespace scfa::replays
