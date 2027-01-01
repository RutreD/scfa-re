// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): how the fast kernels keep their constants.
#pragma once

#include <cstddef>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  // GUARDED(speed): the kernels load their constants from memory, two at a time from one base register.
  //   Why: a compiler tuned for a chip that fuses mov/movk (every Apple one, Cortex-A76 and later) builds
  //     each 64-bit constant from five instructions instead of one load, and a sine has fifteen of them.
  //   Evidence: Exp 3.07 to 2.79 ns, Ln 2.21 to 1.94 ns, LnQuotient 3.19 to 2.71 ns on an Apple M4:
  //     https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings
  //   Guard: x87_codegen_shape fails on the first constant built from `movk` in a routine:
  //     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Shape.cmake
  //   To change it: measure every routine, then update this block, its doc entry and its guard together.

  /**
   * Two cache lines of 64 bytes, one of Apple's: a table that fits starts and ends in one of them.
   */
  inline constexpr std::size_t kTableAlignment = 128;

  /**
   * `values`, with where they are hidden from the optimizer: it can no longer replace a load by the value.
   */
  template <class T>
  [[nodiscard, gnu::always_inline]] inline const T* Loaded(
    const T* values
  ) noexcept
  {
    __asm__("" : "+r"(values));
    return values;
  }

  /**
   * Constants a kernel reads by position and always from memory.
   */
  template <std::size_t kCount>
  struct alignas(
    kTableAlignment
  ) Constants
  {
    double values[kCount];

    [[nodiscard, gnu::always_inline]] double operator[](
      const std::size_t index
    ) const noexcept
    {
      return Loaded(values)[index];
    }
  };
  template <class... Values>
  Constants(Values...) -> Constants<sizeof...(Values)>;

  /**
   * One such constant, which reads as the double it is.
   */
  struct Constant
  {
    double value;

    [[nodiscard, gnu::always_inline]] operator double() const noexcept
    {
      return *Loaded(&value);
    }
  };
} // namespace fa::x87::fast
