// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): an x87 register in software, and the values it can hold.
#pragma once

#include "legacy/math/x87/common/WideInt.h"

#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  enum class Class : std::uint8_t
  {
    Zero,
    Finite,
    Infinity,
    NaN,
  };

  /**
   * An x87 register. Finite: value = sig * 2^(exp - 63), sig with bit 63 set (an extended
   * denormal has exp == kMinExp and bit 63 clear). NaN: sig is the payload with bit 63 set,
   * bit 62 the quiet bit.
   */
  struct Ext
  {
    u64 sig = 0;
    std::int32_t exp = 0;
    bool negative = false;
    Class cls = Class::Zero;
  };

  constexpr std::int32_t kMinExp = -16382;
  constexpr std::int32_t kMaxExp = 16383;
  constexpr u64 kIntegerBit = 0x8000000000000000ull;
  constexpr u64 kQuietBit = 0x4000000000000000ull;

  /**
   * The precision-control widths the routines use.
   */
  enum Precision : int
  {
    P24 = 24,
    P53 = 53,
    P64 = 64,
  };

  [[nodiscard]] constexpr Ext Zero(
    const bool negative
  ) noexcept
  {
    return Ext{0, 0, negative, Class::Zero};
  }

  [[nodiscard]] constexpr Ext Infinity(
    const bool negative
  ) noexcept
  {
    return Ext{kIntegerBit, kMaxExp + 1, negative, Class::Infinity};
  }

  /**
   * The real indefinite: what an invalid operation leaves (0xFFC00000 once stored as a float).
   */
  [[nodiscard]] constexpr Ext Indefinite() noexcept
  {
    return Ext{kIntegerBit | kQuietBit, kMaxExp + 1, true, Class::NaN};
  }

  [[nodiscard]] constexpr Ext Finite(
    const bool negative,
    const std::int32_t exp,
    const u64 sig
  ) noexcept
  {
    return Ext{sig, exp, negative, Class::Finite};
  }

  [[nodiscard]] constexpr Ext Negate(
    Ext a
  ) noexcept
  {
    a.negative = !a.negative;
    return a;
  }

  [[nodiscard]] constexpr Ext Abs(
    Ext a
  ) noexcept
  {
    a.negative = false;
    return a;
  }

  [[nodiscard]] constexpr Ext Quiet(
    Ext a
  ) noexcept
  {
    a.sig |= kQuietBit;
    return a;
  }

  [[nodiscard]] constexpr bool IsSignaling(
    const Ext& a
  ) noexcept
  {
    return a.cls == Class::NaN && (a.sig & kQuietBit) == 0;
  }

  /**
   * The x87's choice between two NaN operands (at least one is a NaN; Intel SDM vol.
   */
  [[nodiscard]] constexpr Ext PropagateNaN(
    const Ext a,
    const Ext b
  ) noexcept
  {
    if (a.cls != Class::NaN) {
      return Quiet(b);
    }
    if (b.cls != Class::NaN) {
      return Quiet(a);
    }
    if (IsSignaling(a) != IsSignaling(b)) {
      return Quiet(IsSignaling(a) ? b : a);
    }
    if (a.sig != b.sig) {
      return Quiet(a.sig > b.sig ? a : b);
    }
    return Quiet(a.negative ? b : a);
  }
} // namespace fa::x87::detail
