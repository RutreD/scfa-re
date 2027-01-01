// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87's routines without a transcendental instruction, in the
// processor's own float arithmetic.
#pragma once

#include "legacy/math/X87Soft.h"
#include "legacy/math/x87/common/HostFp.h"
#include "legacy/math/x87/common/LaneOrder.h"
#include "platform/NanSign.h"

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

/**
 * For operands of at most 24 bits, IEEE single rounding is the x87's at _PC_24 while every result stays
 * inside the float's exponent range. Each function runs the routine in floats, checks on the values that
 * nothing left that range, and returns false where something may have: the caller then runs the exact
 * routine (model/Arithmetic.h).
 *
 * What the checks rest on, for finite operands:
 *   - A sum or difference never loses bits below the range: a sum of floats that is denormal is exact.
 *   - A product, quotient or root loses none if it is above 2^-126, or if an operand is an exact zero.
 *     A result of 2^-126 itself may have been rounded up from below, so it does not count as inside.
 *   - A lost product is at most 2^-126 in size, in floats as on the x87. Added to a value of 2^-100 or
 *     more it is under half a unit in the last place, and both give that value back.
 *   - An overflow gives an infinity, which sums and products carry on as an infinity or a NaN.
 *
 * @invariant A function that returns true has stored the exact routine's bits. One that returns false has
 *   stored nothing, so that the exact routine can redo an aliased call.
 */
namespace fa::x87::fast
{
  using Lanes = FloatLanes;
  using Mask = std::int32_t __attribute__((ext_vector_type(4)));

  /**
   * The largest float a lost product can round to.
   */
  constexpr float kLeastNormal = 0x1p-126f;
  /**
   * Values from here up absorb a lost product.
   */
  constexpr float kAbsorbs = 0x1p-100f;
  constexpr float kInfinity = __builtin_inff();

  [[nodiscard, gnu::always_inline]] inline bool IsFinite(
    const float v
  ) noexcept
  {
    return __builtin_fabsf(v) < kInfinity;
  }

  /**
   * Whether the float product p = a * b may have lost bits below the range.
   */
  [[nodiscard, gnu::always_inline]] inline bool Lost(
    const float p,
    const float a,
    const float b
  ) noexcept
  {
    return __builtin_fabsf(p) <= kLeastNormal && a != 0.0f && b != 0.0f;
  }

  [[nodiscard, gnu::always_inline]] inline Mask Lost(
    const Lanes p,
    const Lanes a,
    const Lanes b
  ) noexcept
  {
    return (__builtin_elementwise_abs(p) <= kLeastNormal) & (a != 0.0f) & (b != 0.0f);
  }

  /**
   * source * scale, stored as three floats.
   */
  [[nodiscard, gnu::always_inline]] inline bool ScaleLanes(
    float* const destX,
    float* const destY,
    float* const destZ,
    const Lanes source,
    const float scale
  ) noexcept
  {
    const Lanes product = source * scale;
    const Mask kept = (__builtin_elementwise_abs(product) < kInfinity) & ~Lost(product, source, Lanes(scale));
    if (!__builtin_reduce_and(kept)) [[unlikely]] {
      return false;
    }
    *destX = product[0];
    *destY = product[1];
    *destZ = product[2];
    return true;
  }

  /**
   * The three lanes are read before the first is stored, unlike the x87's: false where that shows.
   */
  [[nodiscard, gnu::always_inline]] inline bool ScaleVector(
    float* const dest,
    const float* const source,
    const float scale
  ) noexcept
  {
    return !detail::StoresAheadOfReads<3>(dest, source) &&
      ScaleLanes(&dest[0], &dest[1], &dest[2], Lanes{source[0], source[1], source[2], 0.0f}, scale);
  }

  /**
   * length / sqrt(lengthSq) as a factor. The root of a float is always inside the range.
   */
  [[nodiscard, gnu::always_inline]] inline bool LengthFactor(
    const float length,
    const float lengthSq,
    float& factor
  ) noexcept
  {
    factor = length / __builtin_elementwise_sqrt(lengthSq);
    return __builtin_fabsf(factor) > kLeastNormal;
  }

  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorToLength(
    float* const dest,
    const float* const source,
    const float lengthSq,
    const float length
  ) noexcept
  {
    float factor;
    return LengthFactor(length, lengthSq, factor) && ScaleVector(dest, source, factor);
  }

  /**
   * @pre x, y and z are three different floats.
   */
  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorMaxLength(
    float* const x,
    float* const y,
    float* const z,
    const float maxLength,
    const float lengthSq
  ) noexcept
  {
    float factor;
    return LengthFactor(maxLength, lengthSq, factor) && ScaleLanes(x, y, z, Lanes{*x, *y, *z, 0.0f}, factor);
  }

