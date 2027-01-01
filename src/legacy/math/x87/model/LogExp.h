// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the routines of legacy/math/X87Math64.S with a logarithm or a power, on the model of
// the x87 unit, instruction by instruction with the register stack kept in named values.
// They define the results; the fast paths call them for what they leave undecided, so they are cold and out of line.
#pragma once

#include "legacy/math/x87/intel/Arithmetic.h"
#include "legacy/math/x87/intel/Convert.h"
#include "legacy/math/x87/intel/Exp.h"
#include "legacy/math/x87/intel/Log.h"

#pragma clang fp contract(off)

namespace fa::x87::exact
{
  using namespace detail;

  /**
   * The exp/pow tail: n = frndint(t); 2^(t - n) via f2xm1 and 1 + ., scaled by n.
   */
  [[nodiscard]] inline Ext TwoToThe(
    const Ext& t,
    const bool fromPow
  ) noexcept
  {
    const Ext n = RoundToInteger(t);
    Ext fraction;
    if (fromPow) {
      fraction = Negate(Sub(n, t, P24)); // fsubr st1, st0 (n - t); fxch; fchs
    } else {
      fraction = Sub(t, n, P24); // fsub st0, st1
    }
    const Ext power = Add(F2xm1(fraction), kFld1, P24); // f2xm1; fld1; faddp
    return Scale(power, n);                             // fscale; fstp st1
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline double Pow(
    const double x,
    const double y
  ) noexcept
  {
    const Ext t = Fyl2x(Load(y), Load(x)); // fld y; fld x; fyl2x
    return StoreDouble(TwoToThe(t, true));
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline float IntrinsicExp(
    const float x
  ) noexcept
  {
    const Ext t = Mul(Load(x), kFldL2e, P24); // fldl2e; fmulp
    return StoreFloat(TwoToThe(t, false));
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline float IntrinsicLn(
    const float x
  ) noexcept
  {
    return StoreFloat(Fyl2x(kFldLn2, Load(x)));
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline float IntrinsicLog10(
    const float x
  ) noexcept
  {
    return StoreFloat(Fyl2x(kFldLg2, Load(x)));
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline float IntrinsicLnQuotient(
    const float x,
    const double base
  ) noexcept
  {
    const Ext numerator = Fyl2x(kFldLn2, Load(x));
    const Ext denominator = Fyl2x(kFldLn2, Load(base));
    return StoreFloat(Div(numerator, denominator, P24)); // fdivp st1, st0
  }

  [[nodiscard, gnu::cold, gnu::noinline]] inline float ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale
  ) noexcept
  {
    const Ext quotient = Div(Load(numerator), Operand(denominator), P24);  // fdiv m32
    return StoreFloat(Mul(Fyl2x(kFldLn2, quotient), Operand(scale), P24)); // fmul m32
  }
} // namespace fa::x87::exact
