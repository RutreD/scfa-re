// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Corpus.h"

#include <algorithm>
#include <array>
#include <format>

namespace scfa::replays
{
  namespace
  {
    /**
     * Those of game version 3835 first, then of 3840 and of 3841, which were picked from whole runs: all pass, played
     * to the end of the game.
     */
    constexpr std::array<long long, 24> kCore = {
      26902315, 26930624, 26943656, 26883423, 26881085, 26928211, 26989770, 26897073, //
      28016454, 28063699, 28059028, 28070914, 28058778, 28038031, 28013263, 28041625, //
      28143496, 28134984, 28172409, 28226258, 28223242, 28234073, 28221755, 28257003,
    };
    constexpr std::array<long long, 30> kExtended = {
      26975290, 26953273, 27034831, 26917867, 26876279, 26935800, 26898759, 27004084, 26915859, 26905122, //
      28035761, 28004977, 28012666, 28094872, 28011154, 28052742, 28072694, 28005584, 28072023, 28010105, //
      28196140, 28155401, 28197354, 28273167, 28271807, 28166635, 28160911, 28215552, 28248707, 28161683,
    };
  } // namespace

  Corpus ReadCorpus(
    const fs::path& path
  )
  {
    Corpus corpus;
    const std::string text = Gunzip(Load(path));
    for (const std::string_view line : Lines(text)) {
      if (line.starts_with('#') || Strip(line).empty()) {
        continue;
      }
      const Words values = Split(line, '\t');
      if (values.size() < 5) {
        throw Failure(std::format("{}: '{}' is no replay", TextOf(path), line));
      }
      const Game game{WholeOf(values[0]), WholeOf(values[1]), WholeOf(values[2]), values[3], values[4]};
      corpus[game.id] = game;
    }
    return corpus;
  }

  std::span<const long long> CoreSet()
  {
    return kCore;
  }

  std::span<const long long> ExtendedSet()
  {
    return kExtended;
  }

  long long BucketOf(
    long long id
  )
  {
    return id / 10000;
  }

  double SecondsFor(
    const Game& game,
    bool withM28
  )
  {
    const auto players = static_cast<double>(std::max(game.players, 1LL));
    const double seconds = 5 + static_cast<double>(game.ticks) * (0.0015 + 0.004 * players);
    return seconds * (withM28 ? 3.0 : 1.0);
  }

  void ReadIndex(
    const fs::path& path,
    Index& index
  )
  {
    if (!fs::is_regular_file(path)) {
      return;
    }
    for (JsonNode& entry : LoadJsonLines(path)) {
      if (!entry.String("reason").starts_with("unreadable")) {
        const long long id = WholeIn(entry, "id");
        index[id] = std::move(entry);
      }
    }
  }

  Index ReadIndexes(
    const fs::path& folder
  )
  {
    Index index;
    for (const fs::path& path : FilesNamed(folder, "index.jsonl")) {
      ReadIndex(path, index);
    }
    return index;
  }
} // namespace scfa::replays
