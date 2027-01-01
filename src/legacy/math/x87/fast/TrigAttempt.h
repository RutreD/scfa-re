// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the routines with a sine, cosine or tangent, on the fast kernels.
// Decide.h says what they return.
#pragma once

#include "legacy/math/X87Soft.h"
#include "legacy/math/x87/common/LaneOrder.h"
#include "legacy/math/x87/fast/ArithmeticAttempt.h"
#include "legacy/math/x87/fast/Decide.h"
#include "legacy/math/x87/fast/ErrorBound.h"
#include "legacy/math/x87/fast/TrigKernel.h"

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool Sinf(
    const float x,
    float& out
  ) noexcept
  {
    double v;
    return SinOrCos<kAngles>(x, Trig::Sine, v) && DecideFloatInRange(v, kSineMargin * kMarginScale, out);
  }

  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool Cosf(
    const float x,
    float& out
  ) noexcept
  {
    double v;
    return SinOrCos<kAngles>(x, Trig::Cosine, v) && DecideFloatInRange(v, kSineMargin * kMarginScale, out);
  }

  /**
   * Sinf() and Cosf() of one operand from one reduction. False when either is undecided.
   */
  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SinCosf(
    const float x,
    SineCosine& out
  ) noexcept
  {
    Double2 v;
    return SinCos<kAngles>(x, v) && DecideFloatInRange(v[0], kSineMargin * kMarginScale, out.sine) &&
      DecideFloatInRange(v[1], kSineMargin * kMarginScale, out.cosine);
  }

  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool Tanf(
    const float x,
    float& out
  ) noexcept
  {
    Double2 v;
    return SinCos<kAngles>(x, v) && DecideFloatInRange(v[0] / v[1], kTangentMargin * kMarginScale, out);
  }

  /**
   * @name Products with a sine or cosine
   *
   * A zero factor gives an exact zero, which no rounding decision accepts. Its sign is the operands': a
   * cosine keeps the bound relative to itself, so its approximation has the right one.
   * @{
   */
  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SinTimesCos(
    const float sinArg,
    const float cosArg,
    float& out
  ) noexcept
  {
    double sine;
    double cosine;
    if (!SinOrCos<kAngles>(sinArg, Trig::Sine, sine) || !SinOrCos<kAngles>(cosArg, Trig::Cosine, cosine)) [[unlikely]] {
      return false;
    }
    if (DecideFloat(cosine * sine, kSineProductMargin * kMarginScale, out)) [[likely]] {
      return true;
    }
    out = static_cast<float>(cosine) * sinArg;
    return sinArg == 0.0f;
  }

  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool CosTimesCos(
    const float firstArg,
    const float secondArg,
    float& out
  ) noexcept
  {
    double first;
    double second;
    return SinOrCos<kAngles>(firstArg, Trig::Cosine, first) && SinOrCos<kAngles>(secondArg, Trig::Cosine, second) &&
      DecideFloatInRange(second * first, kSineProductMargin * kMarginScale, out);
  }

  /**
   * The product of two floats to 24 bits in a register. A float holds every one the kernel reduces, which costs two
   * conversions; the others are rounded as integers.
   */
  [[nodiscard, gnu::always_inline]] inline double Round24Angle(
    const double product
  ) noexcept
  {
    const double angle = Round24AsFloat(product);
    return IsReducible(angle) ? angle : Round24Even(product);
  }

  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SinOfProductTimes(
    const float a,
    const float b,
    const float factor,
    float& out
  ) noexcept
  {
    const double product = Round24Angle(static_cast<double>(a) * static_cast<double>(b));
    double sine;
    if (!SinOrCos<kAngles>(product, Trig::Sine, sine)) [[unlikely]] {
      return false;
    }
    if (DecideFloat(sine * static_cast<double>(factor), kSineTimesMargin * kMarginScale, out)) [[likely]] {
      return true;
    }
    out = static_cast<float>(product == 0.0 ? product : sine) * factor;
    return (product == 0.0 || factor == 0.0f) && Abs(factor) < __builtin_inff();
  }
  /**
   * @}
   */

  /**
   * sin(angle) times the inverse sine, to 24 bits. The sine of a blend's zero end is that zero.
   */
  template <int kMarginScale>
  [[nodiscard, gnu::always_inline]] inline bool SlerpWeight(
    const double angle,
    const double sine,
    const double inverse,
    float& weight
  ) noexcept
  {
    if (DecideFloat(sine * inverse, kSineTimesMargin * kMarginScale, weight)) [[likely]] {
      return true;
    }
    weight = static_cast<float>(angle * inverse);
    return angle == 0.0;
  }

  /**
   * @brief Writes `outLanes` only when it returns true, so the exact model can redo an aliased call.
   *
   * The weights are rounded to 24 bits before they meet the lanes, so the blend itself is float arithmetic, as in
   * ArithmeticAttempt.h.
   */
  template <int kMarginScale = 1, Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SlerpSphericalBlend(
    float* const outLanes,
    const float* const q1Lanes,
    const float* const rhsLanes,
    const float angle,
    const float oneMinusT,
    const float t
  ) noexcept
  {
    const double a = angle;
    const double firstAngle = a * static_cast<double>(oneMinusT); // exact, as every product of two floats
    const double secondAngle = a * static_cast<double>(t);
    double whole;
    double first;
    double second;
    float inverse;
    float w1;
    float w2;
    if (
      !(SinOrCos<kAngles>(a, Trig::Sine, whole) && SinOrCos<kAngles>(Round24Angle(firstAngle), Trig::Sine, first) &&
        SinOrCos<kAngles>(Round24Angle(secondAngle), Trig::Sine, second) &&
        DecideFloat(1.0 / whole, kSineTimesMargin * kMarginScale, inverse) &&
        SlerpWeight<kMarginScale>(firstAngle, first, inverse, w1) &&
        SlerpWeight<kMarginScale>(secondAngle, second, inverse, w2)) ||
      detail::StoresAheadOfReads<4>(outLanes, q1Lanes) || detail::StoresAheadOfReads<4>(outLanes, rhsLanes)
    ) [[unlikely]] {
      return false;
    }
    const Lanes q1{q1Lanes[0], q1Lanes[1], q1Lanes[2], q1Lanes[3]};
    const Lanes rhs{rhsLanes[0], rhsLanes[1], rhsLanes[2], rhsLanes[3]};
    const Lanes firstPart = q1 * w1;
    const Lanes secondPart = rhs * w2;
    const Lanes sum = firstPart + secondPart;
    const Lanes size = __builtin_elementwise_abs(sum);
    if (!__builtin_reduce_and((size >= kAbsorbs) & (size < kInfinity))) [[unlikely]] {
      const Mask lost = Lost(firstPart, q1, Lanes(w1)) | Lost(secondPart, rhs, Lanes(w2));
      if (!__builtin_reduce_and((size < kInfinity) & ((size >= kAbsorbs) | ~lost))) {
        return false;
      }
    }
    outLanes[0] = sum[0];
    outLanes[1] = sum[1];
    outLanes[2] = sum[2];
    outLanes[3] = sum[3];
    return true;
  }
} // namespace fa::x87::fast
