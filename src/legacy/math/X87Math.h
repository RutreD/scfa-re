// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/math/X87Soft.h"
#include "platform/PlatformDefines.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

#if SCFA_ARCH_X86 || SCFA_ARCH_X64
#include <xmmintrin.h>
#endif

namespace fa
{
  /**
   * Added in our engine implementation (sim_SseIntRounding, x86/x64): `RoundToInt` converts with SSE's `cvtss2si`
   * (nearest even under the sim's MXCSR), `FloorToIntX87`, `CeilToIntX87` and `TruncateToInt` with `cvttss2si`
   * (toward zero, then the step down or up). Both store the integer indefinite 0x80000000 for a NaN and outside
   * the range, as `fistp` does, so no x87 routine, libm call or range compare is left. Same value for every float.
   */
  extern bool gSseIntRounding;

  /**
   * Added in our engine implementation (sim_FmaMath, x86-64 processors with a fused multiply-add): sinf, atan2f, pow
   * and their neighbours below run legacy/math/x87's fast paths instead of the x87 unit's instructions, in a fraction
   * of their time. The fast paths give an Intel x87 unit's bits on every processor.
   */
  struct FmaMath
  {
    bool wanted; ///< sim_FmaMath
    bool usable; ///< Set once at the start: the build has the fast paths, and the processor their instructions.
  };
  extern FmaMath gFmaMath;

  /**
   * Added in our engine implementation (sim_KnownMathAnswers): Atan2Plus, Atan2Difference, ScaledLnQuotient and fmod
   * answer the operands that a rule of their instructions decides (x87::known, a dividend below its divisor) in front
   * of the x87 unit or the software's routine. The fast paths of sim_FmaMath have the same rules themselves.
   */
  extern bool gKnownMathAnswers;

  /**
   * GUARDED(sim-parity): a float outside the range of int becomes the number that x87 stores.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/conversions.md#floor-ceiling-and-nearest
   * - **Differs:** x86 stores 0x80000000, ARM64 the nearest int and 0 for a NaN; in C++ it is undefined.
   * - **Right:** 0x80000000, and 0x7FFFFFFF for the floor of a NaN.
   * - **Use:** fa::RoundToInt, fa::FloorToIntX87, fa::CeilToIntX87
   * - **Never:** static_cast<int>(std::floor(x)), where x may leave the range.
   * - **Test:** X87Integer.NaNs, X87Integer.WholeNumbersHalvesAndTheRangesEnds, SimKernels.SseIntRoundingMatchesX87
   */
  [[nodiscard]] std::int32_t RoundToInt(float value) noexcept;
  /**
   * Outside the int range the `fistp` stores the integer indefinite 0x80000000, and a NaN floors to 0x7FFFFFFF.
   * `static_cast<int>(floor(x))` is undefined there.
   */
#if SCFA_ARCH_ARM64
  /**
   * Inline: the grid and terrain code converts coordinates in hot loops, and a call costs more than the conversion.
   * Inside the int range the original's frndint, borrow and fistp are floor (one fcvtms) and ceil (one fcvtps).
   */
  [[nodiscard]] inline std::int32_t FloorToIntX87(
    const float value
  ) noexcept
  {
    if (value >= -0x1p31f && value < 0x1p31f) [[likely]] {
      return static_cast<std::int32_t>(std::floor(value));
    }
    // A NaN takes the borrow of its unordered compare.
    return value != value ? 0x7FFFFFFF : std::numeric_limits<std::int32_t>::min();
  }
  [[nodiscard]] inline std::int32_t CeilToIntX87(
    const float value
  ) noexcept
  {
    if (value >= -0x1p31f && value < 0x1p31f) [[likely]] {
      return static_cast<std::int32_t>(std::ceil(value));
    }
    return std::numeric_limits<std::int32_t>::min();
  }
#elif SCFA_ARCH_X86 || SCFA_ARCH_X64 // sim_SseIntRounding
  namespace detail
  {
    /**
     * What sim_SseIntRounding 0 selects: the conversions on the x87 unit, or on its software.
     */
    [[nodiscard]] std::int32_t RoundToIntOnX87(float value) noexcept;
    [[nodiscard]] std::int32_t FloorToIntOnX87(float value) noexcept;
    [[nodiscard]] std::int32_t CeilToIntOnX87(float value) noexcept;
  } // namespace detail

