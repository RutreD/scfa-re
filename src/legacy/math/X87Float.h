// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/NanSign.h"

#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>

namespace fa
{
  /**
   * A value on the x87 register stack under the simulation's 24-bit precision
   * control (`_controlfp(_PC_24, _MCW_PC)`): every arithmetic result is rounded
   * to a 24-bit significand, as a float is, but keeps the register's wide
   * exponent. An intermediate past the float range - the product of two large
   * lanes, or of two tiny ones - neither overflows nor goes denormal until it
   * is stored; `static_cast<float>` is that store (`fstp dword`), the second
   * rounding, into the float range.
   *
   * Held in a double: each operation is formed in double precision and then
   * rounded to 24 bits. For + - * / and sqrt of 24-bit operands that is one
   * rounding of the exact result (53 >= 2 * 24 + 2). The double's exponent
   * covers any product of up to six float lanes; past that the x87 register
   * (down to 2^-16382) still has range where this type goes denormal.
   *
   * GUARDED(sim-parity): each step of the simulation's float arithmetic rounds to 24 bits and keeps a wide exponent.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/rounding.md#24-bit-steps
   * - **Differs:** the 32-bit game computes on the x87 stack, which does that by itself. SSE and NEON round to a float
   *   after each step, and overflow where the stack does not.
   * - **Right:** the 32-bit game's result.
   * - **Use:** fa::X87Float, or a function of X87Math.h such as fa::MultiplyX87.
   * - **Never:** the plain float formula, in code that the 32-bit game computes in several steps.
   * - **Test:** X87Rounding.X87FloatOperationsRoundTheExactResultOnce
   */
  class X87Float
  {
  public:
    constexpr X87Float() noexcept = default;

    /**
     * `fld dword`: exact.
     */
    constexpr X87Float(
      const float value
    ) noexcept // NOLINT(google-explicit-constructor)
      : mValue(value)
    {}

    /**
     * `fstp dword`: rounds into the float range (overflow to inf, denormals).
     */
    [[nodiscard]] explicit operator float() const noexcept
    {
      return static_cast<float>(mValue);
    }

    friend X87Float operator+(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return Round(lhs.mValue + rhs.mValue, lhs, rhs);
    }
    friend X87Float operator-(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return Round(lhs.mValue - rhs.mValue, lhs, rhs);
    }
    friend X87Float operator*(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return Round(lhs.mValue * rhs.mValue, lhs, rhs);
    }
    friend X87Float operator/(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return Round(lhs.mValue / rhs.mValue, lhs, rhs);
    }
    /**
     * `fchs`: exact.
     */
    friend X87Float operator-(
      const X87Float value
    ) noexcept
    {
      return Raw(-value.mValue);
    }

    friend bool operator<(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue < rhs.mValue;
    }
    friend bool operator>(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue > rhs.mValue;
    }
    friend bool operator<=(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue <= rhs.mValue;
    }
    friend bool operator>=(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue >= rhs.mValue;
    }
    friend bool operator==(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue == rhs.mValue;
    }
    friend bool operator!=(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      return lhs.mValue != rhs.mValue;
    }

    /**
     * `fabs`: exact, and clears the sign of a NaN too.
     */
    [[nodiscard]] friend X87Float Abs(
      const X87Float value
    ) noexcept
    {
      return Raw(platform::Abs(value.mValue));
    }

    /**
     * `fild dword`: exact.
     * @pre |value| <= 2^24, as every other operand here: a product with a longer one would round twice.
     */
    [[nodiscard]] static X87Float FromInt(
      const std::int32_t value
    ) noexcept
    {
      assert(value >= -(1 << 24) && value <= 1 << 24);
      return Raw(static_cast<double>(value));
    }

  private:
    [[nodiscard]] static X87Float Raw(
      const double value
    ) noexcept
    {
      X87Float result;
      result.mValue = value;
      return result;
    }

