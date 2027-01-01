// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87 routines with a sine, cosine or tangent, in software (legacy/math/X87Soft.h).
// This file chooses how each one runs: on the fast path where that settles the bits, else on the model of the x87 unit.
//
// Pure functions of their arguments: no state, and no use of the thread\'s floating-point mode beyond round-to-nearest,
// which the game never changes.
#include "legacy/math/X87Soft.h"

#include "legacy/math/X87Routines.h"
#include "legacy/math/x87/common/EngineNaN.h"
#include "legacy/math/x87/fast/TrigAttempt.h"
#include "legacy/math/x87/model/Trig.h"

namespace fa::x87
{
  using namespace detail;

  // GUARDED(speed): what a fast path leaves undecided, from the entry's own operands.
  //   Why: an entry whose last act is to jump here keeps nothing across a call, so its common path stores and loads no
  //     register. What the common path had computed is computed again.
  //   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings
  //   Guard: x87_codegen_shape fails when an entry sets up a stack frame before its first branch:
  //     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Shape.cmake
  //   To change it: measure the common path and count the rare one, then update this block, its doc entry and its
  //   guard.
  namespace
  {
    [[gnu::cold, gnu::noinline]] SineCosine SinCosfRare(
      const float x
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        SineCosine out;
        if (fast::SinCosf(x, out)) {
          return out;
        }
      }
      return {Sinf(x), Cosf(x)}; // one of the two is usually decided
    }

    [[gnu::cold, gnu::noinline]] float TanfRare(
      const float x
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::Tanf(x, out)) {
          return out;
        }
      }
      return Exact<exact::Tanf>(x);
    }

    [[gnu::cold, gnu::noinline]] float SinOfProductTimesRare(
      const float a,
      const float b,
      const float factor
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::SinOfProductTimes(a, b, factor, out)) {
          return out;
        }
      }
      return Exact<exact::SinOfProductTimes>(a, b, factor);
    }

    [[gnu::cold, gnu::noinline]] float SinfRare(
      const float x
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::Sinf(x, out)) {
          return out;
        }
      }
      return Exact<exact::Sinf>(x);
    }

    [[gnu::cold, gnu::noinline]] float CosfRare(
      const float x
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::Cosf(x, out)) {
          return out;
        }
      }
      return Exact<exact::Cosf>(x);
    }

    [[gnu::cold, gnu::noinline]] float SinTimesCosRare(
      const float sinArg,
      const float cosArg
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::SinTimesCos(sinArg, cosArg, out)) {
          return out;
        }
      }
      return Exact<exact::SinTimesCos>(sinArg, cosArg);
    }

    [[gnu::cold, gnu::noinline]] float CosTimesCosRare(
      const float firstArg,
      const float secondArg
    ) noexcept
    {
      if constexpr (detail::kHardwareFma) {
        float out;
        if (fast::CosTimesCos(firstArg, secondArg, out)) {
          return out;
        }
      }
      return Exact<exact::CosTimesCos>(firstArg, secondArg);
    }
  } // namespace

  float Sinf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Sinf<1, fast::Angles::Small>(x, out)) [[likely]] {
        return out;
      }
    }
    return SinfRare(x);
  }

  float Cosf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Cosf<1, fast::Angles::Small>(x, out)) [[likely]] {
        return out;
      }
    }
    return CosfRare(x);
  }

  SineCosine SinCosf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      SineCosine out;
      if (fast::SinCosf<1, fast::Angles::Small>(x, out)) [[likely]] {
        return out;
      }
    }
    return SinCosfRare(x);
  }

  float Tanf(
    const float x
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::Tanf<1, fast::Angles::Small>(x, out)) [[likely]] {
        return out;
      }
    }
    return TanfRare(x);
  }

  float SinTimesCos(
    const float sinArg,
    const float cosArg
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::SinTimesCos<1, fast::Angles::Small>(sinArg, cosArg, out)) [[likely]] {
        return out;
      }
    }
    return SinTimesCosRare(sinArg, cosArg);
  }

  float SinOfProductTimes(
    const float a,
    const float b,
    const float factor
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::SinOfProductTimes<1, fast::Angles::Small>(a, b, factor, out)) [[likely]] {
        return out;
      }
    }
    return SinOfProductTimesRare(a, b, factor);
  }

  void SlerpSphericalBlend(
    float* const outLanes,
    const float* const q1Lanes,
    const float* const rhsLanes,
    const float angle,
    const float oneMinusT,
    const float t
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      if (fast::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t)) [[likely]] {
        return;
      }
    }
    exact::SlerpSphericalBlend<platform::kNanSignDiffers>(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
  }

  float CosTimesCos(
    const float firstArg,
    const float secondArg
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      float out;
      if (fast::CosTimesCos<1, fast::Angles::Small>(firstArg, secondArg, out)) [[likely]] {
        return out;
      }
    }
    return CosTimesCosRare(firstArg, secondArg);
  }
} // namespace fa::x87

#if SCFA_SOFT_X87 // math/rounding#x87-in-software
/**
 * The routines' C names, for legacy/math/X87Math.cpp (legacy/math/X87Routines.h).
 */
extern "C" float __cdecl msvc8_x87_sinf(
  const float x
) noexcept
{
  return fa::x87::Sinf(x);
}
extern "C" float __cdecl msvc8_x87_cosf(
  const float x
) noexcept
{
  return fa::x87::Cosf(x);
}
extern "C" float __cdecl msvc8_x87_tanf(
  const float x
) noexcept
{
  return fa::x87::Tanf(x);
}
extern "C" float __cdecl msvc8_x87_sin_times_cos(
  const float sinArg,
  const float cosArg
) noexcept
{
  return fa::x87::SinTimesCos(sinArg, cosArg);
}
extern "C" float __cdecl msvc8_x87_sin_of_product_times(
  const float a,
  const float b,
  const float factor
) noexcept
{
  return fa::x87::SinOfProductTimes(a, b, factor);
}
extern "C" void __cdecl msvc8_x87_slerp_spherical_blend(
  float* const outLanes,
  const float* const q1Lanes,
  const float* const rhsLanes,
  const float angle,
  const float oneMinusT,
  const float t
) noexcept
{
  fa::x87::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
}
extern "C" float __cdecl msvc8_x87_cos_times_cos(
  const float firstArg,
  const float secondArg
) noexcept
{
  return fa::x87::CosTimesCos(firstArg, secondArg);
}
#endif
