// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <bit>
#include <cstdint>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

/**
 * Added in our engine implementation (#262): the x87 instruction sequences of
 * legacy/math/X87Routines.h in software, bit for bit what the x87 unit stores, for targets without
 * one (ARM64). The functions here have the routines' signatures. legacy/math/x87 holds their code, in
 * X87SoftTrig.cpp and its neighbours, which also define the routines' C names (msvc8_x87_*) when the
 * build takes the software (SCFA_SOFT_X87). A test can link both these and the assembly on x86-64 to
 * compare them on real hardware (tools/x87-oracle).
 *
 * Model of the hardware:
 *   - Arithmetic (fadd, fsub, fmul, fdiv, fsqrt and their forms) rounds the exact result once to
 *     the precision-control width (24 bits at _PC_24) to nearest-even, keeping the extended
 *     exponent range: nothing overflows at FLT_MAX or turns denormal below FLT_MIN until the store.
 *   - fld, fild, fldl2e/fldln2/fldlg2/fld1, fchs, fabs, fxch: exact. frndint and fscale: exact
 *     (round to nearest-even integer; exponent add).
 *   - fstp m32 / m64: one rounding to binary32 / binary64, with denormals and overflow to infinity.
 *     fistp m32: round to nearest-even, the integer indefinite 0x80000000 outside int32 or for NaN.
 *   - fsin, fcos, fptan, fyl2x, f2xm1, fpatan: Intel's own procedures, their last-bit errors included
 *     (https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#the-procedures). The angle is
 *     reduced exactly by Intel's 66-bit pi; |x| >= 2^63 is out of range and left unchanged.
 *   - NaNs: an invalid operation gives the real indefinite (negative quiet NaN, 0xFFC00000 as a
 *     float); a NaN operand propagates quieted; of two NaNs the one with the larger significand.
 *
 * GUARDED(sim-parity): a processor without x87 gives the bits of Intel's, wrong last bits included.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/rounding.md#x87-in-software
 * - **Differs:** ARM64 has no such unit, and AMD's rounds some results in another way than Intel's.
 * - **Right:** what an Intel processor stores.
 * - **Use:** the functions of legacy/math/X87Math.h, which choose.
 * - **Never:** a correctly rounded function in their place.
 * - **Test:** X87Soft.InstructionsGiveIntelsRegisters, X87HardCases.SoftwareGivesIntelsBits
 */
namespace fa::x87
{
  /**
   * Operands whose result the instructions give by rule, without a calculation, and which a game sends more often
   * than any other: docs/development/X87_MATH.md, "What a game sends most". Every way to a routine asks them first.
   */
  namespace known
  {
    [[nodiscard]] inline bool IsFinite(
      const float x
    ) noexcept
    {
      return __builtin_fabsf(x) < __builtin_inff();
    }

    /**
     * Whether fpatan gives y itself as the angle: a zero y, with a finite x that is not negative, a zero too.
     */
    [[nodiscard]] inline bool AngleIsItsZero(
      const float y,
      const float x
    ) noexcept
    {
      return y == 0.0f && std::bit_cast<std::uint32_t>(x) < 0x7F800000u;
    }

    /**
     * Whether the quotient is 1, whose logarithm fyl2x gives as +0: the product is a zero with the scale's sign.
     */
    [[nodiscard]] inline bool LogarithmIsZero(
      const float numerator,
      const float denominator,
      const float scale
    ) noexcept
    {
      return numerator == denominator && numerator != 0.0f && IsFinite(numerator) && IsFinite(scale);
    }
  } // namespace known

  // GUARDED(speed): every routine declared up to the matching pop is `hot`, every exact fallback `cold`.
  //   Why: the routines then lie together in .text.hot, away from the exact model they rarely need, and the
  //     compiler never weighs a routine's size against its speed. No difference measured on an Apple M4.
  //   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings
  //   Guard: x87_layers fails when the marks are gone, x87_codegen_shape when a fallback leaves the cold section and no
  //     recorded profile put it elsewhere:
  //     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Shape.cmake
  //   To change it: update this block, its doc entry and its guards together.
#pragma clang attribute push(__attribute__((hot)), apply_to = function)

  /**
   * @brief fmod(x, y) for a quotient below 2^53 and an x that is not zero; false for the rest.
   *
   * The remainder of such a quotient is one fused operation, and as its value is a double, nothing rounds. The CRT's
   * loop takes the time of forty operations for any quotient.
   */
  [[nodiscard]] bool SmallRemainder(double x, double y, double& remainder) noexcept;

  /**
   * fld a; fmul b; fstp dword at _PC_24.
   */
  [[nodiscard]] float Multiply(float a, float b) noexcept;

