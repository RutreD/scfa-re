// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace scfa::replays
{
  /**
   * A replay of the vault that may be played: a line of tools/parity-data/corpus/<game version>.tsv.gz.
   */
  struct Game
  {
    long long id = 0;
    long long ticks = 0; ///< its length in beats
    long long players = 0;
    std::string map;
    std::string mapKind; ///< retail (the game ships it) or cached (one of the most played), else download
  };

  constexpr std::string_view kGameColumns = "id\tticks\tplayers\tmap\tmap_kind"; ///< of the file, in its first line

  using Corpus = std::map<long long, Game>;
  [[nodiscard]] Corpus ReadCorpus(const fs::path& path);

  /**
   * One list for every game version: a run keeps the ids that its version's corpus holds (PR_REPLAY_CHECK.md).
   */
  [[nodiscard]] std::span<const long long> CoreSet();
  [[nodiscard]] std::span<const long long> ExtendedSet(); ///< without the core set

  /**
   * Replays are cached by the ten thousand: a new one changes one cache.
   */
  [[nodiscard]] long long BucketOf(long long id);

  /**
   * Seconds that a replay plays on one core. The report prints what fits a real run, to replace these numbers.
   */
  [[nodiscard]] double SecondsFor(const Game& game, bool withM28);

  /**
   * What is known of the replays that were looked at, by id: `state` is ready, else `reason` says why not.
   */
  using Index = std::map<long long, JsonNode>;
  /**
   * Adds the index file's entries. One of a damaged recording is none: that says nothing about the game.
   */
  void ReadIndex(const fs::path& path, Index& index);
  /**
   * The index files at any depth of <folder>.
   */
  [[nodiscard]] Index ReadIndexes(const fs::path& folder);
} // namespace scfa::replays
