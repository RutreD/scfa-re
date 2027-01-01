// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87 routines with an arctangent, in software (legacy/math/X87Soft.h).
// This file chooses how each one runs: on the fast path where that settles the bits, else on the model of the x87 unit.
//
// Pure functions of their arguments: no state, and no use of the thread\'s floating-point mode beyond round-to-nearest,
// which the game never changes.
#include "legacy/math/X87Soft.h"

#include "legacy/math/X87Routines.h"
#include "legacy/math/x87/common/EngineNaN.h"
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/model/Angles.h"

namespace fa::x87
{
  using namespace detail;

  // What a fast path leaves undecided, from the entry's own operands: see GUARDED(speed) in X87SoftTrig.cpp.
  namespace
  {
    [[gnu::cold, gnu::noinline]] float Atan2DifferenceRare(
      const float firstY,
      const float firstX,
      const float secondY,
      const float secondX
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::RetryAtan2Difference(firstY, firstX, secondY, secondX, out)) {
          return out;
        }
      }
      return Exact<exact::Atan2Difference>(firstY, firstX, secondY, secondX);
    }
  } // namespace

  float Atan2f(
    const float y,
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Atan2f(y, x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Atan2f>(y, x);
  }

  double Acos(
    const double x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      double out;
      if (fast::Acos(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Acos>(x);
  }

  double Asin(
    const double x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      double out;
      if (fast::Asin(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Asin>(x);
  }

  float Acosf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Acosf(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Acosf>(x);
  }

  float Asinf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Asinf(x, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Asinf>(x);
  }

  float Atan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Atan2Difference(firstY, firstX, secondY, secondX, out)) [[likely]] {
        return out;
      }
    }
    return Atan2DifferenceRare(firstY, firstX, secondY, secondX);
  }

  float Atan2Plus(
    const float y,
    const float x,
    const float addend
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Atan2Plus(y, x, addend, out)) [[likely]] {
        return out;
      }
    }
    return Exact<exact::Atan2Plus>(y, x, addend);
  }
} // namespace fa::x87

#if SCFA_SOFT_X87 // math/rounding#x87-in-software
/**
 * The routines' C names, for legacy/math/X87Math.cpp (legacy/math/X87Routines.h).
 */
extern "C" float __cdecl msvc8_x87_atan2f(
  const float y,
  const float x
) noexcept
{
  return fa::x87::Atan2f(y, x);
}
extern "C" double __cdecl msvc8_x87_acos(
  const double x
) noexcept
{
  return fa::x87::Acos(x);
}
extern "C" double __cdecl msvc8_x87_asin(
  const double x
) noexcept
{
  return fa::x87::Asin(x);
}
extern "C" float __cdecl msvc8_x87_acosf(
  const float x
) noexcept
{
  return fa::x87::Acosf(x);
}
extern "C" float __cdecl msvc8_x87_asinf(
  const float x
) noexcept
{
  return fa::x87::Asinf(x);
}
extern "C" float __cdecl msvc8_x87_atan2_difference(
  const float firstY,
  const float firstX,
  const float secondY,
  const float secondX
) noexcept
{
  return fa::x87::Atan2Difference(firstY, firstX, secondY, secondX);
}
extern "C" float __cdecl msvc8_x87_atan2_plus(
  const float y,
  const float x,
  const float addend
) noexcept
{
  return fa::x87::Atan2Plus(y, x, addend);
}
#endif
