// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the routines with an arctangent, on the fast kernels.
// Decide.h says what they return.
#pragma once

#include "legacy/math/x87/fast/AtanKernel.h"
#include "legacy/math/x87/fast/Decide.h"
#include "legacy/math/x87/fast/ErrorBound.h"

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Atan2f(
    const float y,
    const float x,
    float& out
  ) noexcept
  {
    double angle;
    if (Atan2(y, x, angle) && DecideFloat(angle, kArctangentMargin * kMarginScale, out)) [[likely]] {
      return true;
    }
    out = y; // the angle of a point on the positive half axis is y's zero
    return y == 0.0f && x > 0.0f;
  }

  /**
   * @brief The square of AcosAsinRadicand(), 1 - x^2, in float arithmetic, for a float x.
   *
   * Up to |x| = 1 each result is zero or a normal float, so IEEE single rounding is the x87's at _PC_24. Beyond it the
   * result is negative and its root a NaN, which no rounding decision accepts.
   */
  [[nodiscard, gnu::always_inline]] inline float AcosAsinSquaref(
    const float x
  ) noexcept
  {
    return (1.0f + x) * (1.0f - x);
  }

  /**
   * @name Acosf and Asinf: the arccosine and arcsine of a float, stored as a double and then as a float
   *
   * Their margin is kUnitAngleMargin: the double store in between needs none. Rounding to double and then to
   * float never reverses an order and leaves the interval's two ends, which are doubles, to the float
   * rounding alone. Where DecideFloat() finds that both ends round to one float, so does all between them.
   * @{
   */
  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Acosf(
    const float x,
    float& out
  ) noexcept
  {
    const float square = AcosAsinSquaref(x);
    const double angle = UnitAngle(__builtin_elementwise_sqrt(square), Abs(x), square, x * x);
    const AngleConstants::Side& side = Loaded(&kAngles)->side[std::bit_cast<std::uint32_t>(x) >> 31 << 1];
    return DecideFloat(Fma(angle, side.sign, side.offset), kUnitAngleMargin * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Asinf(
    const float x,
    float& out
  ) noexcept
  {
    const float square = AcosAsinSquaref(x);
    const double angle = UnitAngle(Abs(x), __builtin_elementwise_sqrt(square), x * x, square);
    return DecideFloat(__builtin_copysign(angle, static_cast<double>(x)), kUnitAngleMargin * kMarginScale, out);
  }
  /**
   * @}
   */

  /**
   * fld1; fadd; fld1; fsub; fmulp; fsqrt at _PC_24, exactly, for 0 < |x| < 1.
   */
  [[nodiscard, gnu::always_inline]] inline double AcosAsinRadicand(
    const double x
  ) noexcept
  {
    const Pair plus = ExactSum(1.0, x);
    const Pair minus = ExactSum(1.0, -x);
    return Round24Even(Sqrt(Round24Even(Round24Sum(plus.hi, plus.lo) * Round24Sum(minus.hi, minus.lo))));
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Acos(
    const double x,
    double& out
  ) noexcept
  {
    if (!(Abs(x) < 1.0 && x != 0.0)) {
      return false;
    }
    const Pair angle = Atan2Pair(AcosAsinRadicand(x), x);
    return DecideDouble(angle.hi, angle.lo, kArctangent53Relative * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Asin(
    const double x,
    double& out
  ) noexcept
  {
    if (!(Abs(x) < 1.0 && x != 0.0)) {
      return false;
    }
    const Pair angle = Atan2Pair(x, AcosAsinRadicand(x));
    return DecideDouble(angle.hi, angle.lo, kArctangent53Relative * kMarginScale, out);
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Atan2Plus(
    const float y,
    const float x,
    const float addend,
    float& out
  ) noexcept
  {
    double angle;
    if (!Atan2<AngleFor::Sum>(y, x, angle)) [[unlikely]] {
      return false;
    }
    const double sum = angle + static_cast<double>(addend);
    return DecideFloatWithin(
      sum, (Abs(angle) * kArctangentRelative + Abs(sum) * kRoundingRelative) * kMarginScale, out
    );
  }

  template <int kMarginScale = 1>
  [[nodiscard, gnu::always_inline]] inline bool Atan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX,
    float& out
  ) noexcept
  {
    float first;
    double second;
    if (!Atan2f<kMarginScale>(firstY, firstX, first) || !Atan2<AngleFor::Sum>(secondY, secondX, second)) [[unlikely]] {
      return false;
    }
    const double difference = static_cast<double>(first) - second;
    const double margin = (Abs(second) * kArctangentRelative + Abs(difference) * kRoundingRelative) * kMarginScale;
    return DecideFloatWithin(difference, margin, out);
  }

  /**
   * Atan2Pair() with the sign of a zero y, which fpatan keeps.
   */
  [[nodiscard, gnu::always_inline]] inline Pair SignedAtan2Pair(
    const float y,
    const float x
  ) noexcept
  {
    const Pair angle = Atan2Pair(Abs(y), x);
    return __builtin_signbit(y) ? Pair{-angle.hi, -angle.lo} : angle;
  }

  /**
   * Whether y and x are finite and not both zero: Atan2Pair()'s operands.
   */
  [[nodiscard, gnu::always_inline]] inline bool HasDirection(
    const float y,
    const float x
  ) noexcept
  {
    return Abs(y) < __builtin_inff() && Abs(x) < __builtin_inff() && (y != 0.0f || x != 0.0f);
  }

  /**
   * @brief Atan2Difference() for the calls it declines, with both angles as pairs.
   *
   * Headings that agree cancel nearly all of the difference, and one along an axis has a zero operand.
   * Neither is rare in a game, and the exact routine costs as much as fifty calls of this one.
   */
  [[nodiscard, gnu::cold, gnu::noinline]] inline bool RetryAtan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX,
    float& out
  ) noexcept
  {
    if (!HasDirection(firstY, firstX) || !HasDirection(secondY, secondX)) {
      return false;
    }
    if (firstY == 0.0f && firstX > 0.0f && secondY == 0.0f && secondX > 0.0f) {
      out = firstY - secondY; // each angle is its own zero, sign included
      return true;
    }
    const Pair first = SignedAtan2Pair(firstY, firstX);
    float stored = 0.0f; // the sign of a zero counts in a zero difference only, which is declined below
    if (first.hi != 0.0 && !DecideFloat(first.hi, kPairHighMargin, stored)) {
      return false;
    }
    const Pair second = SignedAtan2Pair(secondY, secondX);
    const Pair high = ExactSum(stored, -second.hi);
    const double difference = high.hi + (high.lo - second.lo);
    const double margin = Abs(second.hi) * kArctangent53Relative + Abs(difference) * kRoundingRelative;
    return DecideFloatWithin(difference, margin, out);
  }
} // namespace fa::x87::fast
