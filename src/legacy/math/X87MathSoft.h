// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the bodies of X87Math.h's x87 helpers where the x87 unit is software
// (SCFA_SOFT_X87), visible to every caller. Included by X87Math.h only.
#pragma once

#include "legacy/math/X87Soft.h"
#include "platform/NanSign.h"

// GUARDED(speed): a caller of these helpers calls the software routine itself.
//   Why: X87Math.cpp and the C names of X87Routines.h would put two calls between them, for code the
//     compiler could see through only with link-time optimization.
//   Evidence: sinf 2.95 to 2.58 ns, IntrinsicLn 2.58 to 1.87 ns, RoundToInt 1.33 to 0.62 ns on an Apple M4:
//     https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings
//   Guard: x87_layers fails when X87Math.cpp defines one of them for the software build:
//     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Layers.cmake
//   To change it: measure through X87Math.h's names, then update this block, its doc entry and its guard together.
namespace fa
{
#if !SCFA_ARCH_X86 && !SCFA_ARCH_X64 // math/rounding#x87-in-software
  // An x86 processor has cvtss2si for it (gSseIntRounding, X87Math.h).
  inline std::int32_t RoundToInt(
    const float value
  ) noexcept
  {
    return x87::RoundToInt(value);
  }
#endif

  /**
   * fmod() of the operands the software leaves: a zero, an infinity, a NaN or a quotient from 2^53 up.
   */
  [[nodiscard]] double FmodOfCrt(double x, double y) noexcept;

  inline double fmod(
    const double x,
    const double y
  ) noexcept
  {
    // sim_KnownMathAnswers: most angles of a game are in range already. The dividend is the remainder, and nothing is
    // divided. A zero dividend has answers of its own.
    if (gKnownMathAnswers && platform::Abs(x) < platform::Abs(y) && x != 0.0) {
      return x;
    }
    double remainder;
    return x87::SmallRemainder(x, y, remainder) ? remainder : FmodOfCrt(x, y);
  }

  inline float MultiplyX87(
    const float a,
    const float b
  ) noexcept
  {
    return x87::Multiply(a, b);
  }

  inline void ScaleVectorByMaxLengthX87(
    float& x,
    float& y,
    float& z,
    const float maxLength
  ) noexcept
  {
    // The sum is part of the stored result: it stays unfused in a file without -ffp-contract=off.
#pragma clang fp contract(off)
    const float lengthSq = (x * x) + (y * y) + (z * z);
    if ((maxLength * maxLength) >= lengthSq) {
      return;
    }
    x87::ScaleVectorMaxLength(&x, &y, &z, maxLength, lengthSq);
  }

  inline void ScaleVectorToLengthX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float lengthSq,
    const float targetLength
  ) noexcept
  {
    x87::ScaleVectorToLength(destLanes, sourceLanes, lengthSq, targetLength);
  }

  inline void ScaleVectorX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float scale
  ) noexcept
  {
    x87::ScaleVector(destLanes, sourceLanes, scale);
  }

  inline float BoxRadiusOnAxisX87(
    const float* const boxLanes,
    const float* const axisLanes
  ) noexcept
  {
    return x87::BoxRadiusOnAxis(boxLanes, axisLanes);
  }

  inline void ScaleVectorToLengthOfX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float* const targetLanes,
    const float sourceLengthSq
  ) noexcept
  {
    x87::ScaleVectorToLengthOf(destLanes, sourceLanes, targetLanes, sourceLengthSq);
  }

  inline float VectorLengthZYXX87(
    const float* const lanes
  ) noexcept
  {
    return x87::VectorLengthZYX(lanes);
  }

  inline float BilinearHeight(
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fracX,
    const float fracZ
  ) noexcept
  {
    return x87::BilinearHeight(h00, h01, h10, h11, fracX, fracZ);
  }

  inline float SubtractBilinearHeight(
    const float top,
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fracX,
    const float fracZ
  ) noexcept
  {
    return x87::SubtractBilinearHeight(top, h00, h01, h10, h11, fracX, fracZ);
  }

  inline float TwisterWordInRange(
    const float lower,
    const float upper,
    const std::uint32_t twisterWord
  ) noexcept
  {
    return x87::TwisterWordInRange(lower, upper, twisterWord);
  }

  inline float sinf(
    const float x
  ) noexcept
  {
    return x87::Sinf(x);
  }

  inline float cosf(
    const float x
  ) noexcept
  {
    return x87::Cosf(x);
  }

  inline float tanf(
    const float x
  ) noexcept
  {
    return x87::Tanf(x);
  }

  inline float atan2f(
    const float y,
    const float x
  ) noexcept
  {
    return x87::Atan2f(y, x);
  }

  inline float atanf(
    const float x
  ) noexcept
  {
    return x87::Atan2f(x, 1.0f);
  }

  inline float Atan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX
  ) noexcept
  {
    // sim_KnownMathAnswers: without a second direction its angle is its y's zero, which leaves the first angle as it
    // is stored, or the difference of two zeros. A NaN among the first operands stays with the routine.
    if (gKnownMathAnswers && x87::known::AngleIsItsZero(secondY, secondX)) {
      if (const float first = x87::Atan2f(firstY, firstX); first == first) [[likely]] {
        return first - secondY;
      }
    }
    return x87::Atan2Difference(firstY, firstX, secondY, secondX);
  }

  inline float Atan2Plus(
    const float y,
    const float x,
    const float addend
  ) noexcept
  {
    // sim_KnownMathAnswers: straight ahead the angle is y's zero, and the sum the addend's own bits or the sum of two
    // zeros.
    if (gKnownMathAnswers && x87::known::AngleIsItsZero(y, x) && x87::known::IsFinite(addend)) {
      return y + addend;
    }
    return x87::Atan2Plus(y, x, addend);
  }

  inline float SinTimesCos(
    const float sinArg,
    const float cosArg
  ) noexcept
  {
    return x87::SinTimesCos(sinArg, cosArg);
  }

  inline SineCosine SinCosX87(
    const float x
  ) noexcept
  {
    return x87::SinCosf(x);
  }

  inline float CosTimesCos(
    const float firstArg,
    const float secondArg
  ) noexcept
  {
    return x87::CosTimesCos(firstArg, secondArg);
  }

  inline float SinOfProductTimes(
    const float a,
    const float b,
    const float factor
  ) noexcept
  {
    return x87::SinOfProductTimes(a, b, factor);
  }

  inline void SlerpSphericalBlend(
    float* const outLanes,
    const float* const q1Lanes,
    const float* const rhsLanes,
    const float angle,
    const float oneMinusT,
    const float t
  ) noexcept
  {
    x87::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
  }

  inline float IntrinsicExp(
    const float x
  ) noexcept
  {
    return x87::IntrinsicExp(x);
  }

  inline float IntrinsicLn(
    const float x
  ) noexcept
  {
    return x87::IntrinsicLn(x);
  }

  inline float IntrinsicLog10(
    const float x
  ) noexcept
  {
    return x87::IntrinsicLog10(x);
  }

  inline float IntrinsicLnQuotient(
    const float x,
    const double base
  ) noexcept
  {
    return x87::IntrinsicLnQuotient(x, base);
  }

  inline float ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale
  ) noexcept
  {
    // sim_KnownMathAnswers: the quotient of equal operands is 1, whose logarithm is +0, and the product a zero with
    // the scale's sign.
    if (gKnownMathAnswers && x87::known::LogarithmIsZero(numerator, denominator, scale)) {
      return __builtin_copysignf(0.0f, scale);
    }
    return x87::ScaledLnQuotient(numerator, denominator, scale);
  }
} // namespace fa
