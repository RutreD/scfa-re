// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_FmaMath): the fast paths of the software x87 for an x86-64 processor with a
// fused multiply-add (legacy/math/X87Fma.h). What a fast path leaves undecided goes to the routine of
// legacy/math/X87Soft.h, which on the plain x86-64 processor is the model of the x87 unit.
//
// Pure functions of their arguments, as the other entry files.
#include "legacy/math/X87Fma.h"

#if SCFA_ARCH_X64 // sim_FmaMath
// Everything the fast paths include from outside legacy/math/x87 comes first, so that the marks below do not reach it.
#include "legacy/math/X87Soft.h"
#include "platform/NanSign.h"

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// GUARDED(sim-parity): the fused multiply-add is these functions' alone, and each has its own copy of the fast paths.
//   Why: no option of the build names a processor (cmake/settings/never.cmake), so the game starts on every x86-64
//     one. The marks give the instruction to the functions between them and to nothing else. Without internal linkage
//     the linker would keep one copy of a shared kernel for the whole program: the one with the instruction, in the
//     routines for every processor, or the one that calls the C library's fma(), here.
//   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#x86-64-with-fma
//   Guard: x87_layers fails when a header of the fast paths is included outside the marks, or when another file of
//     legacy/math names a processor's feature:
//     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Layers.cmake
//   To change it: keep X87Math.cpp's test of the processor before each call, and run scfa_x87_fma_check.
#pragma clang attribute push(__attribute__((target("fma"), internal_linkage)), apply_to = function)
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/fast/LogExpAttempt.h"
#include "legacy/math/x87/fast/TrigAttempt.h"
#pragma clang attribute pop

