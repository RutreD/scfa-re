// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): arithmetic in double for the fast paths: pairs of lanes, a rounding to an integer,
// and sums and products without error.
#pragma once

#include "legacy/math/x87/common/HostFp.h"
#include "legacy/math/x87/common/IeeeBits.h"
#include "legacy/math/x87/common/WideInt.h"
#include "platform/NanSign.h"

#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  using detail::Abs;
  using detail::Bits;
  using detail::Fma;
  using detail::FromBits;
  using detail::i64;
  using detail::PowerOfTwo;
  using detail::Sqrt;
  using detail::u64;

  /**
   * Two calls at once: the kernels below take a double or a pair of them.
   */
  using Double2 = double __attribute__((ext_vector_type(2)));
  using Word2 = std::int64_t __attribute__((ext_vector_type(2)));

  [[nodiscard, gnu::always_inline]] inline Double2 Fma(
    const Double2 a,
    const Double2 b,
    const Double2 c
  ) noexcept
  {
    return __builtin_elementwise_fma(a, b, c);
  }

  /**
   * The nearest integer, ties to even, for |v| < 2^51.
   */
  [[nodiscard, gnu::always_inline]] inline double RoundToInteger(
    const double v
  ) noexcept
  {
    return (v + 0x1.8p52) - 0x1.8p52;
  }

  /**
   * Whether v is neither zero, infinite nor NaN (a float or a double below 2^1000).
   */
  [[nodiscard, gnu::always_inline]] inline bool IsFiniteNonzero(
    const double v
  ) noexcept
  {
    return Abs(v) < 0x1p1000 && v != 0.0;
  }

  /**
   * hi + lo, hi the double nearest their sum.
   */
  struct Pair
  {
    double hi;
    double lo;
  };

  /**
   * a * b without error, for a product that is zero or at least 2^-969 in size and does not overflow.
   */
  [[nodiscard, gnu::always_inline]] inline Pair ExactProduct(
    const double a,
    const double b
  ) noexcept
  {
    const double p = a * b;
    return {p, Fma(a, b, -platform::Product(p))};
  }

  /**
   * a + b without error, for finite a and b of any order whose sum does not overflow
   * ([TwoSum](https://doi.org/10.1137/030601818)).
   */
  [[nodiscard, gnu::always_inline]] inline Pair ExactSum(
    const double a,
    const double b
  ) noexcept
  {
    const double s = a + b;
    const double back = s - a;
    return {s, (a - (s - back)) + (b - back)};
  }
} // namespace fa::x87::fast
