// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/NanSign.h"

#include <concepts>

#pragma clang fp contract(off)

/**
 * Between the engine and the model of the x87 unit, whose NaNs have the unit's sign: on ARM64 the engine holds every
 * NaN with the opposite one (platform/NanSign.h). Only the routines' slow way comes here, as the fast paths leave every
 * NaN to the model. On x86 and x86-64 this is the call alone.
 */
namespace fa::x87::detail
{
  /**
   * A routine's operand of several numbers.
   */
  template <int kCount>
  struct EngineLanes
  {
    const float* engine;

    [[nodiscard, gnu::always_inline]] operator const float*() const noexcept
    {
      return engine;
    }
  };

  /**
   * The same as the model takes it.
   */
  template <int kCount>
  struct ModelLanes
  {
    float lane[kCount];

    [[nodiscard]] operator const float*() const noexcept
    {
      return lane;
    }
  };

  template <typename Value>
  [[nodiscard]] inline Value Turned(
    const Value value
  ) noexcept
  {
    if constexpr (std::floating_point<Value>) {
      return platform::NanToPc(value);
    } else {
      return value;
    }
  }

  template <int kCount>
  [[nodiscard]] inline ModelLanes<kCount> Turned(
    const EngineLanes<kCount> lanes
  ) noexcept
  {
    ModelLanes<kCount> turned;
    for (int i = 0; i < kCount; ++i) {
      turned.lane[i] = platform::NanToPc(lanes.engine[i]);
    }
    return turned;
  }

  template <auto kModel, typename... Values>
  [[nodiscard, gnu::cold, gnu::noinline]] auto ExactTurned(
    const Values... values
  ) noexcept
  {
    return Turned(kModel(Turned(values)...));
  }

  /**
   * `kModel` of the engine's numbers, for the engine. An entry ends with this call and keeps nothing across it.
   */
  template <auto kModel, typename... Values>
  [[nodiscard, gnu::always_inline]] inline auto Exact(
    const Values... values
  ) noexcept
  {
    if constexpr (platform::kNanSignDiffers) {
      return ExactTurned<kModel>(values...);
    } else {
      return kModel(values...);
    }
  }

  /**
   * A number that a model loads: the engine's as the unit holds it, or the unit's own.
   */
  template <bool kOfEngine>
  [[nodiscard, gnu::always_inline]] inline float ToUnit(
    const float loaded
  ) noexcept
  {
    return kOfEngine ? platform::NanToPc(loaded) : loaded;
  }

  /**
   * A number that a model stores. A model that stores several turns each one by itself, as the lanes it still has to
   * load may lie in the same memory.
   */
  template <bool kOfEngine>
  [[nodiscard, gnu::always_inline]] inline float FromUnit(
    const float stored
  ) noexcept
  {
    return kOfEngine ? platform::NanFromPc(stored) : stored;
  }
} // namespace fa::x87::detail