namespace fa::x87::fma
{
  bool Usable() noexcept
  {
    // Leaf 1: FMA3 (bit 12), XGETBV in use by the system (27) and AVX (28), which the instruction's encoding needs.
    std::uint32_t eax = 1;
    std::uint32_t ebx = 0;
    std::uint32_t ecx = 0;
    std::uint32_t edx = 0;
    __asm__("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    constexpr std::uint32_t kNeeded = (1u << 12) | (1u << 27) | (1u << 28);
    if ((ecx & kNeeded) != kNeeded) {
      return false;
    }
    // The system saves the XMM (bit 1) and YMM (bit 2) registers of a thread.
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    __asm__("xgetbv" : "=a"(low), "=d"(high) : "c"(0u));
    return (low & 0x6u) == 0x6u;
  }

#pragma clang attribute push(__attribute__((target("fma"))), apply_to = function)
  // What a fast path leaves undecided, from the entry's own operands: see GUARDED(speed) in X87SoftTrig.cpp.
  namespace
  {
    [[gnu::cold, gnu::noinline]] float SinfRare(
      const float x
    ) noexcept
    {
      float out;
      return fast::Sinf(x, out) ? out : x87::Sinf(x);
    }

    [[gnu::cold, gnu::noinline]] float CosfRare(
      const float x
    ) noexcept
    {
      float out;
      return fast::Cosf(x, out) ? out : x87::Cosf(x);
    }

    [[gnu::cold, gnu::noinline]] SineCosine SinCosfRare(
      const float x
    ) noexcept
    {
      x87::SineCosine out;
      if (fast::SinCosf(x, out)) {
        return {out.sine, out.cosine};
      }
      return {Sinf(x), Cosf(x)}; // one of the two is usually decided
    }

    [[gnu::cold, gnu::noinline]] float TanfRare(
      const float x
    ) noexcept
    {
      float out;
      return fast::Tanf(x, out) ? out : x87::Tanf(x);
    }

    [[gnu::cold, gnu::noinline]] float SinTimesCosRare(
      const float sinArg,
      const float cosArg
    ) noexcept
    {
      float out;
      return fast::SinTimesCos(sinArg, cosArg, out) ? out : x87::SinTimesCos(sinArg, cosArg);
    }

    [[gnu::cold, gnu::noinline]] float CosTimesCosRare(
      const float firstArg,
      const float secondArg
    ) noexcept
    {
      float out;
      return fast::CosTimesCos(firstArg, secondArg, out) ? out : x87::CosTimesCos(firstArg, secondArg);
    }

    [[gnu::cold, gnu::noinline]] float SinOfProductTimesRare(
      const float a,
      const float b,
      const float factor
    ) noexcept
    {
      float out;
      return fast::SinOfProductTimes(a, b, factor, out) ? out : x87::SinOfProductTimes(a, b, factor);
    }

    [[gnu::cold, gnu::noinline]] float Atan2DifferenceRare(
      const float firstY,
      const float firstX,
      const float secondY,
      const float secondX
    ) noexcept
    {
      // fpatan takes the angle of a zero y from the sign of x alone, so a zero x stands for any other of its sign:
      // the retry wants a direction.
      const float firstAhead = firstY == 0.0f && firstX == 0.0f ? __builtin_copysignf(1.0f, firstX) : firstX;
      const float secondAhead = secondY == 0.0f && secondX == 0.0f ? __builtin_copysignf(1.0f, secondX) : secondX;
      float out;
      return fast::RetryAtan2Difference(firstY, firstAhead, secondY, secondAhead, out)
        ? out
        : x87::Atan2Difference(firstY, firstX, secondY, secondX);
    }

    [[gnu::cold, gnu::noinline]] double PowRare(
      const double x,
      const double y
    ) noexcept
    {
      double out;
      return fast::PowOfPowerOfTwo(x, y, out) ? out : x87::Pow(x, y);
    }
  } // namespace

  float Sinf(
    const float x
  ) noexcept
  {
    float out;
    if (fast::Sinf<1, fast::Angles::Small>(x, out)) [[likely]] {
      return out;
    }
    return SinfRare(x);
  }

  float Cosf(
    const float x
  ) noexcept
  {
    float out;
    if (fast::Cosf<1, fast::Angles::Small>(x, out)) [[likely]] {
      return out;
    }
    return CosfRare(x);
  }

  SineCosine SinCosf(
    const float x
  ) noexcept
  {
    x87::SineCosine out;
    if (fast::SinCosf<1, fast::Angles::Small>(x, out)) [[likely]] {
      return {out.sine, out.cosine};
    }
    return SinCosfRare(x);
  }

  float Tanf(
    const float x
  ) noexcept
  {
    float out;
    if (fast::Tanf<1, fast::Angles::Small>(x, out)) [[likely]] {
      return out;
    }
    return TanfRare(x);
  }

  float Atan2f(
    const float y,
    const float x
  ) noexcept
  {
    float out;
    if (fast::Atan2f(y, x, out)) [[likely]] {
      return out;
    }
    return x87::Atan2f(y, x);
  }

  double Acos(
    const double x
  ) noexcept
  {
    double out;
    if (fast::Acos(x, out)) [[likely]] {
      return out;
    }
    return x87::Acos(x);
  }

  double Asin(
    const double x
  ) noexcept
  {
    double out;
    if (fast::Asin(x, out)) [[likely]] {
      return out;
    }
    return x87::Asin(x);
  }

  float Acosf(
    const float x
  ) noexcept
  {
    float out;
    if (fast::Acosf(x, out)) [[likely]] {
      return out;
    }
    return x87::Acosf(x);
  }

  float Asinf(
    const float x
  ) noexcept
  {
    float out;
    if (fast::Asinf(x, out)) [[likely]] {
      return out;
    }
    return x87::Asinf(x);
  }

  double Pow(
    const double x,
    const double y
  ) noexcept
  {
    double out;
    if (fast::Pow(x, y, out)) [[likely]] {
      return out;
    }
    return PowRare(x, y);
  }

  float Atan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX
  ) noexcept
  {
    float out;
    // No second direction, a quarter of a game's calls: its angle is its y's zero, which leaves the first angle as
    // it is stored, or the difference of two zeros.
    if (known::AngleIsItsZero(secondY, secondX)) {
      if (fast::Atan2f(firstY, firstX, out)) [[likely]] {
        return out - secondY;
      }
    } else if (fast::Atan2Difference(firstY, firstX, secondY, secondX, out)) [[likely]] {
      return out;
    }
    return Atan2DifferenceRare(firstY, firstX, secondY, secondX);
  }

