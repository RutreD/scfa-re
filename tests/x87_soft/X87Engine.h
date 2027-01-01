// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/NanSign.h"

#include <concepts>
#include <cstddef>

/**
 * The tests compare with the x87 unit, so their numbers have the unit's NaNs. The routines take and give the engine's,
 * which differ on ARM64 (platform/NanSign.h).
 */
namespace x87_tests
{
  template <std::size_t kCount>
  struct Lanes
  {
    float lane[kCount];

    [[nodiscard]] operator const float*() const noexcept
    {
      return lane;
    }
  };

  /**
   * Turns numbers in place: once before a routine that works on memory, once after it.
   */
  template <std::size_t kCount>
  void TurnAll(
    float (&numbers)[kCount]
  ) noexcept
  {
    for (float& number : numbers) {
      number = platform::NanToPc(number);
    }
  }

  template <typename Value>
  [[nodiscard]] Value Turned(
    const Value& value
  ) noexcept
  {
    if constexpr (std::floating_point<Value>) {
      return platform::NanToPc(value);
    } else {
      return value;
    }
  }

  template <std::size_t kCount>
  [[nodiscard]] Lanes<kCount> Turned(
    const float (&numbers)[kCount]
  ) noexcept
  {
    Lanes<kCount> turned;
    for (std::size_t i = 0; i < kCount; ++i) {
      turned.lane[i] = platform::NanToPc(numbers[i]);
    }
    return turned;
  }

  /**
   * `kRoutine` as the engine calls it, for operands and a result with the unit's NaNs.
   */
  template <auto kRoutine, typename... Values>
  [[nodiscard]] auto AsUnit(
    const Values&... values
  ) noexcept
  {
    return Turned(kRoutine(Turned(values)...));
  }

  /**
   * The same for a routine that stores its results. `dest` is none of its operands.
   */
  template <auto kRoutine, std::size_t kCount, typename... Values>
  void AsUnitInto(
    float (&dest)[kCount],
    const Values&... values
  ) noexcept
  {
    kRoutine(dest, Turned(values)...);
    TurnAll(dest);
  }
} // namespace x87_tests
