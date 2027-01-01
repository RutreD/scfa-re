// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Corpus.h"
#include "Faf.h"

#include <string>

namespace scfa::replays
{
  // Fills the caches of the replay checks from FAF, a little at a time and only with what is missing. Each stops after
  // some minutes, and a later run goes on.

  struct ReplayCache
  {
    fs::path folder; ///< the recordings that can be played, and index.jsonl about all that were looked at
    long long bucket = 0;
    long long gameVersion = 0;
    double minutes = 30;
  };

  /**
   * Fetches the corpus' replays of one bucket of ids and looks at each.
   */
  void FillReplays(const Corpus& corpus, const ReplayCache& cache, Faf& faf);

  struct AssetCache
  {
    fs::path maps;
    fs::path m28;
    double minutes = 30;
  };

  /**
   * Fetches the maps that many replays need, cut down, and each version of M28AI that a ready one needs.
   */
  void FillAssets(const Corpus& corpus, const Index& index, const AssetCache& cache, Faf& faf);

  /**
   * Fetches FAF's files of a game version and cuts them down into <out>: all of a pack but the original game's part.
   */
  void FillGame(long long gameVersion, const fs::path& out, Faf& faf);
} // namespace scfa::replays
