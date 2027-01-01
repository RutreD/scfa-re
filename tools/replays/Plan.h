// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Corpus.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace scfa::replays
{
  /**
   * A replay of a plan, and the seconds that it is thought to take.
   */
  struct Planned
  {
    Game game;
    JsonNode m28; ///< the version of M28AI that it needs, or null
    bool indexed = false;
    long long seconds = 0;
  };

  /**
   * Replays that one job plays.
   */
  struct Bin
  {
    long long bucket = 0;
    std::vector<Planned> replays;
    long long seconds = 0;
  };

  /**
   * Shuffles <ids> as Python's random.Random(<seed>).shuffle does. The sets that were picked with it stay the same: a
   * failure that is new then means a change of the engine.
   */
  void Shuffle(std::vector<long long>& ids, std::uint64_t seed);

  /**
   * The replays of the set <which>: the core set, then the extended set, then (nightly) <desynced>, then the others in
   * a seeded order, up to <sample> in all for the sets sample and nightly.
   */
  [[nodiscard]] std::vector<long long> Select(
    const Corpus& corpus,
    const std::string& which,
    long long sample,
    std::uint64_t seed,
    std::span<const long long> desynced
  );

  /**
   * Bins that hold no more than <capacity> seconds each: the longest replay first, each into the first with room.
   */
  [[nodiscard]] std::vector<Bin> Pack(std::vector<Planned> replays, double capacity, long long bucket);

  /**
   * Splits the fullest bin until there are <want> or none holds more than <slots> replays: a set too small to fill a
   * job's time still plays on as many jobs as run at once.
   */
  void Spread(std::vector<Bin>& bins, std::size_t want, std::size_t slots);

  /**
   * 2:12.5 for beat 1325.
   */
  [[nodiscard]] std::string GameTime(long long beats);
} // namespace scfa::replays
