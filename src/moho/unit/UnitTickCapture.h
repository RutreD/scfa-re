// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "moho/sim/GroundView.h"
#include "platform/PlatformDefines.h"

/**
 * Added in our engine implementation (64-bit): the side of the split unit tick (`UnitTickCompute.h`) that knows the
 * live unit: it fills the input, and compares a record with what the ordinary tick did. `UnitTickAhead.h` writes it
 * back.
 */
namespace moho
{
  class Entity;
  class Unit;
  enum class EUnitTickSerial : std::uint8_t;
  struct SUnitTickInput;
  struct SUnitTickRecord;

#if SCFA_ARCH_64BIT
  /**
   * Every split tick is computed first, then the ordinary tick runs and is compared with the record.
   */
  extern bool sim_UnitComputeCheck;

  /**
   * Runs `entity`'s tick checked. False: nothing was done and the ordinary tick has to run.
   */
  [[nodiscard]] bool UNIT_TickSplit(Entity& entity, int& result);

  /**
   * Which part of an object a tick read, for the stamps of `UnitTickStamps.h`.
   */
  enum class EUnitInputPart : std::uint8_t
  {
    Own,   // what only the unit's own tick reads
    Seen,  // what the ticks of others read of it
    Alive, // only whether it lives
    Whole
  };
  inline constexpr std::uint32_t kUnitInputKeyBits = 17u;

  [[nodiscard]] inline std::uint32_t UNIT_InputKey(
    const void* const object,
    const EUnitInputPart part
  ) noexcept
  {
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(object));
    return static_cast<std::uint32_t>(
      ((address << 2u | static_cast<std::uint64_t>(part)) * 0x9E3779B97F4A7C15ull) >> (64u - kUnitInputKeyBits)
    );
  }

  /**
   * The objects a tick read besides its unit's plain values. More than `kMax` counts, but isn't kept.
   */
  struct SUnitTickReads
  {
    static constexpr std::uint32_t kMax = 96u;

    std::uint32_t mCount;
    std::uint32_t mKeys[kMax];
    SMapBox mGathered; // where the unit looked for contacts

    void Add(
      const std::uint32_t key
    ) noexcept
    {
      if (mCount < kMax) {
        mKeys[mCount] = key;
      }
      ++mCount;
    }
    void AddSeen(const Entity& entity) noexcept;
    void AddAlive(const Entity& entity) noexcept;
    void AddObject(
      const void* const object
    ) noexcept
    {
      if (object != nullptr) {
        Add(UNIT_InputKey(object, EUnitInputPart::Whole));
      }
    }
  };

  /**
   * Whether the split tick is for this kind of unit at all: it moves on the ground or the water, hovers or
   * flies.
   */
  [[nodiscard]] bool UNIT_MayTickSplit(const Unit& unit) noexcept;

  /**
   * Whether `unit` has a target its flight would follow. One without can only get one from a script or its attacker.
   */
  [[nodiscard]] bool UNIT_FliesAtTarget(const Unit& unit);

  /**
   * Fills `input` from a unit that has a motion, without changing anything, or says why its tick can't be split.
   * `ahead`: its turn has not come, so what others change without a trace until then can't be read.
   */
  [[nodiscard]] EUnitTickSerial
  UNIT_CaptureTick(const Unit& unit, bool ahead, SUnitTickInput& input, SUnitTickReads& reads);

  /**
   * How UNIT_CheckTick has the unit tick; gives the task's status.
   */
  struct SCheckedTickRun
  {
    int (*mRun)(Unit& unit, const void* context);
    const void* mContext;
  };

  /**
   * Runs the unit's ordinary tick, or `run`, and names the first thing it left otherwise than `record` says, or gives
   * null. Every byte of the unit and its motion is compared, except the fields SkipUnitLinks and SkipMotionLinks name.
   */
  [[nodiscard]] const char* UNIT_CheckTick(
    Unit& unit,
    const SUnitTickInput& input,
    const SUnitTickRecord& record,
    int& result,
    const SCheckedTickRun* run = nullptr
  );

  /**
   * Logs what the split ticks covered so far, and starts the counts anew.
   */
  void UNIT_ReportSplitTicks();
#endif
} // namespace moho
