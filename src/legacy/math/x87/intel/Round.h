// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): how the x87 rounds a result to the precision control's width, and frndint.
#pragma once

#include "legacy/math/x87/intel/Register.h"

#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  /**
   * Rounds m (bit 127 the leading position) to its top `bits` bits, nearest-even; `sticky` stands for nonzero bits
   * below m. Returns true when rounding up carried out of bit 127 (m is then 2^127, one binade up).
   */
  [[nodiscard]] constexpr bool RoundTopBits(
    u128& m,
    const int bits,
    const bool sticky
  ) noexcept
  {
    const u128 unit = static_cast<u128>(1) << (128 - bits);
    const u128 half = unit >> 1;
    const u128 rest = m & (unit - 1);
    m -= rest;
    const bool up = rest > half || (rest == half && (sticky || (m & unit) != 0));
    if (!up) {
      return false;
    }
    m += unit;
    if (m == 0) {
      m = static_cast<u128>(1) << 127;
      return true;
    }
    return false;
  }

  /**
   * The register value sign * m * 2^(exp - 127) (plus a sticky remainder below m), rounded to `bits` significant
   * bits within the extended exponent range: an arithmetic result under precision control.
   */
  [[nodiscard]] inline Ext Round(
    const bool negative,
    std::int32_t exp,
    u128 m,
    const bool sticky,
    const int bits
  ) noexcept
  {
    if (m == 0) {
      return Zero(negative);
    }
    const int leading = CountLeadingZeros(m);
    m <<= leading;
    exp -= leading;
    if (exp < kMinExp) {
      m = ShiftRightJam(m, kMinExp - exp); // shifted-out bits jam into the lowest, far below
      exp = kMinExp;
    }
    if (RoundTopBits(m, bits, sticky)) {
      ++exp;
    }
    if (exp > kMaxExp) {
      return Infinity(negative);
    }
    const u64 sig = static_cast<u64>(m >> 64);
    if (sig == 0) {
      return Zero(negative);
    }
    return Finite(negative, exp, sig);
  }

  /**
   * frndint under round-to-nearest: the nearest integer, ties to even; exact.
   */
  [[nodiscard]] inline Ext RoundToInteger(
    const Ext& a
  ) noexcept
  {
    if (a.cls == Class::NaN) {
      return Quiet(a);
    }
    if (a.cls != Class::Finite || a.exp >= 63) {
      return a;
    }
    if (a.exp < -1) {
      return Zero(a.negative);
    }
    u128 m = static_cast<u128>(a.sig) << 64;
    std::int32_t exp = a.exp;
    if (a.exp == -1) {
      // [0.5, 1): one integer bit above the leading one.
      m >>= 1;
      exp = 0;
    }
    if (RoundTopBits(m, exp + 1, false)) {
      ++exp;
    }
    const u64 sig = static_cast<u64>(m >> 64);
    if (sig == 0) {
      return Zero(a.negative);
    }
    const int leading = std::countl_zero(sig);
    return Finite(a.negative, exp - leading, sig << leading);
  }
} // namespace fa::x87::detail