    /**
     * Round lhs op rhs to a 24-bit significand, ties to even, keeping the exponent. A normal double rounds in
     * three integer operations on its bit pattern: adding half an ulp less one, plus the kept
     * last bit, carries exactly when the dropped 29 bits are past half or a tie with an odd last
     * bit (a carry into the exponent is the correct rounding, up to infinity). Inline, so each
     * operator costs its double operation and these; double denormals, infinities and NaNs take the call.
     */
    [[nodiscard]] static X87Float Round(
      const double value,
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      const auto bits = std::bit_cast<std::uint64_t>(value);
      if (((bits >> 52) & 0x7FFu) - 1u < 0x7FEu) [[likely]] {
        return RoundNormal(bits);
      }
      if (value == 0.0) {
        return Raw(value);
      }
      return RoundOutsideNormal(value, lhs, rhs);
    }

    [[nodiscard]] static X87Float RoundNormal(
      const std::uint64_t bits
    ) noexcept
    {
      constexpr std::uint64_t kDropped = (std::uint64_t{1} << 29) - 1u; // 52 - 23 fraction bits
      return Raw(std::bit_cast<double>((bits + (kDropped >> 1) + ((bits >> 29) & 1u)) & ~kDropped));
    }

    /**
     * @brief Round() for a double without a normal exponent.
     * @pre `value` is a NaN, an infinity or a denormal, and the double result of the operation on `lhs`
     * and `rhs`. A denormal is rounded as it is: bits the double operation lost below 2^-1074 stay lost.
     */
    [[gnu::noinline, gnu::cold]] static X87Float RoundOutsideNormal(
      const double value,
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      if (value != value) {
        return InvalidResult(lhs, rhs);
      }
      if (platform::Abs(value) == HUGE_VAL) {
        return Raw(value);
      }
      // A double denormal (below 2^-1022): scale up, round, scale back. Both
      // scalings are exact.
      return Raw(RoundNormal(std::bit_cast<std::uint64_t>(value * 0x1p600)).mValue * 0x1p-600);
    }

    /**
     * The x87's NaN, which the host's own arithmetic picks otherwise: of two NaN operands the one with the
     * larger significand, the positive one if they are equal, and the negative default NaN without any. As the engine
     * holds them: on ARM64 with the opposite sign (platform/NanSign.h).
     */
    [[nodiscard]] static X87Float InvalidResult(
      const X87Float lhs,
      const X87Float rhs
    ) noexcept
    {
      const bool lhsNaN = lhs.mValue != lhs.mValue;
      const bool rhsNaN = rhs.mValue != rhs.mValue;
      if (lhsNaN && rhsNaN) {
        constexpr std::uint64_t kSign = std::uint64_t{1} << 63;
        const auto lhsBits = std::bit_cast<std::uint64_t>(lhs.mValue);
        const auto rhsBits = std::bit_cast<std::uint64_t>(rhs.mValue);
        const std::uint64_t lhsSize = lhsBits & ~kSign;
        const std::uint64_t rhsSize = rhsBits & ~kSign;
        return lhsSize > rhsSize || (lhsSize == rhsSize && !platform::SignBit(lhs.mValue)) ? lhs : rhs;
      }
      if (lhsNaN || rhsNaN) {
        return lhsNaN ? lhs : rhs;
      }
      return Raw(platform::kInvalidResult);
    }

    double mValue = 0.0;
  };

  /**
   * @brief `lhs + rhs` on the x87 stack, stored at once (`fadd`, `fstp dword`).
   *
   * One float operation gives a finite result the same bits: it rounds the same, and a sum below the normal range is
   * exact. Any other result takes the x87's rules, as the payload of a NaN that goes on differs between processors.
   */
  [[nodiscard]] inline float AddStored(
    const float lhs,
    const float rhs
  ) noexcept
  {
    const float sum = lhs + rhs;
    return std::isfinite(sum) ? sum : static_cast<float>(X87Float(lhs) + X87Float(rhs));
  }

  /**
   * @brief `lhs - rhs` on the x87 stack, stored at once. @see AddStored
   */
  [[nodiscard]] inline float SubtractStored(
    const float lhs,
    const float rhs
  ) noexcept
  {
    const float difference = lhs - rhs;
    return std::isfinite(difference) ? difference : static_cast<float>(X87Float(lhs) - X87Float(rhs));
  }

