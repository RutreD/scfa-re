// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "platform/PlatformDefines.h"

/**
 * Added in our engine implementation (sim_UnitTicksAhead, 64-bit): right before the units' turns the sim workers
 * compute the ticks of ground and hovering units and of aircraft in the air (`UnitTickCompute.h`), animation inputs
 * included, while nothing changes. In its turn a unit writes its tick back when nothing that tick read has changed
 * since; else its ordinary tick runs. So the order in which units act on each other stays what it was, and so do the
 * results.
 *
 * What a tick read is watched in four ways: the unit's own plain values are read again and compared bit by bit;
 * objects it read of others are stamped by whoever changes them (`UnitTickStamps.h`); changed ground and collision
 * shapes drop every tick near them; and what all ticks read (map, switches) is compared once a turn. An aircraft looks
 * at ground far ahead of it, so its tick is dropped when any height of the map changed.
 */
namespace moho
{
  class Entity;
  class Sim;

#if SCFA_ARCH_64BIT
  extern bool sim_UnitTicksAhead;
  extern bool sim_UnitTicksAheadAir;
  extern bool sim_UnitTicksAheadHover;
  extern bool sim_UnitTicksAheadWobble;
  extern bool sim_UnitTicksAheadNaval;
  extern bool sim_UnitTicksAheadCheck;
  extern int sim_UnitTicksAheadMin;

  /**
   * Computes the units' ticks ahead; its end drops what is left. Lives around the units' turns.
   */
  class CUnitTicksAhead
  {
  public:
    explicit CUnitTicksAhead(Sim& sim);
    ~CUnitTicksAhead();
    CUnitTicksAhead(const CUnitTicksAhead&) = delete;
    CUnitTicksAhead& operator=(const CUnitTicksAhead&) = delete;
  };

  /**
   * `entity`'s turn: writes its tick back when it was computed ahead and still holds. False: the ordinary tick runs.
   */
  [[nodiscard]] bool UNIT_TickAhead(Entity& entity, int& result);

  struct SUnitTicksAheadCounts
  {
    std::uint64_t mCommitted;
    std::uint64_t mOutOfDate;  // computed, then dropped
    std::uint64_t mOrdinary;   // could not be computed ahead
    std::uint64_t mUnknown;    // no worker looked at the unit
    std::uint64_t mSteps;      // steps with ticks computed ahead
    std::uint64_t mMostMovers; // the most units that moved in one step
    std::uint64_t mFlights;    // how many of mCommitted were aircraft
    std::uint64_t mHovers;     // and how many hovered
    std::uint64_t mFloats;     // and how many were on or under the water
    // Of sim_UnitTicksAheadCheck.
    std::uint64_t mChecked;
    std::uint64_t mStale;    // an input had changed and nothing said so, or the record is wrong: has to stay 0
    std::uint64_t mNeedless; // dropped, though every input was as before
  };
  /**
   * Logs the counts of the process so far.
   */
  void UNIT_ReportTicksAhead();
  /**
   * Counts of the whole process so far.
   */
  [[nodiscard]] const SUnitTicksAheadCounts& UNIT_TicksAheadCounts() noexcept;
#endif
} // namespace moho
