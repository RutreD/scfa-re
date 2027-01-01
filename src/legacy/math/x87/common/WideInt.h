// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): 128-bit integers for the software x87: leading zeros, a shift that keeps what it drops
// visible, and a division without the compiler runtime's.
#pragma once

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  using u64 = std::uint64_t;
  using i64 = std::int64_t;
  using u128 = unsigned __int128;
  using i128 = __int128;

  [[nodiscard]] constexpr int CountLeadingZeros(
    const u128 m
  ) noexcept
  {
    const u64 high = static_cast<u64>(m >> 64);
    return high != 0 ? std::countl_zero(high) : 64 + std::countl_zero(static_cast<u64>(m));
  }

  /**
   * m >> shift, with every bit shifted out ORed into the lowest one ("jamming").
   */
  [[nodiscard]] constexpr u128 ShiftRightJam(
    const u128 m,
    const int shift
  ) noexcept
  {
    if (shift <= 0) {
      return m;
    }
    if (shift >= 128) {
      return m != 0 ? 1 : 0;
    }
    return (m >> shift) | ((m << (128 - shift)) != 0 ? 1 : 0);
  }

  /**
   * n * 2^128 = quotient * d + remainder, with remainder < d.
   */
  struct Division
  {
    u128 quotient = 0;
    u128 remainder = 0;
  };

  /**
   * @brief floor((2^128 - 1) / d) - 2^64.
   * @pre d has its top bit set.
   * @note The `double` quotient and the Newton step only choose where the search starts. The remainder is
   * exact and the loops end only when it is in range, so neither the host's rounding nor its compiler can
   * change the result.
   */
  [[nodiscard, gnu::always_inline]] constexpr u64 ReciprocalOfWord(
    const u64 d
  ) noexcept
  {
    using i128 = __int128;
    const double seed = 0x1p127 / static_cast<double>(d); // in [2^63, 2^64]
    const u64 y = seed >= 0x1p64 ? ~u64{0} : static_cast<u64>(seed);
    const auto error = static_cast<i128>((u128{1} << 127) - static_cast<u128>(d) * y); // below 2^76
    const i128 step = ((error >> 32) * static_cast<i128>(y >> 32)) >> 62;
    u128 q = static_cast<u128>((static_cast<i128>(y) << 1) + step); // 2^128 / d
    auto rest = static_cast<i128>(~u128{0} - q * d);
    while (rest < 0) {
      --q;
      rest += d;
    }
    while (rest >= static_cast<i128>(d)) {
      ++q;
      rest -= d;
    }
    return static_cast<u64>(q);
  }

  /**
   * @brief floor((2^192 - 1) / d) - 2^64.
   * @pre d has its top bit set.
   * @see Algorithm 6 of Möller and Granlund, "Improved division by invariant integers",
   * https://doi.org/10.1109/TC.2010.143
   */
  [[nodiscard, gnu::always_inline]] constexpr u64 Reciprocal(
    const u128 d
  ) noexcept
  {
    const u64 d1 = static_cast<u64>(d >> 64);
    const u64 d0 = static_cast<u64>(d);
    u64 v = ReciprocalOfWord(d1);
    u64 p = d1 * v + d0;
    if (p < d0) {
      --v;
      if (p >= d1) {
        --v;
        p -= d1;
      }
      p -= d1;
    }
    const u128 t = static_cast<u128>(v) * d0;
    const u64 carry = static_cast<u64>(t >> 64);
    p += carry;
    if (p < carry) {
      --v;
      if (((static_cast<u128>(p) << 64) | static_cast<u64>(t)) >= d) {
        --v;
      }
    }
    return v;
  }

  /**
   * @brief The next 64 quotient bits: floor(rest * 2^64 / d), `rest` becoming the remainder.
   * @pre d has its top bit set, rest < d, and v is Reciprocal(d).
   * @see Algorithm 4 of the same paper, with a zero low word.
   */
  [[nodiscard, gnu::always_inline]] constexpr u64 NextQuotientWord(
    u128& rest,
    const u128 d,
    const u64 v
  ) noexcept
  {
    const u64 d1 = static_cast<u64>(d >> 64);
    const u64 d0 = static_cast<u64>(d);
    const u128 estimate = static_cast<u128>(v) * static_cast<u64>(rest >> 64) + rest;
    u64 q = static_cast<u64>(estimate >> 64);
    const u64 high = static_cast<u64>(rest) - q * d1;
    u128 r = (static_cast<u128>(high) << 64) - static_cast<u128>(d0) * q - d;
    ++q;
    if (static_cast<u64>(r >> 64) >= static_cast<u64>(estimate)) {
      --q;
      r += d;
    }
    if (r >= d) [[unlikely]] {
      ++q;
      r -= d;
    }
    rest = r;
    return q;
  }

  /**
   * @brief n * 2^128 / d, exactly.
   * @pre d has its top bit set and n < d.
   *
   * @warning GUARDED(speed): one reciprocal and multiplications, not the `/` of a 128-bit integer.
   * - **Why:** a processor without a 128-bit division calls a library routine for `/`. A model division
   *   takes 196 ns with it and 17 ns this way on an Apple M4, and was most of `fpatan`, `fyl2x` and `fptan`.
   * - **Evidence:** [the model's
   *   speed](https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#speed-of-the-exact-model).
   * - **Guard:**
   *   [`x87_codegen_shape`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Shape.cmake) fails when
   *   the exact logarithm calls the compiler's division.
   *   [`X87Division.*`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87SoftDivisionTests.cpp)
   *   check the result, which is the only one with quotient * d + remainder = n * 2^128 and remainder < d.
   * - **To change it:** measure a division and the model's routines again, then update this block and its doc
   *   entry together.
   */
  [[nodiscard, gnu::always_inline]] constexpr Division DivideFraction(
    const u128 n,
    const u128 d
  ) noexcept
  {
    const u64 v = Reciprocal(d);
    u128 rest = n;
    const u64 high = NextQuotientWord(rest, d, v);
    const u64 low = NextQuotientWord(rest, d, v);
    return Division{(static_cast<u128>(high) << 64) | low, rest};
  }
} // namespace fa::x87::detail