  /**
   * @brief (a^2 + b^2) + c^2, false unless it is the x87's: for a sum from 2^-70 up, and for three zeros.
   *
   * From 2^-70 up the largest square is 2^-72 or more, and a sum that holds a lost square is either 2^-100
   * or more, which absorbs it, or so small that the largest square absorbs the whole sum.
   */
  [[nodiscard, gnu::always_inline]] inline bool SumOfSquares(
    const float a,
    const float b,
    const float c,
    float& sum
  ) noexcept
  {
    sum = (a * a + b * b) + c * c;
    return (sum >= 0x1p-70f && sum < kInfinity) || (a == 0.0f && b == 0.0f && c == 0.0f);
  }

  [[nodiscard, gnu::always_inline]] inline bool VectorLengthZYX(
    const float* const lanes,
    float& out
  ) noexcept
  {
    float sum;
    if (!SumOfSquares(lanes[2], lanes[1], lanes[0], sum)) [[unlikely]] {
      return false;
    }
    out = __builtin_elementwise_sqrt(sum);
    return true;
  }

  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorToLengthOf(
    float* const dest,
    const float* const source,
    const float* const target,
    const float sourceLengthSq
  ) noexcept
  {
    float sum;
    if (!SumOfSquares(target[0], target[1], target[2], sum)) [[unlikely]] {
      return false;
    }
    const float quotient = sum / sourceLengthSq;
    return quotient > kLeastNormal && ScaleVector(dest, source, __builtin_elementwise_sqrt(quotient));
  }

  /**
   * @name A length of zero (a unit told to stop)
   * The routines above decline it, as a test for it would cost every other call up to a cycle. The factor is an exact
   * zero, or a NaN, whose products ScaleLanes() declines. False for any other length.
   * @{
   */
  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorToZeroLength(
    float* const dest,
    const float* const source,
    const float lengthSq,
    const float length
  ) noexcept
  {
    return length == 0.0f && ScaleVector(dest, source, length / __builtin_elementwise_sqrt(lengthSq));
  }

  /**
   * @pre x, y and z are three different floats.
   */
  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorMaxZeroLength(
    float* const x,
    float* const y,
    float* const z,
    const float maxLength,
    const float lengthSq
  ) noexcept
  {
    return maxLength == 0.0f &&
      ScaleLanes(x, y, z, Lanes{*x, *y, *z, 0.0f}, maxLength / __builtin_elementwise_sqrt(lengthSq));
  }

  [[nodiscard, gnu::always_inline]] inline bool ScaleVectorToZeroLengthOf(
    float* const dest,
    const float* const source,
    const float* const target,
    const float sourceLengthSq
  ) noexcept
  {
    return target[0] == 0.0f && target[1] == 0.0f && target[2] == 0.0f &&
      ScaleVector(dest, source, __builtin_elementwise_sqrt(0.0f / sourceLengthSq));
  }
  /**
   * @}
   */

  /**
   * h00 + (h01 - h00) fz, h10 + fz (h11 - h10), then between the two by fx.
   */
  [[nodiscard, gnu::always_inline]] inline bool BilinearHeight(
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fx,
    const float fz,
    float& out
  ) noexcept
  {
    const float nearStep = h01 - h00;
    const float farStep = h11 - h10;
    const float nearProduct = nearStep * fz;
    const float farProduct = fz * farStep;
    const float nearRow = h00 + nearProduct;
    const float farRow = h10 + farProduct;
    const float rowStep = farRow - nearRow;
    const float rowProduct = rowStep * fx;
    out = nearRow + rowProduct;
    // The first test settles any heights but zeros, the second one zeros too.
    const bool absorbed =
      __builtin_fabsf(h00) >= kAbsorbs && __builtin_fabsf(h10) >= kAbsorbs && __builtin_fabsf(nearRow) >= kAbsorbs;
    return IsFinite(out) &&
      (absorbed ||
       !(Lost(nearProduct, nearStep, fz) || Lost(farProduct, farStep, fz) || Lost(rowProduct, rowStep, fx)));
  }

  [[nodiscard, gnu::always_inline]] inline bool SubtractBilinearHeight(
    const float top,
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fx,
    const float fz,
    float& out
  ) noexcept
  {
    float height;
    if (!BilinearHeight(h00, h01, h10, h11, fx, fz, height)) [[unlikely]] {
      return false;
    }
    out = top - height;
    return IsFinite(out);
  }

