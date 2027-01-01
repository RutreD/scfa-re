// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): a double rounded to the 24 bits of the x87 at _PC_24.
#pragma once

#include "legacy/math/x87/fast/Binary64.h"

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * The bits a 24-bit significand drops from a double's, and the midpoint among them.
   */
  constexpr u64 kDropped = (u64{1} << 29) - 1;
  constexpr u64 kMidpoint = u64{1} << 28;

  /**
   * v to 24 bits, for a normal v known not to be a midpoint.
   */
  [[nodiscard, gnu::always_inline]] inline double Round24Decided(
    const double v
  ) noexcept
  {
    return FromBits((Bits(v) + kMidpoint) & ~kDropped);
  }

  /**
   * The same for a v that is a normal float in size: by way of a float, it never leaves the vector registers.
   */
  [[nodiscard, gnu::always_inline]] inline double Round24AsFloat(
    const double v
  ) noexcept
  {
    return static_cast<double>(static_cast<float>(v));
  }

  /**
   * @brief v to 24 bits, ties to even, for zero and normal doubles.
   *
   * For a sum, product, quotient or root of 24-bit values formed in double this is the exact
   * result's own rounding: 53 >= 2 * 24 + 2 bits make the double rounding innocuous
   * ([Figueroa 1995](https://doi.org/10.1145/221332.221334)).
   */
  [[nodiscard, gnu::always_inline]] inline double Round24Even(
    const double v
  ) noexcept
  {
    const u64 bits = Bits(v);
    return FromBits((bits + (kMidpoint - 1) + ((bits >> 29) & 1)) & ~kDropped);
  }

  /**
   * hi + lo to 24 bits, ties to even; hi normal, |lo| <= ulp(hi) / 2.
   */
  [[nodiscard, gnu::always_inline]] inline double Round24Sum(
    const double hi,
    const double lo
  ) noexcept
  {
    const u64 bits = Bits(hi);
    if ((bits & kDropped) != kMidpoint) [[likely]] {
      return Round24Decided(hi);
    }
    if (lo == 0.0) {
      return Round24Even(hi);
    }
    return FromBits(((lo > 0) == (hi > 0)) ? ((bits + kMidpoint) & ~kDropped) : (bits & ~kDropped));
  }
} // namespace fa::x87::fast
