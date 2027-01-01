// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

#include "Prepare.h"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::replays
{
  /**
   * What headless wrote of each beat: the rest of the line that begins with it.
   */
  using BeatLines = std::map<long long, std::string>;

  [[nodiscard]] BeatLines BeatsIn(std::string_view text);
  /**
   * Of the lines `<beat> <army> ...` those of one army.
   */
  [[nodiscard]] BeatLines BeatsOfArmy(std::string_view text, long long army);

  /**
   * The beats that differ, or that one of the two lacks although it went on. How many follow the end of a recording
   * depends on the time the threads take, so those behind the last beat of the shorter one say nothing.
   */
  [[nodiscard]] std::vector<long long> DifferentBeats(const BeatLines& one, const BeatLines& other);

  /**
   * On how many of <beats> each part of a packet differs (headless's --view-packets): "deletes on 3".
   */
  [[nodiscard]] Words PartsThatDiffer(const BeatLines& sent, const BeatLines& own, const std::vector<long long>& beats);

  /**
   * The records of <beats> that are not the same in both files (headless's --view-packets-entries): "missing: beat 7,
   * delete 00100001". At most <most> of them, then how many more there are.
   */
  [[nodiscard]] Words
  RecordsThatDiffer(std::string_view sent, std::string_view own, const std::vector<long long>& beats, std::size_t most);

  /**
   * How the games are played that show whether the simulation depends on who watches.
   */
  struct Viewing
  {
    enum class Compare
    {
      Checksums, ///< of the simulation, on each beat
      Answers,   ///< and what a server would let each army see
      Packets,   ///< and what a server would send each army
    };

    fs::path headless;
    fs::path out; ///< keeps what the games wrote of the replays that failed
    Compare compare = Compare::Checksums;
    long long records = 0; ///< of packets that differ, the records of each beat that this divides; 0 for none
    double minutes = 180;  ///< for one game
    std::size_t slots = 1;
    long long simWorkers = 2;
    std::string engineArgs; ///< more switches for headless; {id} becomes the replay's id
  };

  /**
   * Plays each replay for nobody, as a server does, and once for each army, as the players' own games do, and compares
   * the beats. Says a line for each replay. False when something differs or was not compared.
   */
  [[nodiscard]] bool PlayViews(const Viewing& how, const std::vector<long long>& replays, Preparer& preparer);
} // namespace scfa::replays