  /**
   * @brief lower + (upper - lower) word 2^-32.
   *
   * fild loads the word as a signed integer and a negative one gets 2^32 added at _PC_24, so words from
   * 2^31 up are rounded to 24 bits and the others keep all of theirs. The product of 24 by 31 bits is formed
   * in double and then rounded to 24 bits, which is one rounding unless the double was rounded onto a midpoint.
   */
  [[nodiscard, gnu::always_inline]] inline bool TwisterWordInRange(
    const float lower,
    const float upper,
    const std::uint32_t word,
    float& out
  ) noexcept
  {
    const double rounded = static_cast<float>(word);
    const double exact = word;
    const double factor = word >> 31 != 0 ? rounded : exact;
    const double range = upper - lower;
    const double product = range * factor;
    const float scaled = static_cast<float>(product * 0x1p-32); // the scaling itself is exact
    out = lower + scaled;
    constexpr std::uint64_t kDroppedBits = (std::uint64_t{1} << 29) - 1;
    bool midpoint = (std::bit_cast<std::uint64_t>(product) & kDroppedBits) == std::uint64_t{1} << 28;
    if constexpr (detail::kHardwareFma) {
      // An exact product on a midpoint is a tie, which the conversion rounds as the register does.
      midpoint = midpoint && detail::Fma(range, factor, -platform::Product(product)) != 0.0;
    }
    const bool lost = __builtin_fabsf(scaled) <= kLeastNormal && product != 0.0;
    return !midpoint && !lost && IsFinite(out);
  }

  /**
   * Lanes that are zero or at least `least` in size, and not NaN.
   */
  [[nodiscard, gnu::always_inline]] inline Mask ZeroOrFrom(
    const float least,
    const Lanes v
  ) noexcept
  {
    return (v == 0.0f) | (__builtin_elementwise_abs(v) >= least);
  }

  /**
   * How BoxRadiiOnAxes() checks that no product was lost.
   */
  enum class BoxCheck : std::uint8_t
  {
    Operands, ///< By the size of what is multiplied: cheap, and enough for boxes of any usual tilt.
    Products, ///< Product by product, for a component too small for the first check.
  };

  /**
   * @brief The box's radius along four axes at once: the sum over its axes of |axis . a| extent.
   *
   * The x87 adds the first two products of each dot in one order or the other, which is the same sum.
   *
   * BoxCheck::Operands: a box lane of 2^-50 or more times an axis lane or a dot of 2^-75 or more is above 2^-126.
   *
   * BoxCheck::Products: a sum of three that reaches 2^-70 is the x87's whichever of its products were lost. If its
   * first partial sum is under 2^-100, the third product is about 2^-70 and absorbs it whole. Otherwise one of the
   * first two products is 2^-101 or more and absorbs a lost other one, and the partial sum absorbs a lost third.
   *
   * @param box The lanes of a Box3f: centre, three axes, three extents.
   * @param x,y,z The four axes' components.
   * @return Which lanes of `out` hold the exact routine's bits, all ones or zero each.
   */
  template <BoxCheck kCheck>
  [[nodiscard, gnu::always_inline]] inline Mask BoxRadiiOnAxes(
    const float* const box,
    const Lanes x,
    const Lanes y,
    const Lanes z,
    Lanes& out
  ) noexcept
  {
    constexpr float kLeastBox = 0x1p-50f;
    constexpr float kLeastAxis = 0x1p-75f;
    constexpr float kLeastSum = 0x1p-70f;
    constexpr bool kOperands = kCheck == BoxCheck::Operands;
    Mask inside = Mask(-1);
    if constexpr (kOperands) {
      const Lanes first = {box[3], box[4], box[5], box[6]};
      const Lanes second = {box[7], box[8], box[9], box[10]};
      const Lanes third = {box[11], box[12], box[13], box[14]};
      const Mask boxInside =
        ZeroOrFrom(kLeastBox, first) & ZeroOrFrom(kLeastBox, second) & ZeroOrFrom(kLeastBox, third);
      inside = ZeroOrFrom(kLeastAxis, x) & ZeroOrFrom(kLeastAxis, y) & ZeroOrFrom(kLeastAxis, z);
      inside &= __builtin_reduce_and(boxInside) ? -1 : 0;
    }
    Lanes terms[3];
    Mask lostTerms = Mask(0);
    for (int i = 0; i < 3; ++i) {
      const float* const axis = box + 3 + i * 3;
      const Lanes alongZ = z * axis[2];
      const Lanes alongY = y * axis[1];
      const Lanes alongX = x * axis[0];
      const Lanes size = __builtin_elementwise_abs((alongZ + alongY) + alongX);
      terms[i] = size * box[12 + i];
      if constexpr (kOperands) {
        inside &= ZeroOrFrom(kLeastAxis, size);
      } else {
        const Mask lost =
          Lost(alongZ, z, Lanes(axis[2])) | Lost(alongY, y, Lanes(axis[1])) | Lost(alongX, x, Lanes(axis[0]));
        inside &= ~lost | (size >= kLeastSum);
        lostTerms |= Lost(terms[i], size, Lanes(box[12 + i]));
      }
    }
    out = (terms[2] + terms[1]) + terms[0];
    const Lanes total = __builtin_elementwise_abs(out);
    return inside & (~lostTerms | (total >= kLeastSum)) & (total < kInfinity);
  }
} // namespace fa::x87::fast
