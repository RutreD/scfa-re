// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

#include "moho/unit/UnitTickStamps.h"
#include "platform/PlatformDefines.h"

namespace moho
{
#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PathWorkLater, PathAhead.h): path queues wait for their searches.
   */
  inline constinit std::atomic<bool> gPathWorkWaits{false};
  [[nodiscard]] inline bool PATH_WorkWaits() noexcept
  {
    return gPathWorkWaits.load(std::memory_order_relaxed);
  }
  void PATH_FinishArmyWork();
  /**
   * The unit states a path queue writes: PathFinding, ProblemGettingToGoal, NeedToTerminateTask. No search reads them.
   */
  inline constexpr std::uint64_t kPathUnitStates = std::uint64_t{7} << 23;
#endif

  /**
   * Added in our engine implementation: a field the sim thread writes while a sim worker may read it.
   */
  template <class T>
  [[nodiscard]] inline T SIM_SharedRead(
    const T& field
  ) noexcept
  {
    static_assert(std::is_trivially_copyable_v<T>);
#if SCFA_ARCH_64BIT // order/threads-and-memory#work-on-several-threads
    return std::atomic_ref<T>(const_cast<T&>(field)).load(std::memory_order_relaxed);
#else
    return field;
#endif
  }

  template <class T>
  inline void SIM_SharedWrite(
    T& field,
    const std::type_identity_t<T> value // not deduced: `field | 1ull` is unsigned long long where T is unsigned long
  ) noexcept
  {
    static_assert(std::is_trivially_copyable_v<T>);
#if SCFA_ARCH_64BIT // order/threads-and-memory#work-on-several-threads
    if constexpr (std::is_unsigned_v<T> && sizeof(T) == sizeof(std::uint64_t)) {
      const auto changed = static_cast<std::uint64_t>(field ^ value);
      UNIT_NoteStates(&field, changed); // a unit's states, sim_UnitTicksAhead
      if (PATH_WorkWaits() && (changed & ~kPathUnitStates) != 0u) [[unlikely]] {
        PATH_FinishArmyWork();
        // A queue may have written this unit's path states since `value` was worked out: only what changes counts.
        std::atomic_ref<T>(field).fetch_xor(static_cast<T>(changed), std::memory_order_relaxed);
        return;
      }
    }
    std::atomic_ref<T>(field).store(value, std::memory_order_relaxed);
#else
    field = value;
#endif
  }
} // namespace moho