  [[nodiscard]] float Sinf(float x) noexcept;
  [[nodiscard]] float Cosf(float x) noexcept;
  struct SineCosine
  {
    float sine;
    float cosine;
  };
  /**
   * Sinf(x) and Cosf(x), in little more than the time of one.
   */
  [[nodiscard]] SineCosine SinCosf(float x) noexcept;
  [[nodiscard]] float Tanf(float x) noexcept;
  [[nodiscard]] float Atan2f(float y, float x) noexcept;
  [[nodiscard]] double Acos(double x) noexcept;
  [[nodiscard]] double Asin(double x) noexcept;
  /**
   * Acos() and Asin() of a float, stored as a float after the double: float(Acos(double(x))).
   */
  [[nodiscard]] float Acosf(float x) noexcept;
  [[nodiscard]] float Asinf(float x) noexcept;
  [[nodiscard]] double Pow(double x, double y) noexcept;
  [[nodiscard]] float Atan2Difference(float firstY, float firstX, float secondY, float secondX) noexcept;
  [[nodiscard]] float Atan2Plus(float y, float x, float addend) noexcept;
  [[nodiscard]] float SinTimesCos(float sinArg, float cosArg) noexcept;
  [[nodiscard]] float SinOfProductTimes(float a, float b, float factor) noexcept;
  [[nodiscard]] float TwisterWordInRange(float lower, float upper, std::uint32_t word) noexcept;
  void SlerpSphericalBlend(
    float* outLanes,
    const float* q1Lanes,
    const float* rhsLanes,
    float angle,
    float oneMinusT,
    float t
  ) noexcept;
  [[nodiscard]] float IntrinsicExp(float x) noexcept;
  [[nodiscard]] float IntrinsicLn(float x) noexcept;
  [[nodiscard]] float IntrinsicLog10(float x) noexcept;
  [[nodiscard]] float IntrinsicLnQuotient(float x, double base) noexcept;
  [[nodiscard]] float ScaledLnQuotient(float numerator, float denominator, float scale) noexcept;
  [[nodiscard]] float CosTimesCos(float firstArg, float secondArg) noexcept;
  [[nodiscard]] float BilinearHeight(float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;
  [[nodiscard]] float
  SubtractBilinearHeight(float top, float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;
  /**
   * `fld; fistp`: nearest-even, the integer indefinite outside int32 and for NaN. Inline: it is shorter than a call.
   */
  [[nodiscard]] inline std::int32_t RoundToInt(
    const float value
  ) noexcept
  {
#if defined(__SSE__)
    return _mm_cvtss_si32(_mm_set_ss(value)); // the same rounding and indefinite; nearbyint would be a call here
#else
    const float nearest = __builtin_elementwise_nearbyint(value);
    if (!(nearest >= -0x1p31f && nearest < 0x1p31f)) {
      return static_cast<std::int32_t>(0x80000000u);
    }
    return static_cast<std::int32_t>(nearest);
#endif
  }
  void ScaleVectorMaxLength(float* x, float* y, float* z, float maxLength, float lengthSq) noexcept;
  void ScaleVectorToLength(float* destLanes, const float* sourceLanes, float lengthSq, float length) noexcept;
  void ScaleVector(float* destLanes, const float* sourceLanes, float scale) noexcept;
  [[nodiscard]] float BoxRadiusOnAxis(const float* boxLanes, const float* axisLanes) noexcept;
  /**
   * Four floats in one vector register.
   */
  using FloatLanes = float __attribute__((ext_vector_type(4)));
  /**
   * BoxRadiusOnAxis() for four axes, given as their x, their y and their z.
   */
  [[nodiscard]] FloatLanes
  BoxRadiiOnAxes(const float* boxLanes, FloatLanes axesX, FloatLanes axesY, FloatLanes axesZ) noexcept;
  void ScaleVectorToLengthOf(
    float* destLanes,
    const float* sourceLanes,
    const float* targetLanes,
    float sourceLengthSq
  ) noexcept;
  [[nodiscard]] float VectorLengthZYX(const float* lanes) noexcept;

#pragma clang attribute pop

  namespace testing
  {
    /**
     * The routines on the exact model only, so a test can check that the fast paths give its bits
     * wherever they are taken.
     */
    [[nodiscard]] float SinfExact(float x) noexcept;
    [[nodiscard]] float CosfExact(float x) noexcept;
    [[nodiscard]] float TanfExact(float x) noexcept;
    [[nodiscard]] float Atan2fExact(float y, float x) noexcept;
    [[nodiscard]] double AcosExact(double x) noexcept;
    [[nodiscard]] double AsinExact(double x) noexcept;
    [[nodiscard]] float AcosfExact(float x) noexcept;
    [[nodiscard]] float AsinfExact(float x) noexcept;
    [[nodiscard]] double PowExact(double x, double y) noexcept;
    [[nodiscard]] float Atan2DifferenceExact(float firstY, float firstX, float secondY, float secondX) noexcept;
    [[nodiscard]] float Atan2PlusExact(float y, float x, float addend) noexcept;
    [[nodiscard]] float SinTimesCosExact(float sinArg, float cosArg) noexcept;
    [[nodiscard]] float SinOfProductTimesExact(float a, float b, float factor) noexcept;
    void SlerpSphericalBlendExact(
      float* outLanes,
      const float* q1Lanes,
      const float* rhsLanes,
      float angle,
      float oneMinusT,
      float t
    ) noexcept;
    [[nodiscard]] float IntrinsicExpExact(float x) noexcept;
    [[nodiscard]] float IntrinsicLnExact(float x) noexcept;
    [[nodiscard]] float IntrinsicLog10Exact(float x) noexcept;
    [[nodiscard]] float IntrinsicLnQuotientExact(float x, double base) noexcept;
    [[nodiscard]] float ScaledLnQuotientExact(float numerator, float denominator, float scale) noexcept;
    [[nodiscard]] float CosTimesCosExact(float firstArg, float secondArg) noexcept;
    [[nodiscard]] float
    BilinearHeightExact(float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;
    [[nodiscard]] float SubtractBilinearHeightExact(
      float top,
      float h00,
      float h01,
      float h10,
      float h11,
      float fracX,
      float fracZ
    ) noexcept;
    void ScaleVectorMaxLengthExact(float* x, float* y, float* z, float maxLength, float lengthSq) noexcept;
    void ScaleVectorToLengthExact(float* destLanes, const float* sourceLanes, float lengthSq, float length) noexcept;
    void ScaleVectorExact(float* destLanes, const float* sourceLanes, float scale) noexcept;
    [[nodiscard]] float BoxRadiusOnAxisExact(const float* boxLanes, const float* axisLanes) noexcept;
    [[nodiscard]] float VectorLengthZYXExact(const float* lanes) noexcept;
    void ScaleVectorToLengthOfExact(
      float* destLanes,
      const float* sourceLanes,
      const float* targetLanes,
      float sourceLengthSq
    ) noexcept;
    [[nodiscard]] float TwisterWordInRangeExact(float lower, float upper, std::uint32_t word) noexcept;

    /**
     * An x87 register as `fstp m80` writes it: the significand, then the sign and the biased exponent.
     */
    struct Extended
    {
      std::uint64_t significand;
      std::uint16_t signExponent;
    };
    /**
     * @name The transcendental instructions on whole registers
     *
     * A routine stores 24 or 53 bits of a result, which hides a wrong 64th bit; these return all of it.
     * @pre Operands are zeros or normal numbers inside the instruction's domain: |x| < 2^63 for the
     * trigonometric ones, |x| <= 1 for f2xm1.
     * @{
     */
    [[nodiscard]] Extended Fsin(Extended x) noexcept;
    [[nodiscard]] Extended Fcos(Extended x) noexcept;
    [[nodiscard]] Extended Fptan(Extended x) noexcept;
    [[nodiscard]] Extended F2xm1(Extended x) noexcept;
    [[nodiscard]] Extended Fyl2x(Extended y, Extended x) noexcept;
    [[nodiscard]] Extended Fpatan(Extended y, Extended x) noexcept;
    /**
     * @}
     * The square root asin and acos give fpatan beside x: sqrt((1 + x)(1 - x)) at 24 bits.
     */
    [[nodiscard]] Extended AcosAsinRadicand(double x) noexcept;
    /**
     * `fld m64`: the register that holds x.
     */
    [[nodiscard]] Extended Fld(double x) noexcept;

    /**
     * A nonzero value of 67 significant bits: (8 * high + low) * 2^(exponent - 66), high's top bit set, low < 8.
     */
    struct Internal
    {
      std::uint64_t high;
      std::uint8_t low;
      int exponent;
      bool negative;
    };
    /**
     * log2(x) as fyl2x holds it before the one multiplication by y.
     * @pre x is positive, finite and not 1.
     */
    [[nodiscard]] Internal Log2(Extended x) noexcept;

    /**
     * |x| less a whole number of quarter turns of the instructions' 66-bit pi.
     */
    struct Reduced
    {
      Internal rest;     ///< At most an eighth turn in magnitude.
      unsigned quadrant; ///< The quarter turns taken off, modulo 4.
    };
    /**
     * |x| as fsin, fcos and fptan reduce it.
     * @pre 1/2 <= |x| < 2^63. The rest is then never 0.
     */
    [[nodiscard]] Reduced ReduceAngle(Extended x) noexcept;
  } // namespace testing
} // namespace fa::x87
