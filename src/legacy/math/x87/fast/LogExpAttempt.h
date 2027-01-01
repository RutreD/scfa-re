// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the routines with a logarithm or a power, on the fast kernels.
// Decide.h says what they return.
#pragma once

#include "legacy/math/x87/fast/Decide.h"
#include "legacy/math/x87/fast/ErrorBound.h"
#include "legacy/math/x87/fast/ExpKernel.h"
#include "legacy/math/x87/fast/LogKernel.h"

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * Whether x is positive, normal and finite: Ln()'s operands.
   */
  [[nodiscard, gnu::always_inline]] inline bool IsPositiveNormal(
    const float x
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(x) - 0x00800000U < 0x7F000000U;
  }

  /**
   * The same for a double, below 2^1023.
   */
  [[nodiscard, gnu::always_inline]] inline bool IsPositiveNormal(
    const double x
  ) noexcept
  {
    return (Bits(x) >> 52) - 1 < 2045;
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Pow(
    const double x,
    const double y,
    double& out
  ) noexcept
  {
    const ExpConstants* const k = Loaded(&kExp);
    const double t = Ln<LogFor::Power>(x) * Loaded(&kLog)->log2 * y;
    if (!(IsPositiveNormal(x) && Abs(t) < 1000.0)) [[unlikely]] { // an infinite or undefined y fails as t
      return false;
    }
    // Relative, which a t below 2^-960 may lose with its last digits. Its error is then below 2^-960 too, and the whole
    // power below, which leaves 2^-26 of room, answers it.
    const double margin = Abs(t) * kPowArgumentRelative * kMarginScale;
    const double n = (t + k->integer) - k->integer;
    const double f = t - n; // exact
    float fraction;
    if (!(Abs(f) + margin < 0.5 && DecideFloatWithin(f, margin, fraction))) [[unlikely]] {
      if (!(Abs(f) + margin < 0x1p-26)) {
        return false;
      }
      fraction = 0.0f; // 1 + (2^f - 1) rounds to 1 for every such f, whichever it is: a whole power
    }
    // The nearest 1/128 is taken of t, which is there before the fraction is rounded.
    const double steps = Fma(t, 128.0, k->integer);
    const double r = Fma(Fma(n, -128.0, steps - k->integer), k->step, static_cast<double>(fraction)); // exact
    const double power = Exp2(Bits(steps), r);
    if (!FarFromMidpoint24(Bits(power), kPowerMargin * kMarginScale)) [[unlikely]] {
      return false;
    }
    out = Round24Decided(power);
    return true;
  }

  /**
   * @brief Pow() of a power of two with an exponent of whole halves, whose half powers Pow() declines.
   *
   * Every step up to the exponential is exact there: the logarithm is a whole number and the exponent
   * leaves a fraction of 0 or a half. 2^(1/2) at _PC_24 is 0x1.6a09e6p+0.
   */
  [[nodiscard, gnu::cold, gnu::noinline]] inline bool PowOfPowerOfTwo(
    const double x,
    const double y,
    double& out
  ) noexcept
  {
    if (x == 1.0 && Abs(y) < __builtin_inf()) {
      out = 1.0;
      return true;
    }
    constexpr u64 kFraction = (u64{1} << 52) - 1;
    const double halves = y * 2.0;
    if (!(x >= 0x1p-1022 && x < 0x1p1023 && (Bits(x) & kFraction) == 0 && Abs(halves) < 0x1p20 &&
          halves == RoundToInteger(halves))) {
      return false;
    }
    const i64 exponentHalves = (static_cast<i64>(Bits(x) >> 52) - 1023) * static_cast<i64>(halves);
    if (exponentHalves <= -2000 || exponentHalves >= 2000) {
      return false;
    }
    out = PowerOfTwo(exponentHalves >> 1) * ((exponentHalves & 1) != 0 ? 0x1.6a09e6p+0 : 1.0);
    return true;
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool IntrinsicExp(
    const float x,
    float& out
  ) noexcept
  {
    // Rounding does not depend on the scale, so 2^t is rounded whole and not its fraction's power. Within the limit
    // the result is a normal float. A product below the normal floats loses digits here that the register keeps: at
    // most 2^-150, which changes the power by less than 2^-150.
    const ExpConstants* const k = Loaded(&kExp);
    const double product = static_cast<double>(x) * k->l2e;
    const double t = Round24AsFloat(product);
    const double steps = Fma(t, 128.0, k->integer);
    const double r = Fma(steps - k->integer, k->step, t); // exact
    return Abs(x) <= 87.0f && FarFromMidpoint24(Bits(product), kExpArgumentMargin * kMarginScale) &&
      DecideFloatInRange(Exp2(Bits(steps), r), kPowerMargin * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool IntrinsicLn(
    const float x,
    float& out
  ) noexcept
  {
    return IsPositiveNormal(x) && DecideFloatInRange(Ln(x), kLogMargin * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool IntrinsicLog10(
    const float x,
    float& out
  ) noexcept
  {
    return IsPositiveNormal(x) && DecideFloatInRange(Ln(x) * Loaded(&kLog)->lg, kLogMargin * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool IntrinsicLnQuotient(
    const float x,
    const double base,
    float& out
  ) noexcept
  {
    return IsPositiveNormal(x) && IsPositiveNormal(base) &&
      DecideFloat(Ln(x) / Ln(base), kLogQuotientMargin * kMarginScale, out); // both fldln2 factors cancel
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale,
    float& out
  ) noexcept
  {
    const double quotient = static_cast<double>(numerator) / static_cast<double>(denominator);
    if (!IsPositiveNormal(quotient)) {
      return false;
    }
    return DecideFloat(Ln(Round24Even(quotient)) * static_cast<double>(scale), kLogMargin * kMarginScale, out);
  }
} // namespace fa::x87::fast
