// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87 routines with a logarithm or a power, in software (legacy/math/X87Soft.h).
// This file chooses how each one runs: on the fast path where that settles the bits, else on the model of the x87 unit.
//
// Pure functions of their arguments: no state, and no use of the thread\'s floating-point mode beyond round-to-nearest,
// which the game never changes.
#include "legacy/math/X87Soft.h"

#include "legacy/math/X87Routines.h"
#include "legacy/math/x87/common/EngineNaN.h"
#include "legacy/math/x87/fast/LogExpAttempt.h"
#include "legacy/math/x87/model/LogExp.h"

namespace fa::x87
{
  using namespace detail;

  // What a fast path leaves undecided, from the entry's own operands: see GUARDED(speed) in X87SoftTrig.cpp.
  namespace
  {
    [[gnu::cold, gnu::noinline]] double PowRare(
      const double x,
      const double y
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        double out;
        if (fast::PowOfPowerOfTwo(x, y, out)) {
          return out;
        }
      }
      return Exact<exact::Pow>(x, y);
    }
  } // namespace

  double Pow(
    const double x,
    const double y
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      double out;
      if (fast::Pow(x, y, out)) [[likely]] {
        return out;
      }
    }
    return PowRare(x, y);
  }

  float IntrinsicExp(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::IntrinsicExp(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::IntrinsicExp>(x);
  }

  float IntrinsicLn(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::IntrinsicLn(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::IntrinsicLn>(x);
  }

  float IntrinsicLog10(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::IntrinsicLog10(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::IntrinsicLog10>(x);
  }

  float IntrinsicLnQuotient(
    const float x,
    const double base
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::IntrinsicLnQuotient(x, base, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::IntrinsicLnQuotient>(x, base);
  }

  float ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::ScaledLnQuotient(numerator, denominator, scale, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::ScaledLnQuotient>(numerator, denominator, scale);
  }
} // namespace fa::x87

#if SCFA_SOFT_X87 // math/rounding#x87-in-software
/**
 * The routines' C names, for legacy/math/X87Math.cpp (legacy/math/X87Routines.h).
 */
extern "C" double __cdecl msvc8_x87_pow(
  const double x,
  const double y
) noexcept
{
  return fa::x87::Pow(x, y);
}
extern "C" float __cdecl msvc8_x87_intrinsic_exp(
  const float x
) noexcept
{
  return fa::x87::IntrinsicExp(x);
}
extern "C" float __cdecl msvc8_x87_intrinsic_ln(
  const float x
) noexcept
{
  return fa::x87::IntrinsicLn(x);
}
extern "C" float __cdecl msvc8_x87_intrinsic_log10(
  const float x
) noexcept
{
  return fa::x87::IntrinsicLog10(x);
}
extern "C" float __cdecl msvc8_x87_intrinsic_ln_quotient(
  const float x,
  const double base
) noexcept
{
  return fa::x87::IntrinsicLnQuotient(x, base);
}
extern "C" float __cdecl msvc8_x87_scaled_ln_quotient(
  const float numerator,
  const float denominator,
  const float scale
) noexcept
{
  return fa::x87::ScaledLnQuotient(numerator, denominator, scale);
}
#endif