  // GUARDED(sim-parity): equal results, shown by SimKernels.SseIntRoundingMatchesX87.
  // Inline for the same reason as on ARM64. cvtss2si rounds as `fistp` does under the sim's MXCSR.
  [[nodiscard]] inline std::int32_t RoundToInt(
    const float value
  ) noexcept
  {
    if (gSseIntRounding) [[likely]] {
      return _mm_cvtss_si32(_mm_set_ss(value));
    }
    return detail::RoundToIntOnX87(value);
  }
  // GUARDED(sim-parity): equal results, shown by SimKernels.SseIntRoundingMatchesX87.
  // Toward zero, then one down for a negative fraction: the floor inside the int range, under any rounding mode.
  [[nodiscard]] inline std::int32_t FloorToIntX87(
    const float value
  ) noexcept
  {
    if (gSseIntRounding) [[likely]] {
      const std::int32_t whole = _mm_cvttss_si32(_mm_set_ss(value));
      if (whole == std::numeric_limits<std::int32_t>::min()) [[unlikely]] {
        // -2^31 itself, outside the range, or a NaN, which takes the borrow of its unordered compare.
        return value != value ? 0x7FFFFFFF : whole;
      }
      return whole - (value < static_cast<float>(whole) ? 1 : 0);
    }
    return detail::FloorToIntOnX87(value);
  }
  // GUARDED(sim-parity): equal results, shown by SimKernels.SseIntRoundingMatchesX87.
  // The same with one up for a positive fraction; a NaN and what lies outside the range keep 0x80000000.
  [[nodiscard]] inline std::int32_t CeilToIntX87(
    const float value
  ) noexcept
  {
    if (gSseIntRounding) [[likely]] {
      const std::int32_t whole = _mm_cvttss_si32(_mm_set_ss(value));
      if (whole == std::numeric_limits<std::int32_t>::min()) [[unlikely]] {
        return whole;
      }
      return whole + (value > static_cast<float>(whole) ? 1 : 0);
    }
    return detail::CeilToIntOnX87(value);
  }
#else
  [[nodiscard]] std::int32_t FloorToIntX87(float value) noexcept;
  [[nodiscard]] std::int32_t CeilToIntX87(float value) noexcept;
#endif
  /**
   * The MSVC8 CRT's `__ftol2_sse`: truncation toward zero, and the integer indefinite 0x80000000 for
   * NaN or a value outside the int32 range.
   *
   * GUARDED(sim-parity): the same for a cast, which cuts the fraction off.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/conversions.md#truncation
   * - **Differs:** as with the floor: another number for the same float on each processor.
   * - **Right:** 0x80000000, and 0x8000000000000000 for 64 bits.
   * - **Use:** fa::TruncateToInt, fa::TruncateToInt64
   * - **Never:** static_cast<int>(x), where x may leave the range.
   * - **Test:** X87Truncation.TheRangesEndsAndNaNs
   */
  [[nodiscard]] inline std::int32_t TruncateToInt(
    const float value
  ) noexcept
  {
    // GUARDED(sim-parity): equal results, shown by SimKernels.SseIntRoundingMatchesX87.
#if SCFA_ARCH_X86 || SCFA_ARCH_X64 // sim_SseIntRounding
    // cvttss2si stores 0x80000000 itself for a NaN and outside the range: the compares below add nothing to it.
    if (gSseIntRounding) [[likely]] {
      return _mm_cvttss_si32(_mm_set_ss(value));
    }
#endif
    constexpr float kInt32Bound = 2147483648.0f;
    if (!(value > -kInt32Bound - 1.0f && value < kInt32Bound)) {
      return static_cast<std::int32_t>(0x80000000u);
    }
    return static_cast<std::int32_t>(value);
  }
  /**
   * The same for `fistp qword` under round-toward-zero (math_randomseed): the integer indefinite 0x8000000000000000 for
   * NaN or a value outside the int64 range.
   */
  [[nodiscard]] inline std::int64_t TruncateToInt64(
    const float value
  ) noexcept
  {
    constexpr float kInt64Bound = 9223372036854775808.0f;
    if (!(value >= -kInt64Bound && value < kInt64Bound)) {
      return static_cast<std::int64_t>(0x8000000000000000ull);
    }
    return static_cast<std::int64_t>(value);
  }
  /**
   * A double multiply rounds twice (53 bits, then 24) and can land one float
   * away.
   */
  [[nodiscard]] float MulTwisterWord(float factor, std::uint32_t word) noexcept;
  /**
   * `lower + (upper - lower) * word * 2^-32` exactly as CRandomStream::FRand forms it: the word loaded as above, then
   * the range, the product, the 2^-32 scale and the sum all on the x87 stack under 24-bit precision control.
   */
  [[nodiscard]] float TwisterWordInRange(float lower, float upper, std::uint32_t word) noexcept;