  namespace detail
  {
    /**
     * 1 when the float product of a and b is what the stack holds after `fmul`, unless it is infinite or a NaN: a
     * product above the smallest normal float rounds the same, and a zero operand gives a zero. Below, the stack
     * keeps 24 bits where a float has fewer. An int, for callers that join several without a branch.
     */
    [[nodiscard]] inline int IsStackProduct(
      const float product,
      const float a,
      const float b
    ) noexcept
    {
      return static_cast<int>(platform::Abs(product) > 0x1p-126f) | static_cast<int>(a == 0.0f) |
        static_cast<int>(b == 0.0f);
    }
  } // namespace detail

  /**
   * @brief `lhs * rhs` on the x87 stack, stored at once (`fmul`, `fstp dword`).
   *
   * One float operation gives a result above the smallest normal float the same bits, an infinite one too, and a zero
   * of a zero operand. A smaller product is rounded twice by the stack, and a NaN takes the x87's rules.
   */
  [[nodiscard]] inline float MultiplyStored(
    const float lhs,
    const float rhs
  ) noexcept
  {
    const float product = lhs * rhs;
    return detail::IsStackProduct(product, lhs, rhs) != 0 && product == product
      ? product
      : static_cast<float>(X87Float(lhs) * X87Float(rhs));
  }

  /**
   * @brief `(ax * bx + ay * by) + az * bz`, each step on the x87 stack, the sum stored.
   *
   * Float arithmetic gives the same bits when each product is what the stack holds and no step leaves the float range,
   * which a finite sum shows: a sum of floats rounds the same, and one below the normal range is exact.
   */
  [[nodiscard]] inline float DotStored(
    const float ax,
    const float ay,
    const float az,
    const float bx,
    const float by,
    const float bz
  ) noexcept
  {
#pragma clang fp contract(off) // each product is rounded before it is added
    const float x = ax * bx;
    const float y = ay * by;
    const float z = az * bz;
    const float sum = (x + y) + z;
    if (
      detail::IsStackProduct(x, ax, bx) & detail::IsStackProduct(y, ay, by) & detail::IsStackProduct(z, az, bz) &
      static_cast<int>(std::isfinite(sum))
    ) [[likely]] {
      return sum;
    }
    return static_cast<float>((X87Float(ax) * bx + X87Float(ay) * by) + X87Float(az) * bz);
  }

  /**
   * @brief `ax * bx + ay * by`, each step on the x87 stack, the sum stored. @see DotStored
   */
  [[nodiscard]] inline float DotStored(
    const float ax,
    const float ay,
    const float bx,
    const float by
  ) noexcept
  {
#pragma clang fp contract(off) // each product is rounded before it is added
    const float x = ax * bx;
    const float y = ay * by;
    const float sum = x + y;
    if (detail::IsStackProduct(x, ax, bx) & detail::IsStackProduct(y, ay, by) & static_cast<int>(std::isfinite(sum)))
      [[likely]] {
      return sum;
    }
    return static_cast<float>(X87Float(ax) * bx + X87Float(ay) * by);
  }

  /**
   * @brief `a * b + addend`, each step on the x87 stack, the sum stored. @see DotStored
   */
  [[nodiscard]] inline float MultiplyAddStored(
    const float a,
    const float b,
    const float addend
  ) noexcept
  {
#pragma clang fp contract(off) // the product is rounded before it is added
    const float product = a * b;
    const float sum = product + addend;
    if (detail::IsStackProduct(product, a, b) & static_cast<int>(std::isfinite(sum))) [[likely]] {
      return sum;
    }
    return static_cast<float>(X87Float(a) * b + addend);
  }

  [[nodiscard]] inline float FAbsX87(
    const X87Float value
  ) noexcept
  {
    return static_cast<float>(Abs(X87Float(static_cast<float>(value))));
  }
} // namespace fa
