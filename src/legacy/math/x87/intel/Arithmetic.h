// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87's add, subtract, multiply, divide, square root and scale under precision control.
#pragma once

#include "legacy/math/x87/common/HostFp.h"
#include "legacy/math/x87/intel/Round.h"

#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  [[nodiscard]] inline Ext Add(
    const Ext& a,
    const Ext& b,
    const int bits
  ) noexcept
  {
    if (a.cls == Class::NaN || b.cls == Class::NaN) {
      return PropagateNaN(a, b);
    }
    if (a.cls == Class::Infinity) {
      return (b.cls == Class::Infinity && b.negative != a.negative) ? Indefinite() : a;
    }
    if (b.cls == Class::Infinity) {
      return b;
    }
    if (a.cls == Class::Zero && b.cls == Class::Zero) {
      return Zero(a.negative && b.negative);
    }
    if (a.cls == Class::Zero) {
      return Round(b.negative, b.exp, static_cast<u128>(b.sig) << 64, false, bits);
    }
    if (b.cls == Class::Zero) {
      return Round(a.negative, a.exp, static_cast<u128>(a.sig) << 64, false, bits);
    }
    // value = M * 2^(exp - 126): the integer bit at 126 leaves room for a carry.
    const Ext& big = a.exp >= b.exp ? a : b;
    const Ext& small = a.exp >= b.exp ? b : a;
    const u128 bigM = static_cast<u128>(big.sig) << 63;
    const u128 smallM = ShiftRightJam(static_cast<u128>(small.sig) << 63, big.exp - small.exp);
    if (big.negative == small.negative) {
      return Round(big.negative, big.exp + 1, bigM + smallM, false, bits);
    }
    if (bigM == smallM) {
      return Zero(false);
    }
    if (bigM > smallM) {
      return Round(big.negative, big.exp + 1, bigM - smallM, false, bits);
    }
    return Round(small.negative, big.exp + 1, smallM - bigM, false, bits);
  }

  [[nodiscard]] inline Ext Sub(
    const Ext& a,
    const Ext& b,
    const int bits
  ) noexcept
  {
    if (a.cls == Class::NaN || b.cls == Class::NaN) {
      return PropagateNaN(a, b);
    }
    return Add(a, Negate(b), bits);
  }

  [[nodiscard]] inline Ext Mul(
    const Ext& a,
    const Ext& b,
    const int bits
  ) noexcept
  {
    if (a.cls == Class::NaN || b.cls == Class::NaN) {
      return PropagateNaN(a, b);
    }
    const bool negative = a.negative != b.negative;
    if (a.cls == Class::Infinity || b.cls == Class::Infinity) {
      return (a.cls == Class::Zero || b.cls == Class::Zero) ? Indefinite() : Infinity(negative);
    }
    if (a.cls == Class::Zero || b.cls == Class::Zero) {
      return Zero(negative);
    }
    return Round(negative, a.exp + b.exp + 1, static_cast<u128>(a.sig) * b.sig, false, bits);
  }

  [[nodiscard]] inline Ext Div(
    const Ext& a,
    const Ext& b,
    const int bits
  ) noexcept
  {
    if (a.cls == Class::NaN || b.cls == Class::NaN) {
      return PropagateNaN(a, b);
    }
    const bool negative = a.negative != b.negative;
    if (a.cls == Class::Infinity) {
      return b.cls == Class::Infinity ? Indefinite() : Infinity(negative);
    }
    if (b.cls == Class::Infinity) {
      return Zero(negative);
    }
    if (b.cls == Class::Zero) {
      return a.cls == Class::Zero ? Indefinite() : Infinity(negative);
    }
    if (a.cls == Class::Zero) {
      return Zero(negative);
    }
    // a / b = (A * 2^64 / B) * 2^(ea - eb - 64); then quotient bits until there are 67.
    const u128 numerator = static_cast<u128>(a.sig) << 64;
    u128 quotient = numerator / b.sig;
    u128 remainder = numerator % b.sig;
    std::int32_t exp = a.exp - b.exp - 64 + 127;
    while ((quotient >> 66) == 0) {
      quotient <<= 1;
      remainder <<= 1;
      if (remainder >= b.sig) {
        remainder -= b.sig;
        quotient |= 1;
      }
      --exp;
    }
    return Round(negative, exp, quotient, remainder != 0, bits);
  }

  /**
   * floor(sqrt(n)) for n < 2^127.
   */
  [[nodiscard]] inline u64 IntegerSqrt(
    const u128 n
  ) noexcept
  {
    auto root = static_cast<u64>(Sqrt(static_cast<double>(n)));
    if (root != 0) {
      root = static_cast<u64>((static_cast<u128>(root) + n / root) >> 1);
    }
    while (static_cast<u128>(root) * root > n) {
      --root;
    }
    while (static_cast<u128>(root + 1) * (root + 1) <= n) {
      ++root;
    }
    return root;
  }

  [[nodiscard]] inline Ext Sqrt(
    const Ext& a,
    const int bits
  ) noexcept
  {
    if (a.cls == Class::NaN) {
      return Quiet(a);
    }
    if (a.cls == Class::Zero) {
      return a;
    }
    if (a.negative) {
      return Indefinite();
    }
    if (a.cls == Class::Infinity) {
      return a;
    }
    u64 sig = a.sig;
    std::int32_t exp = a.exp;
    if ((sig & kIntegerBit) == 0) {
      const int leading = std::countl_zero(sig);
      sig <<= leading;
      exp -= leading;
    }
    // a = sig * 2^(exp - 63) = N * 2^(exp - 63 - shift), with that exponent even and N < 2^127.
    const int shift = ((exp - 63 - 62) & 1) == 0 ? 62 : 63;
    const u128 n = static_cast<u128>(sig) << shift;
    u128 root = IntegerSqrt(n);
    u128 remainder = n - root * root;
    // Three more root bits, digit by digit.
    for (int i = 0; i < 3; ++i) {
      const u128 trial = (root << 2) + 1;
      remainder <<= 2;
      root <<= 1;
      if (remainder >= trial) {
        remainder -= trial;
        root |= 1;
      }
    }
    const std::int32_t halfExp = (exp - 63 - shift) / 2 - 3;
    return Round(false, halfExp + 127, root, remainder != 0, bits);
  }

  /**
   * fscale: a * 2^trunc(b), exact apart from the range's edges.
   */
  [[nodiscard]] inline Ext Scale(
    const Ext& a,
    const Ext& b
  ) noexcept
  {
    if (a.cls == Class::NaN || b.cls == Class::NaN) {
      return PropagateNaN(a, b);
    }
    if (b.cls == Class::Infinity) {
      if (a.cls == Class::Zero) {
        return b.negative ? a : Indefinite();
      }
      if (a.cls == Class::Infinity) {
        return b.negative ? Indefinite() : a;
      }
      return b.negative ? Zero(a.negative) : Infinity(a.negative);
    }
    if (a.cls != Class::Finite || b.cls == Class::Zero) {
      return a;
    }
    // trunc(b), clamped far beyond where the result over- or underflows.
    std::int32_t n = 0;
    if (b.exp >= 0) {
      n = b.exp >= 20 ? (1 << 20) : static_cast<std::int32_t>(b.sig >> (63 - b.exp));
      if (b.negative) {
        n = -n;
      }
    }
    return Round(a.negative, a.exp + n, static_cast<u128>(a.sig) << 64, false, P64);
  }
} // namespace fa::x87::detail