  /**
   * A pure-float `scale = max / sqrtf(lenSq)` rounds the scale to 24 bits before the multiplies, so each component can
   * land one ulp away from the engine's single rounding - enough to drift a lockstep simulation's path nodes.
   */
  void ScaleVectorByMaxLengthX87(float& x, float& y, float& z, float maxLength) noexcept;

  /**
   * QuatToAxisAndAngle is the same chain with length 1 (`fld1; fdivrp`).
   */
  void ScaleVectorToLengthX87(float* destLanes, const float* sourceLanes, float lengthSq, float targetLength) noexcept;

  /**
   * `dest[i] = source[i] * scale` with each product formed on the x87 stack and stored once: under 24-bit precision
   * control that rounds the mantissa first and the float exponent range second.
   */
  void ScaleVectorX87(float* destLanes, const float* sourceLanes, float scale) noexcept;

  /**
   * The radius of an oriented box along `axisLanes` (not required to be unit length):
   * `(|axis.A2|*e2 + |axis.A1|*e1) + |axis.A0|*e0`, each dot summed (y, z) then x.
   */
  [[nodiscard]] float BoxRadiusOnAxisX87(const float* boxLanes, const float* axisLanes) noexcept;
#if SCFA_SOFT_X87 // math/rounding#x87-in-software
  /**
   * As many axes as BoxRadiiOnAxesX87() takes at once: the software projects four in the time of one.
   */
  using AxisLanes = x87::FloatLanes;
  [[nodiscard]] inline AxisLanes BoxRadiiOnAxesX87(
    const float* const boxLanes,
    const AxisLanes axesX,
    const AxisLanes axesY,
    const AxisLanes axesZ
  ) noexcept
  {
    return x87::BoxRadiiOnAxes(boxLanes, axesX, axesY, axesZ);
  }
#elif SCFA_X87_KERNELS // sim_SseBoxRadius
  /**
   * Added in our engine implementation: four axes in the SSE arithmetic of legacy/math/x87, which gives the x87
   * unit's bits for each or leaves it to the exact routine. Off: every axis in its own call of the x87 unit.
   */
  using AxisLanes = x87::FloatLanes;
  extern bool gSseBoxRadius;
  namespace detail
  {
    [[nodiscard]] AxisLanes
    BoxRadiiOnX87(const float* boxLanes, AxisLanes axesX, AxisLanes axesY, AxisLanes axesZ) noexcept;
  }
  [[nodiscard]] inline AxisLanes BoxRadiiOnAxesX87(
    const float* const boxLanes,
    const AxisLanes axesX,
    const AxisLanes axesY,
    const AxisLanes axesZ
  ) noexcept
  {
    if (gSseBoxRadius) [[likely]] {
      return x87::BoxRadiiOnAxes(boxLanes, axesX, axesY, axesZ);
    }
    return detail::BoxRadiiOnX87(boxLanes, axesX, axesY, axesZ);
  }
#else
  /**
   * The x87 unit projects one axis at a time.
   */
  using AxisLanes = float;
  [[nodiscard]] inline AxisLanes BoxRadiiOnAxesX87(
    const float* const boxLanes,
    const AxisLanes axisX,
    const AxisLanes axisY,
    const AxisLanes axisZ
  ) noexcept
  {
    const float axis[3] = {axisX, axisY, axisZ};
    return BoxRadiusOnAxisX87(boxLanes, axis);
  }
#endif

  /**
   * The MSVC8 CRT's `fmod` (`_CIfmod`, x87 table dispatch): a zero dividend returns +0 for a finite non-zero divisor,
   * where the modern CRT keeps the dividend's sign (`fmod(-0, y) == -0`).
   *
   * GUARDED(sim-parity): fmod and frexp of a zero give +0.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/nan-and-zero.md#remainder-of-zero
   * - **Differs:** today's C libraries keep the sign of the zero.
   * - **Right:** +0, as the original game's library.
   * - **Use:** fa::fmod, fa::frexp
   * - **Never:** std::fmod or std::frexp in the simulation.
   * - **Test:** Existing_SimMath.GoldenParity
   */
  [[nodiscard]] double fmod(double x, double y) noexcept;

  /**
   * The MSVC8 CRT's `frexp`. A zero of either sign returns +0 with exponent 0 (`_decomp` answers zero with the `fldz`
   * it compared against), where the modern CRT keeps -0.
   */
  [[nodiscard]] double frexp(double x, int* exponent) noexcept;

