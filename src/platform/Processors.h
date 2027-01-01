// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the computer's processors, how busy all programs keep each of them, and which of
// them are the fast ones.
//
// This is the port. ReadTimes and ReadTraits have one adapter for each system (platform/windows, platform/macos,
// platform/linux), and the build takes the one of its own system alone; the rest is in Processors.cpp, for all.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace platform::processors
{
  /**
   * One processor as the system schedules it: a core, or one of the two threads of a core. Both only grow.
   */
  struct Time
  {
    double busy = 0.0; ///< seconds in which it worked, for any program or the system itself
    double all = 0.0;  ///< seconds in which it could have worked
  };

  /**
   * The time of each processor so far, in the system's own order. A few system calls: for about twice a second.
   *
   * Empty when the system does not tell. Android does not: since API level 26 `/proc/stat` is closed to apps.
   */
  [[nodiscard]] std::vector<Time> ReadTimes();

  /**
   * What the system tells of one processor.
   */
  struct Traits
  {
    /**
     * How fast it is beside the others; larger is faster. A capacity, a clock or a class: only its share of the others
     * counts.
     */
    double speed = 1.0;
    /**
     * Bytes of the level 3 cache that it reaches; 0: it reaches none, or the system does not tell.
     */
    std::uint64_t cache = 0;
    /**
     * The system's own word for its kind, where it has one ("Super"); else empty.
     */
    std::string name;
  };

  /**
   * The traits of the first `count` processors, in the order of ReadTimes(). Empty when the system does not tell.
   */
  [[nodiscard]] std::vector<Traits> ReadTraits(std::size_t count);

  /**
   * Processors that are alike.
   */
  struct Kind
  {
    std::string name;
    std::vector<std::size_t> members; ///< their places in ReadTimes()
  };

  /**
   * @brief Sorts processors into kinds, the fastest first. It knows no maker and no model, so a new one needs no
   * change.
   *
   * - The system's own names stand above all (macOS: Super, Performance, Efficiency).
   * - Else by speed. Processors within 15 % of each other are one kind: makers sort equal cores by their best clock.
   *   Two kinds are Performance and Efficiency. With more, the fastest is Prime and all in the middle are Performance.
   * - Equal speed, but one part reaches at least 2.5 times the cache of the other: Large cache stands first. Chips with
   * a stacked cache have it on one half only, and a large game runs better there.
   * - The slowest kind, where some reach no level 3 cache: those are Low power.
   */
  [[nodiscard]] std::vector<Kind> SortIntoKinds(const std::vector<Traits>& traits);
} // namespace platform::processors