  float Atan2Plus(
    const float y,
    const float x,
    const float addend
  ) noexcept
  {
    // Straight ahead, most of a game's calls: the angle is y's zero, and the sum the addend's own bits or the sum of
    // two zeros.
    if (known::AngleIsItsZero(y, x) && known::IsFinite(addend)) {
      return y + addend;
    }
    float out;
    if (fast::Atan2Plus(y, x, addend, out)) [[likely]] {
      return out;
    }
    return x87::Atan2Plus(y, x, addend);
  }

  float SinTimesCos(
    const float sinArg,
    const float cosArg
  ) noexcept
  {
    float out;
    if (fast::SinTimesCos<1, fast::Angles::Small>(sinArg, cosArg, out)) [[likely]] {
      return out;
    }
    return SinTimesCosRare(sinArg, cosArg);
  }

  float SinOfProductTimes(
    const float a,
    const float b,
    const float factor
  ) noexcept
  {
    float out;
    if (fast::SinOfProductTimes<1, fast::Angles::Small>(a, b, factor, out)) [[likely]] {
      return out;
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
    if (fast::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t)) [[likely]] {
      return;
    }
    x87::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
  }

  float IntrinsicExp(
    const float x
  ) noexcept
  {
    float out;
    if (fast::IntrinsicExp(x, out)) [[likely]] {
      return out;
    }
    return x87::IntrinsicExp(x);
  }

  float IntrinsicLn(
    const float x
  ) noexcept
  {
    float out;
    if (fast::IntrinsicLn(x, out)) [[likely]] {
      return out;
    }
    return x87::IntrinsicLn(x);
  }

  float IntrinsicLog10(
    const float x
  ) noexcept
  {
    float out;
    if (fast::IntrinsicLog10(x, out)) [[likely]] {
      return out;
    }
    return x87::IntrinsicLog10(x);
  }

  float IntrinsicLnQuotient(
    const float x,
    const double base
  ) noexcept
  {
    float out;
    if (fast::IntrinsicLnQuotient(x, base, out)) [[likely]] {
      return out;
    }
    return x87::IntrinsicLnQuotient(x, base);
  }

  float ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale
  ) noexcept
  {
    // Equal operands, half of a game's calls: the quotient is 1, whose logarithm fyl2x gives as +0, and the product
    // a zero with the scale's sign.
    if (known::LogarithmIsZero(numerator, denominator, scale)) {
      return __builtin_copysignf(0.0f, scale);
    }
    float out;
    if (fast::ScaledLnQuotient(numerator, denominator, scale, out)) [[likely]] {
      return out;
    }
    return x87::ScaledLnQuotient(numerator, denominator, scale);
  }

  float CosTimesCos(
    const float firstArg,
    const float secondArg
  ) noexcept
  {
    float out;
    if (fast::CosTimesCos<1, fast::Angles::Small>(firstArg, secondArg, out)) [[likely]] {
      return out;
    }
    return CosTimesCosRare(firstArg, secondArg);
  }

  /**
   * As x87::SmallRemainder, which leaves it out where the fused multiply-add is a call of the C library.
   */
  bool SmallRemainder(
    const double x,
    const double y,
    double& remainder
  ) noexcept
  {
    const double dividend = detail::Abs(x);
    const double divisor = detail::Abs(y);
    // It may round up to the next whole number, which leaves the remainder one divisor too small.
    const double whole = __builtin_elementwise_trunc(dividend / divisor);
    if (whole < 0x1p53 && x != 0.0) {
      // A whole of zero must not multiply an infinite divisor, which leaves the dividend.
      const double rest = whole == 0.0 ? dividend : detail::Fma(-whole, divisor, dividend);
      remainder = __builtin_copysign(rest < 0.0 ? rest + divisor : rest, x);
      return true;
    }
    return false;
  }
#pragma clang attribute pop
} // namespace fa::x87::fma
#endif