  /**
   * For the integer form the exact product needs up to 55 bits. Computed in
   * software, so x86 and x64 give the same bits.
   */
  [[nodiscard]] float MultiplyX87(float a, float b) noexcept;
  [[nodiscard]] float MultiplyIntegerX87(std::int32_t integer, float factor) noexcept;

  /**
   * Under 24-bit precision control the sum rounds its mantissa to single but keeps the extended exponent, so it cannot
   * overflow to infinity before the halving brings it back into float range.
   */
  [[nodiscard]] double HalfSumX87(float a, float b) noexcept;
  [[nodiscard]] float HalfAbsDifferenceX87(float minuend, float subtrahend) noexcept;

  /**
   * In float, a short source (|s| ~ 1e-18 against |t| ~ 100) overflowed the ratio and returned infinities where the
   * engine returns a vector of length
   */
  void ScaleVectorToLengthOfX87(
    float* destLanes,
    const float* sourceLanes,
    const float* targetLanes,
    float sourceLengthSq
  ) noexcept;

  /**
   * Terrain interpolation uses the simulation's 24-bit x87 arithmetic.
   */
  [[nodiscard]] float BilinearHeight(float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;

  [[nodiscard]] float
  SubtractBilinearHeight(float top, float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;

  /**
   * With intrinsics on, MSVC8 expanded the engine's float trig to the x87 transcendental instructions: `sinf` is
   * `fld; fsin`, `cosf` is `fld; fcos`, the float `atan2` is `fld; fld; fpatan`.
   *
   * GUARDED(sim-parity): the simulation computes sine, power, logarithm and the like itself.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/math-library.md#sine-power-and-the-like
   * - **Differs:** each system's library, and each version of it, rounds them in its own way.
   * - **Right:** the bits of Intel's x87 unit.
   * - **Use:** fa::sinf, fa::atan2f, fa::pow and their neighbours here.
   * - **Never:** std::sin and the like in the simulation.
   * - **Test:** X87HardCases.SoftwareGivesIntelsBits, Existing_SimMath.GoldenParity
   */
  [[nodiscard]] float sinf(float x) noexcept;
  [[nodiscard]] float cosf(float x) noexcept;
#if SCFA_SOFT_X87
  using x87::SineCosine;
#else
  struct SineCosine
  {
    float sine;
    float cosine;
  };
#endif
  /**
   * sinf(x) and cosf(x). The software x87 reduces the angle once for both.
   */
  [[nodiscard]] SineCosine SinCosX87(float x) noexcept;
  [[nodiscard]] float tanf(float x) noexcept;
  [[nodiscard]] float atanf(float x) noexcept;
  [[nodiscard]] float atan2f(float y, float x) noexcept;
  /**
   * First angle is stored as float; the second stays in x87 through subtraction.
   */
  [[nodiscard]] float Atan2Difference(float firstY, float firstX, float secondY, float secondX) noexcept;
  /**
   * Inlined `fsin`/`fcos` results stay unrounded on the x87 stack and only their product rounds, under 24-bit precision
   * control: sin(sinArg) * cos(cosArg) and cos(firstArg) * cos(secondArg).
   */
  [[nodiscard]] float Atan2Plus(float y, float x, float addend) noexcept;
  [[nodiscard]] float SinTimesCos(float sinArg, float cosArg) noexcept;
  [[nodiscard]] float SinOfProductTimes(float a, float b, float factor) noexcept;
  void SlerpSphericalBlend(
    float* outLanes,
    const float* q1Lanes,
    const float* rhsLanes,
    float angle,
    float oneMinusT,
    float t
  ) noexcept;

  /**
   * MSVC8's /Oi intrinsic expansions of `exp`, `log` and `log10`, as the engine's Lua math library inlines them.
   * `fyl2x`/`f2xm1` ignore precision control.
   */
  [[nodiscard]] float IntrinsicExp(float x) noexcept;
  [[nodiscard]] float IntrinsicLn(float x) noexcept;
  [[nodiscard]] float IntrinsicLog10(float x) noexcept;
  /**
   * `log(x) / log(base)` with both /Oi `log` intrinsics inlined (`fldln2; fxch; fyl2x` twice, then `fdivp`), only the
   * quotient does. Rounding `IntrinsicLn(x)` to float first can land one float away.
   */
  [[nodiscard]] float IntrinsicLnQuotient(float x, double base) noexcept;
  /**
   * `log(numerator / denominator) * scale` with the /Oi `log` intrinsic inlined, as HaStar's edge-cost quantizer forms
   * it: `fld; fdiv; fldln2; fxch; fyl2x; fmul; fstp`.
   */
  [[nodiscard]] float ScaledLnQuotient(float numerator, float denominator, float scale) noexcept;
  [[nodiscard]] float CosTimesCos(float firstArg, float secondArg) noexcept;

  /**
   * Except for acosf and AsinfX87 below, these float functions go through a double routine and round once, which is
   * what the x86 CRT's own float overloads do.
   */
  [[nodiscard]] float asinf(float x) noexcept;
  /**
   * `acos(double)` below, its result stored as a float.
   */
  [[nodiscard]] float acosf(float x) noexcept;
  /**
   * The MSVC8 CRT's `acos` (`_CIacos`): its x87 body for |x| <= 1, at the caller's
   * precision on x86, which is 24 bits in the game, and at 24 bits elsewhere.
   */
  [[nodiscard]] double acos(double x) noexcept;
  /**
   * The MSVC8 CRT's `asin` (`_CIasin`).
   * |x| <= 1 takes the x87 body: atan2(x, sqrt((1 + x) * (1 - x))), whose adds.
   */
  [[nodiscard]] double asin(double x) noexcept;
  /**
   * `asin(double)` above, its result stored as a float. asinf() is another function: it never takes the x87 body.
   */
  [[nodiscard]] float AsinfX87(float x) noexcept;
  /**
   * The MSVC8 CRT's `pow` (`_CIpow`). A
   * positive finite base takes the x87 body: `fyl2x`, then `frndint`/`f2xm1`/`fscale`.
   */
  [[nodiscard]] double pow(double x, double y) noexcept;
  [[nodiscard]] float expf(float x) noexcept;
  [[nodiscard]] float logf(float x) noexcept;

  /**
   * Drop-in spellings for `std::sin` and friends with the same overload resolution: a `float` argument takes the
   * functions above, anything else (double, mixed or integral arguments) forwards to `std::` unchanged.
   */
  [[nodiscard]] inline float sin(
    const float x
  ) noexcept
  {
    return sinf(x);
  }
  [[nodiscard]] inline float cos(
    const float x
  ) noexcept
  {
    return cosf(x);
  }
  [[nodiscard]] inline float tan(
    const float x
  ) noexcept
  {
    return tanf(x);
  }
  [[nodiscard]] inline float atan(
    const float x
  ) noexcept
  {
    return atanf(x);
  }
  [[nodiscard]] inline float asin(
    const float x
  ) noexcept
  {
    return asinf(x);
  }
  [[nodiscard]] inline float acos(
    const float x
  ) noexcept
  {
    return acosf(x);
  }
  [[nodiscard]] inline float exp(
    const float x
  ) noexcept
  {
    return expf(x);
  }
  [[nodiscard]] inline float log(
    const float x
  ) noexcept
  {
    return logf(x);
  }
  [[nodiscard]] inline float atan2(
    const float y,
    const float x
  ) noexcept
  {
    return atan2f(y, x);
  }

  /**
   * `sqrt((z*z + y*y) + x*x)` of `lanes` with the squares, the sum and the `fsqrt` all on the x87 stack and one float
   * store at the end.
   */
  [[nodiscard]] float VectorLengthZYXX87(const float* lanes) noexcept;

  /**
   * Plan WPL.11: no generic forward to the host's libm. Any other argument type is an error
   * here instead of a host call (or a silent conversion to the float overloads above); the
   * caller picks the engine function or, outside the sim, `std::` by name.
   */
  template <class T>
    requires(!std::is_same_v<T, float>)
  float sin(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float>)
  float cos(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float>)
  float tan(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float>)
  float atan(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float> && !std::is_same_v<T, double>)
  float asin(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float> && !std::is_same_v<T, double>)
  float acos(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float>)
  float exp(T x) = delete;
  template <class T>
    requires(!std::is_same_v<T, float>)
  float log(T x) = delete;
  template <class Y, class X>
    requires(!(std::is_same_v<Y, float> && std::is_same_v<X, float>))
  float atan2(Y y, X x) = delete;
  template <class B, class E>
    requires(!(std::is_same_v<B, float> && std::is_same_v<E, float>))
  float pow(B base, E exponent) = delete;
} // namespace fa

#if SCFA_SOFT_X87
#include "legacy/math/X87MathSoft.h"
#endif
