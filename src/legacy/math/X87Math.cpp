// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/math/X87Math.h"
#include "legacy/math/Libm.h"
#include "legacy/math/X87Block.h"
#include "legacy/math/X87Routines.h"
#include "platform/NanSign.h"
#if SCFA_X87_KERNELS // sim_FmaMath
#include "legacy/math/X87Fma.h"
#endif

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

// GUARDED(sim-parity): all of this file:
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/rounding.md#x87-in-software

// The 64-bit targets' msvc8_x87_* routines: legacy/math/X87Routines.h.

#if SCFA_ARCH_64BIT
static_assert(
  noexcept(msvc8_x87_acos(0.0)) && noexcept(msvc8_x87_asin(0.0)) && noexcept(msvc8_x87_pow(0.0, 0.0)),
  "X87Routines.h: without noexcept each noexcept caller pays a stack frame and a landing pad "
  "(docs/development/X87_MATH.md, Compiler settings)"
);
#endif

namespace fa
{
  namespace
  {
#if SCFA_ARCH_X86
    [[nodiscard]] unsigned int CurrentControlWord() noexcept
    {
      unsigned short hardwareControlWord;
      SCFA_X87("fnstcw %[hardwareControlWord]\n", ([hardwareControlWord] "=m"(hardwareControlWord)));
      return hardwareControlWord;
    }
#endif

#if SCFA_X87_KERNELS // sim_FmaMath
    /**
     * Whether the routines of X87Fma.h are taken: the switch and the processor's answer, in one compare.
     */
    [[nodiscard]] bool FmaMathOn() noexcept
    {
      static_assert(sizeof(FmaMath) == sizeof(std::uint16_t));
      std::uint16_t both;
      std::memcpy(&both, &gFmaMath, sizeof(both));
      return both == 0x0101u;
    }
#endif

    /**
     * Added in our engine implementation (dedicated-server plan WPL.11): the NaN a domain error gives.
     */
    [[nodiscard]] double DomainErrorNaN() noexcept
    {
      return platform::kInvalidResult;
    }

    /**
     * Rounds the exact product `a * b` to float once, for operands whose product needs more than double's 53 bits (a
     * 31-bit integer times a float).
     */
    [[nodiscard]] float RoundExactProductToFloat(
      const double a,
      const double b
    ) noexcept
    {
      const double product = a * b;
      const double residual = std::fma(a, b, -platform::Product(product));

      float rounded = static_cast<float>(product);
      if (residual != 0.0 && static_cast<double>(rounded) != product) {
        // Rounding `product` to float matches rounding the exact value unless
        // `product` sits exactly halfway between two floats; there the
        // residual, not round-half-even, picks the side.
        const float other = std::nextafter(rounded, product > static_cast<double>(rounded) ? HUGE_VALF : -HUGE_VALF);
        const double midpoint = (static_cast<double>(rounded) + static_cast<double>(other)) * 0.5;
        if (product == midpoint && ((residual > 0.0) == (other > rounded))) {
          rounded = other;
        }
      }
      return rounded;
    }

    /**
     * An x87 `fmul` under _PC_24 followed by `fstp dword`: the exact product rounds to a 24-bit mantissa with the
     * extended exponent range, then the store rounds once more if that lands below FLT_MIN.
     */
    [[nodiscard]] float RoundProductX87(
      const double a,
      const double b
    ) noexcept
    {
      const double product = a * b;
      if (product != 0.0 && platform::Abs(product) < 0x1p-126) {
        // Scaling by 2^172 (exact) moves every such product (>= 2^-298) into
        // float's normal range, where float rounding is the 24-bit rounding.
        const float mantissa = RoundExactProductToFloat(a * 0x1p172, b);
        return static_cast<float>(static_cast<double>(mantissa) * 0x1p-172);
      }
      return RoundExactProductToFloat(a, b);
    }
  } // namespace

  bool gSseIntRounding = true;
  bool gKnownMathAnswers = true;

#if SCFA_X87_KERNELS // sim_FmaMath
  FmaMath gFmaMath = {.wanted = true, .usable = x87::fma::Usable()};
#else
  FmaMath gFmaMath = {.wanted = true, .usable = false};
#endif

#if !SCFA_ARCH_ARM64 // X87Math.h holds the ARM64 conversions
  namespace
  {
    /**
     * `fistp` under the x87 default rounding (nearest even): on the unit, or on its software.
     */
    [[nodiscard]] std::int32_t RoundOnX87(
      const float value
    ) noexcept
    {
#if SCFA_ARCH_X86
      std::int32_t result;
      SCFA_X87(
        "flds %[value]\n"
        "fistpl %[result]\n",
        ([result] "=m"(result)),
        [value] "m"(value)
      );
      return result;
#elif SCFA_SOFT_X87
      return x87::RoundToInt(value);
#else
      return msvc8_x87_round_to_int(value);
#endif
    }

    /**
     * The nearest whole number, less one below it; a NaN borrows too, its compare being unordered.
     */
    [[nodiscard]] std::int32_t FloorOnX87(
      const float value
    ) noexcept
    {
      const float nearest = std::nearbyint(value);
      const auto whole = static_cast<std::uint32_t>(RoundOnX87(nearest));
      const std::uint32_t borrow = (value < nearest || std::isunordered(value, nearest)) ? 1u : 0u;
      return static_cast<std::int32_t>(whole - borrow);
    }

    [[nodiscard]] std::int32_t CeilOnX87(
      const float value
    ) noexcept
    {
      const float nearest = std::nearbyint(value);
      const auto whole = static_cast<std::uint32_t>(RoundOnX87(nearest));
      const std::uint32_t carry = value > nearest ? 1u : 0u;
      return static_cast<std::int32_t>(whole + carry);
    }
  } // namespace

#if SCFA_ARCH_X86 || SCFA_ARCH_X64 // sim_SseIntRounding: X87Math.h converts with SSE, these are what 0 selects
  std::int32_t detail::RoundToIntOnX87(
    const float value
  ) noexcept
  {
    return RoundOnX87(value);
  }

  std::int32_t detail::FloorToIntOnX87(
    const float value
  ) noexcept
  {
    return FloorOnX87(value);
  }

  std::int32_t detail::CeilToIntOnX87(
    const float value
  ) noexcept
  {
    return CeilOnX87(value);
  }
#else
#if !SCFA_SOFT_X87
  std::int32_t RoundToInt(
    const float value
  ) noexcept
  {
    return RoundOnX87(value);
  }
#endif

  std::int32_t FloorToIntX87(
    const float value
  ) noexcept
  {
    return FloorOnX87(value);
  }

  std::int32_t CeilToIntX87(
    const float value
  ) noexcept
  {
    return CeilOnX87(value);
  }
#endif
#endif

#if !SCFA_SOFT_X87 // X87MathSoft.h has the software ones, visible to their callers
  void ScaleVectorByMaxLengthX87(
    float& x,
    float& y,
    float& z,
    const float maxLength
  ) noexcept
  {
    const float lengthSq = (x * x) + (y * y) + (z * z);
    if ((maxLength * maxLength) >= lengthSq) {
      return;
    }
    float* const px = &x;
    float* const py = &y;
    float* const pz = &z;
#if SCFA_ARCH_X86
    SCFA_X87(
      "flds %[lengthSq]\n"
      "fsqrt\n"
      "fdivrs %[maxLength]\n"
      "flds (%[px])\n"
      "fmul %%st(1), %%st\n"
      "fstps (%[px])\n"
      "flds (%[py])\n"
      "fmul %%st(1), %%st\n"
      "fstps (%[py])\n"
      "fmuls (%[pz])\n"
      "fstps (%[pz])\n",
      // `fmul; fstp` consumes the scale itself. A trailing `fstp st(0)` here
      // popped an empty stack - a masked invalid (stack underflow) that left
      // x87 TOP rotated by one (difffuzz).
      (),
      [px] "r"(px),
      [py] "r"(py),
      [pz] "r"(pz),
      [lengthSq] "m"(lengthSq),
      [maxLength] "m"(maxLength)
    );
#else
    // The x64 routine runs the same block under the simulation's PC24 and
    // starts from this same float `lengthSq`.
    msvc8_x87_scale_vector_max_length(px, py, pz, maxLength, lengthSq);
#endif
  }

  void ScaleVectorToLengthX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float lengthSq,
    const float targetLength
  ) noexcept
  {
#if SCFA_ARCH_X86
    // Fld lenSq; fsqrt; fdivr length; x*scale, scale*y, scale*z, one float
    // store each.
    SCFA_X87(
      "flds %[lengthSq]\n"
      "fsqrt\n"
      "fdivrs %[targetLength]\n"
      "flds (%[sourceLanes])\n"
      "fmul %%st(1), %%st\n"
      "fstps (%[destLanes])\n"
      "fld %%st\n"
      "fmuls 4(%[sourceLanes])\n"
      "fstps 4(%[destLanes])\n"
      "fmuls 8(%[sourceLanes])\n"
      "fstps 8(%[destLanes])\n",
      (),
      [destLanes] "r"(destLanes),
      [sourceLanes] "r"(sourceLanes),
      [lengthSq] "m"(lengthSq),
      [targetLength] "m"(targetLength)
    );
#else
    msvc8_x87_scale_vector_to_length(destLanes, sourceLanes, lengthSq, targetLength);
#endif
  }

  void ScaleVectorX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float scale
  ) noexcept
  {
#if SCFA_ARCH_X86
    SCFA_X87(
      "flds %[scale]\n"
      "flds (%[sourceLanes])\n"
      "fmul %%st(1), %%st\n"
      "fstps (%[destLanes])\n"
      "flds 4(%[sourceLanes])\n"
      "fmul %%st(1), %%st\n"
      "fstps 4(%[destLanes])\n"
      "fmuls 8(%[sourceLanes])\n"
      "fstps 8(%[destLanes])\n",
      (),
      [destLanes] "r"(destLanes),
      [sourceLanes] "r"(sourceLanes),
      [scale] "m"(scale)
    );
#else
    msvc8_x87_scale_vector(destLanes, sourceLanes, scale);
#endif
  }

  float BoxRadiusOnAxisX87(
    const float* const boxLanes,
    const float* const axisLanes
  ) noexcept
  {
#if SCFA_ARCH_X86
    float radius;
    SCFA_X87(
      "flds 40(%[boxLanes])\n"
      "flds 4(%[axisLanes])\n"
      "fmul %%st, %%st(1)\n"
      "flds 44(%[boxLanes])\n"
      "flds 8(%[axisLanes])\n"
      "fmul %%st, %%st(1)\n"
      "fxch %%st(3)\n"
      "faddp %%st, %%st(1)\n"
      "flds 36(%[boxLanes])\n"
      "flds (%[axisLanes])\n"
      "fmul %%st, %%st(1)\n"
      "fxch %%st(2)\n"
      "faddp %%st, %%st(1)\n"
      "fabs\n"
      "fmuls 56(%[boxLanes])\n"
      "flds 28(%[boxLanes])\n"
      "fmul %%st(3), %%st\n"
      "flds 32(%[boxLanes])\n"
      "fmul %%st(5), %%st\n"
      "faddp %%st, %%st(1)\n"
      "flds 24(%[boxLanes])\n"
      "fmul %%st(3), %%st\n"
      "faddp %%st, %%st(1)\n"
      "fabs\n"
      "fmuls 52(%[boxLanes])\n"
      "faddp %%st, %%st(1)\n"
      "flds 16(%[boxLanes])\n"
      "fmulp %%st, %%st(3)\n"
      "flds 20(%[boxLanes])\n"
      "fmulp %%st, %%st(4)\n"
      "fxch %%st(2)\n"
      "faddp %%st, %%st(3)\n"
      "fmuls 12(%[boxLanes])\n"
      "faddp %%st, %%st(2)\n"
      "fxch %%st(1)\n"
      "fabs\n"
      "fmuls 48(%[boxLanes])\n"
      "faddp %%st, %%st(1)\n"
      "fstps %[radius]\n",
      ([radius] "=m"(radius)),
      [boxLanes] "r"(boxLanes),
      [axisLanes] "r"(axisLanes)
    );
    return radius;
#else
    return msvc8_x87_box_radius_on_axis(boxLanes, axisLanes);
#endif
  }
#endif

#if SCFA_X87_KERNELS // sim_SseBoxRadius
  bool gSseBoxRadius = true;

  AxisLanes detail::BoxRadiiOnX87(
    const float* const boxLanes,
    const AxisLanes axesX,
    const AxisLanes axesY,
    const AxisLanes axesZ
  ) noexcept
  {
    AxisLanes radii;
    for (int lane = 0; lane < 4; ++lane) {
      const float axis[3] = {axesX[lane], axesY[lane], axesZ[lane]};
      radii[lane] = BoxRadiusOnAxisX87(boxLanes, axis);
    }
    return radii;
  }
#endif

#if SCFA_SOFT_X87 // X87MathSoft.h asks the software for most of them first
  double FmodOfCrt(
#else
  double fmod(
#endif
    const double x,
    const double y
  ) noexcept
  {
    // _CIfmod answers a zero dividend with +0; the host CRT returns the
    // dividend's -0.
    if (x == 0.0 && y != 0.0 && std::isfinite(y)) {
      return 0.0;
    }
    // sim_KnownMathAnswers: most angles of a game are in range already. The dividend is the remainder, and nothing is
    // divided.
    if (gKnownMathAnswers && platform::Abs(x) < platform::Abs(y)) {
      return x;
    }
#if SCFA_X87_KERNELS // sim_FmaMath
    // A remainder is exact, so one fused operation gives the C library's bits. It leaves out the operands below.
    if (double remainder; FmaMathOn() && x87::fma::SmallRemainder(x, y, remainder)) [[likely]] {
      return remainder;
    }
#endif
    // Added in our engine implementation (plan WPL.11): the domain errors as the Windows
    // x64 CRT answers them (probed: an infinite dividend gives the quiet NaN with its sign,
    // a zero divisor the positive one); glibc gives the negative NaN for both. NaN operands
    // stay with the CRT, which passes them through alike on both platforms. x86 keeps its
    // CRT's answer (the negative indefinite for both,
    // tests/sim_math/known_windows-x86.txt).
#if !SCFA_ARCH_X86
    if (!std::isnan(x) && !std::isnan(y)) {
      if (std::isinf(x)) {
        return platform::NanFromPc(std::bit_cast<double>(x < 0.0 ? 0xFFF8000000000000ull : 0x7FF8000000000000ull));
      }
      if (y == 0.0) {
        return platform::NanFromPc(std::bit_cast<double>(0x7FF8000000000000ull));
      }
    }
#endif
    return std::fmod(x, y);
  }

  double frexp(
    const double x,
    int* const exponent
  ) noexcept
  {
    if (!std::isfinite(x)) {
      *exponent = -1;
      return std::isnan(x) ? x : platform::kInvalidResult;
    }
    if (x == 0.0) {
      *exponent = 0;
      return 0.0;
    }
    return std::frexp(x, exponent);
  }

#if !SCFA_SOFT_X87 // X87MathSoft.h has the software one, visible to its callers
  float MultiplyX87(
    const float a,
    const float b
  ) noexcept
  {
    return RoundProductX87(static_cast<double>(a), static_cast<double>(b));
  }
#endif

  float MultiplyIntegerX87(
    const std::int32_t integer,
    const float factor
  ) noexcept
  {
    return RoundProductX87(static_cast<double>(integer), static_cast<double>(factor));
  }

  double HalfSumX87(
    const float a,
    const float b
  ) noexcept
  {
    // `fadd` rounds the sum to a 24-bit mantissa without the float exponent
    // limits, and `fmul 0.5` is exact. A sum below 2^-125 is a multiple of
    // 2^-149 that fits 24 bits, so it is already exact; anything larger rounds
    // like a float once scaled into range (|sum| <= 2 * FLT_MAX).
    const double half = (static_cast<double>(a) + static_cast<double>(b)) * 0.5;
    if (platform::Abs(half) < 0x1p-126) {
      return half;
    }
    return static_cast<double>(static_cast<float>(half));
  }

  float HalfAbsDifferenceX87(
    const float minuend,
    const float subtrahend
  ) noexcept
  {
    return static_cast<float>(platform::Abs(static_cast<double>(minuend) - static_cast<double>(subtrahend)) * 0.5);
  }

#if !SCFA_SOFT_X87 // X87MathSoft.h has the software ones, visible to their callers
  void ScaleVectorToLengthOfX87(
    float* const destLanes,
    const float* const sourceLanes,
    const float* const targetLanes,
    const float sourceLengthSq
  ) noexcept
  {
#if SCFA_ARCH_X86
    // ((tx*tx + ty*ty) + tz*tz) / srcLenSq, fsqrt, then sx*scale, scale*sy,
    // scale*sz with one float store each.
    SCFA_X87(
      "flds (%[targetLanes])\n"
      "fmul %%st, %%st\n"
      "flds 4(%[targetLanes])\n"
      "fmul %%st, %%st\n"
      "faddp %%st, %%st(1)\n"
      "flds 8(%[targetLanes])\n"
      "fmul %%st, %%st\n"
      "faddp %%st, %%st(1)\n"
      "fdivs %[sourceLengthSq]\n"
      "fsqrt\n"
      "flds (%[sourceLanes])\n"
      "fmul %%st(1), %%st\n"
      "fstps (%[destLanes])\n"
      "fld %%st\n"
      "fmuls 4(%[sourceLanes])\n"
      "fstps 4(%[destLanes])\n"
      "fmuls 8(%[sourceLanes])\n"
      "fstps 8(%[destLanes])\n",
      (),
      [destLanes] "r"(destLanes),
      [sourceLanes] "r"(sourceLanes),
      [targetLanes] "r"(targetLanes),
      [sourceLengthSq] "m"(sourceLengthSq)
    );
#else
    msvc8_x87_scale_vector_to_length_of(destLanes, sourceLanes, targetLanes, sourceLengthSq);
#endif
  }

  float BilinearHeight(
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fracX,
    const float fracZ
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    // Keep both rows on the x87 stack; arithmetic follows the active precision
    // control, which the original simulation thread sets to 24 bits.
    SCFA_X87(
      "flds %[h01]\n"
      "flds %[h00]\n"
      "fsubr %%st, %%st(1)\n"
      "flds %[fracZ]\n"
      "fmul %%st, %%st(2)\n"
      "fxch %%st(2)\n"
      "faddp %%st, %%st(1)\n"
      "flds %[h11]\n"
      "flds %[h10]\n"
      "fsubr %%st, %%st(1)\n"
      "fxch %%st(1)\n"
      "fmulp %%st, %%st(3)\n"
      "faddp %%st, %%st(2)\n"
      "fsubr %%st, %%st(1)\n"
      "fxch %%st(1)\n"
      "fmuls %[fracX]\n"
      "faddp %%st, %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [h01] "m"(h01),
      [h00] "m"(h00),
      [fracZ] "m"(fracZ),
      [h11] "m"(h11),
      [h10] "m"(h10),
      [fracX] "m"(fracX)
    );
    return result;
#else
    return msvc8_x87_bilinear_height(h00, h01, h10, h11, fracX, fracZ);
#endif
  }

  float SubtractBilinearHeight(
    const float top,
    const float h00,
    const float h01,
    const float h10,
    const float h11,
    const float fracX,
    const float fracZ
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[h01]\n"
      "flds %[h00]\n"
      "fsubr %%st, %%st(1)\n"
      "flds %[fracZ]\n"
      "fmul %%st, %%st(2)\n"
      "fxch %%st(2)\n"
      "faddp %%st, %%st(1)\n"
      "flds %[h11]\n"
      "flds %[h10]\n"
      "fsubr %%st, %%st(1)\n"
      "fxch %%st(1)\n"
      "fmulp %%st, %%st(3)\n"
      "faddp %%st, %%st(2)\n"
      "fsubr %%st, %%st(1)\n"
      "fxch %%st(1)\n"
      "fmuls %[fracX]\n"
      "faddp %%st, %%st(1)\n"
      "fsubrs %[top]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [h01] "m"(h01),
      [h00] "m"(h00),
      [fracZ] "m"(fracZ),
      [h11] "m"(h11),
      [h10] "m"(h10),
      [fracX] "m"(fracX),
      [top] "m"(top)
    );
    return result;
#else
    return msvc8_x87_subtract_bilinear_height(top, h00, h01, h10, h11, fracX, fracZ);
#endif
  }
#endif

  float MulTwisterWord(
    const float factor,
    const std::uint32_t word
  ) noexcept
  {
    const double wordValue =
      word < 0x80000000u ? static_cast<double>(word) : static_cast<double>(static_cast<float>(word));
    // The product rounded to double and then to float is rounded once unless the double lies on the midpoint
    // of two floats, or the float is denormal and has its midpoints elsewhere.
    constexpr std::uint64_t kDroppedBits = (std::uint64_t{1} << 29) - 1;
    const double product = static_cast<double>(factor) * wordValue;
    if (
      (std::bit_cast<std::uint64_t>(product) & kDroppedBits) != std::uint64_t{1} << 28 &&
      platform::Abs(product) >= 0x1p-126
    ) [[likely]] {
      return static_cast<float>(product);
    }
    return RoundExactProductToFloat(static_cast<double>(factor), wordValue);
  }

#if !SCFA_SOFT_X87 // X87MathSoft.h has the software ones, visible to their callers
  float TwisterWordInRange(
    const float lower,
    const float upper,
    const std::uint32_t twisterWord
  ) noexcept
  {
#if SCFA_ARCH_X86
    // `fild` the word as signed and add 2^32 back when it loaded negative, then
    // range, product, 2^-32 and the sum on the stack.
    constexpr float kTwoTo32 = 4294967296.0f;
    constexpr float kInvTwoTo32 = 2.3283064365386962890625e-10f;
    const float twoTo32 = kTwoTo32;
    const float invTwoTo32 = kInvTwoTo32;
    float result;
    SCFA_X87(
      "fildl %[twisterWord]\n"
      "cmpl $0, %[twisterWord]\n"
      "jge 1f\n"
      "fadds %[twoTo32]\n"
      "1:\n"
      "flds %[upper]\n"
      "flds %[lower]\n"
      "fsubr %%st, %%st(1)\n"
      "fxch %%st(2)\n"
      "fmulp %%st, %%st(1)\n"
      "fmuls %[invTwoTo32]\n"
      "faddp %%st, %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [twisterWord] "m"(twisterWord),
      [twoTo32] "m"(twoTo32),
      [upper] "m"(upper),
      [lower] "m"(lower),
      [invTwoTo32] "m"(invTwoTo32)
    );
    return result;
#else
    return msvc8_x87_twister_word_in_range(lower, upper, twisterWord);
#endif
  }

  float sinf(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fsin\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::Sinf(x) : msvc8_x87_sinf(x);
#else
    return msvc8_x87_sinf(x);
#endif
  }

  float cosf(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fcos\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::Cosf(x) : msvc8_x87_cosf(x);
#else
    return msvc8_x87_cosf(x);
#endif
  }

  SineCosine SinCosX87(
    const float x
  ) noexcept
  {
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      const auto both = x87::fma::SinCosf(x); // the angle is reduced once for both
      return {both.sine, both.cosine};
    }
#endif
    return {sinf(x), cosf(x)};
  }

  float tanf(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fptan\n"     // pushes tan(x), then 1.0
      "fstp %%st\n" // drop the 1.0
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::Tanf(x) : msvc8_x87_tanf(x);
#else
    return msvc8_x87_tanf(x);
#endif
  }

  float atan2f(
    const float y,
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[y]\n"
      "flds %[x]\n"
      "fpatan\n" // atan(st1 / st0) with the quadrant of (x, y)
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [y] "m"(y),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::Atan2f(y, x) : msvc8_x87_atan2f(y, x);
#else
    return msvc8_x87_atan2f(y, x);
#endif
  }

  float atanf(
    const float x
  ) noexcept
  {
    return atan2f(x, 1.0f);
  }

  float Atan2Difference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX
  ) noexcept
  {
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::Atan2Difference(firstY, firstX, secondY, secondX);
    }
#endif
    // sim_KnownMathAnswers: without a second direction its angle is its y's zero, which leaves the first angle as it
    // is stored, or the difference of two zeros. A NaN among the first operands stays with the unit.
    if (gKnownMathAnswers && x87::known::AngleIsItsZero(secondY, secondX)) {
      if (const float first = atan2f(firstY, firstX); first == first) [[likely]] {
        return first - secondY;
      }
    }
#if SCFA_ARCH_X86
    const float firstAngle = atan2f(firstY, firstX);
    float result;
    // The original float atan2 returns an unspilled x87 result. Round only
    // the first angle before subtracting the second (CalcWingedOrientation).
    SCFA_X87(
      "flds %[secondY]\n"
      "flds %[secondX]\n"
      "fpatan\n"
      "fsubrs %[firstAngle]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [secondY] "m"(secondY),
      [secondX] "m"(secondX),
      [firstAngle] "m"(firstAngle)
    );
    return result;
#else
    return msvc8_x87_atan2_difference(firstY, firstX, secondY, secondX);
#endif
  }

  float Atan2Plus(
    const float y,
    const float x,
    const float addend
  ) noexcept
  {
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::Atan2Plus(y, x, addend);
    }
#endif
    // sim_KnownMathAnswers: straight ahead the angle is y's zero, and the sum the addend's own bits or the sum of two
    // zeros.
    if (gKnownMathAnswers && x87::known::AngleIsItsZero(y, x) && x87::known::IsFinite(addend)) {
      return y + addend;
    }
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[y]\n"
      "flds %[x]\n"
      "fpatan\n"
      "fadds %[addend]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [y] "m"(y),
      [x] "m"(x),
      [addend] "m"(addend)
    );
    return result;
#else
    return msvc8_x87_atan2_plus(y, x, addend);
#endif
  }

  float SinTimesCos(
    const float sinArg,
    const float cosArg
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    // Simulation thread runs with 24-bit precision control; fsin/fcos ignore
    // it, so only the fmul rounds.
    SCFA_X87(
      "flds %[cosArg]\n"
      "fcos\n"
      "flds %[sinArg]\n"
      "fsin\n"
      "fmulp %%st, %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [cosArg] "m"(cosArg),
      [sinArg] "m"(sinArg)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::SinTimesCos(sinArg, cosArg) : msvc8_x87_sin_times_cos(sinArg, cosArg);
#else
    return msvc8_x87_sin_times_cos(sinArg, cosArg);
#endif
  }

  float SinOfProductTimes(
    const float a,
    const float b,
    const float factor
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[a]\n"
      "fmuls %[b]\n"
      "fsin\n"
      "fmuls %[factor]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [a] "m"(a),
      [b] "m"(b),
      [factor] "m"(factor)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::SinOfProductTimes(a, b, factor) : msvc8_x87_sin_of_product_times(a, b, factor);
#else
    return msvc8_x87_sin_of_product_times(a, b, factor);
#endif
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
#if SCFA_ARCH_X86
    SCFA_X87(
      "flds %[angle]\n"
      "fld %%st\n"
      "fsin\n"
      "fld1\n"
      "fdivp %%st, %%st(1)\n" // inv, a
      "fld %%st(1)\n"
      "fmuls %[oneMinusT]\n"
      "fsin\n"
      "fmul %%st(1), %%st\n" // w1, inv, a
      "flds %[t]\n"
      "fmulp %%st, %%st(3)\n" // w1, inv, a*t
      "fxch %%st(2)\n"
      "fsin\n"
      "fmulp %%st, %%st(1)\n" // w2, w1
      "flds (%[q1Lanes])\n"
      "fmul %%st(2), %%st\n"
      "flds (%[rhsLanes])\n"
      "fmul %%st(2), %%st\n"
      "faddp %%st, %%st(1)\n"
      "fstps (%[outLanes])\n"
      "flds 4(%[q1Lanes])\n"
      "fmul %%st(2), %%st\n"
      "flds 4(%[rhsLanes])\n"
      "fmul %%st(2), %%st\n"
      "faddp %%st, %%st(1)\n"
      "fstps 4(%[outLanes])\n"
      "flds 8(%[q1Lanes])\n"
      "fmul %%st(2), %%st\n"
      "flds 8(%[rhsLanes])\n"
      "fmul %%st(2), %%st\n"
      "faddp %%st, %%st(1)\n"
      "fstps 8(%[outLanes])\n"
      "flds 12(%[q1Lanes])\n"
      "fmulp %%st, %%st(2)\n" // w2, q1z*w1
      "fmuls 12(%[rhsLanes])\n"
      "faddp %%st, %%st(1)\n"
      "fstps 12(%[outLanes])\n",
      (),
      [outLanes] "r"(outLanes),
      [q1Lanes] "r"(q1Lanes),
      [rhsLanes] "r"(rhsLanes),
      [angle] "m"(angle),
      [oneMinusT] "m"(oneMinusT),
      [t] "m"(t)
    );
#else
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      x87::fma::SlerpSphericalBlend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
      return;
    }
#endif
    msvc8_x87_slerp_spherical_blend(outLanes, q1Lanes, rhsLanes, angle, oneMinusT, t);
#endif
  }

  float IntrinsicExp(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fldl2e\n"
      "fmulp %%st, %%st(1)\n"
      "fld %%st\n"
      "frndint\n"
      "fxch %%st(1)\n"
      "fsub %%st(1), %%st\n"
      "f2xm1\n"
      "fld1\n"
      "faddp %%st, %%st(1)\n"
      "fscale\n"
      "fstp %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::IntrinsicExp(x) : msvc8_x87_intrinsic_exp(x);
#else
    return msvc8_x87_intrinsic_exp(x);
#endif
  }

  float IntrinsicLn(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fldln2\n"
      "fxch %%st(1)\n"
      "fyl2x\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::IntrinsicLn(x) : msvc8_x87_intrinsic_ln(x);
#else
    return msvc8_x87_intrinsic_ln(x);
#endif
  }

  float IntrinsicLog10(
    const float x
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fldlg2\n"
      "fxch %%st(1)\n"
      "fyl2x\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::IntrinsicLog10(x) : msvc8_x87_intrinsic_log10(x);
#else
    return msvc8_x87_intrinsic_log10(x);
#endif
  }

  float IntrinsicLnQuotient(
    const float x,
    const double base
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fldln2\n"
      "fxch %%st(1)\n"
      "fyl2x\n"
      "fldl %[base]\n"
      "fldln2\n"
      "fxch %%st(1)\n"
      "fyl2x\n"
      "fdivrp %%st, %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x),
      [base] "m"(base)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::IntrinsicLnQuotient(x, base) : msvc8_x87_intrinsic_ln_quotient(x, base);
#else
    return msvc8_x87_intrinsic_ln_quotient(x, base);
#endif
  }

  float ScaledLnQuotient(
    const float numerator,
    const float denominator,
    const float scale
  ) noexcept
  {
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::ScaledLnQuotient(numerator, denominator, scale);
    }
#endif
    // sim_KnownMathAnswers: equal operands have the quotient 1, whose logarithm fyl2x gives as +0, and the product is
    // a zero with the scale's sign.
    if (gKnownMathAnswers && x87::known::LogarithmIsZero(numerator, denominator, scale)) {
      return platform::CopySign(0.0f, scale);
    }
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[numerator]\n"
      "fdivs %[denominator]\n"
      "fldln2\n"
      "fxch %%st(1)\n"
      "fyl2x\n"
      "fmuls %[scale]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [numerator] "m"(numerator),
      [denominator] "m"(denominator),
      [scale] "m"(scale)
    );
    return result;
#else
    return msvc8_x87_scaled_ln_quotient(numerator, denominator, scale);
#endif
  }

  float CosTimesCos(
    const float firstArg,
    const float secondArg
  ) noexcept
  {
#if SCFA_ARCH_X86
    float result;
    SCFA_X87(
      "flds %[secondArg]\n"
      "fcos\n"
      "flds %[firstArg]\n"
      "fcos\n"
      "fmulp %%st, %%st(1)\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [secondArg] "m"(secondArg),
      [firstArg] "m"(firstArg)
    );
    return result;
#elif SCFA_X87_KERNELS // sim_FmaMath
    return FmaMathOn() ? x87::fma::CosTimesCos(firstArg, secondArg) : msvc8_x87_cos_times_cos(firstArg, secondArg);
#else
    return msvc8_x87_cos_times_cos(firstArg, secondArg);
#endif
  }
#endif

  float asinf(
    const float x
  ) noexcept
  {
    // Added in our engine implementation (plan WPL.11): the domain errors' NaN as on Windows
    // x64 (DomainErrorNaN); in the domain a double asin, not the host's.
    if (!std::isnan(x) && !(x >= -1.0f && x <= 1.0f)) {
      return static_cast<float>(DomainErrorNaN());
    }
    return static_cast<float>(libm::asin(static_cast<double>(x)));
  }

  float acosf(
    const float x
  ) noexcept
  {
#if SCFA_SOFT_X87
    if (x >= -1.0f && x <= 1.0f) {
      return msvc8_x87_acosf(x);
    }
#elif SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn() && x >= -1.0f && x <= 1.0f) {
      return x87::fma::Acosf(x);
    }
#endif
    return static_cast<float>(acos(static_cast<double>(x)));
  }

  float AsinfX87(
    const float x
  ) noexcept
  {
#if SCFA_SOFT_X87
    if (x >= -1.0f && x <= 1.0f) {
      return msvc8_x87_asinf(x);
    }
#elif SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn() && x >= -1.0f && x <= 1.0f) {
      return x87::fma::Asinf(x);
    }
#endif
    return static_cast<float>(asin(static_cast<double>(x)));
  }

  double acos(
    const double x
  ) noexcept
  {
    // Added in our engine implementation (plan WPL.11): |x| > 1 and the infinities are a domain
    // error, and a NaN comes back quieted as the Windows CRT returns it (macOS's libm returns a
    // NaN of its own).
    if (std::isnan(x)) {
      return x + x;
    }
    if (!(x >= -1.0 && x <= 1.0)) {
      return DomainErrorNaN();
    }

#if SCFA_ARCH_X86
    double result;
    // Original CRT valid-domain lane: (1+x)*(1-x), sqrt, then atan2.
    // Each arithmetic instruction uses the caller's x87 precision control.
    SCFA_X87(
      "fldl %[x]\n"
      "fld1\n"
      "fadd %%st(1), %%st\n"
      "fld1\n"
      "fsub %%st(2), %%st\n"
      "fmulp %%st, %%st(1)\n"
      "fsqrt\n"
      "fxch %%st(1)\n"
      "fpatan\n"
      "fstpl %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
#else
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::Acos(x);
    }
#endif
    return msvc8_x87_acos(x);
#endif
  }

  // Never inlined: the host's function, which passes a NaN through, is called from one place, whatever a compiler
  // inlines into the float form. tests/linux/libm_allowlist.txt names that place.
  [[gnu::noinline]] double asin(
    const double x
  ) noexcept
  {
    // Added in our engine implementation (plan WPL.11): beyond |x| = 1, infinities too, the
    // C runtime's domain error, spelled out (DomainErrorNaN). A NaN passes through the CRT.
    if (std::isnan(x)) {
      return std::asin(x);
    }
    if (!(x >= -1.0 && x <= 1.0)) {
      return DomainErrorNaN();
    }

#if SCFA_ARCH_X86
    double result;
    const unsigned int controlWord = CurrentControlWord();
    // The body runs with (caller CW & precision) | 0x7F.
    const unsigned short bodyControlWord = static_cast<unsigned short>((controlWord & 0x300u) | 0x7Fu);
    const unsigned short savedControlWord = static_cast<unsigned short>(controlWord);
    // (1 + x) * (1 - x), fsqrt, fpatan. |x| == 1 loads pi/2 instead, which
    // fpatan(+-1, 0) also gives. The result leaves through the qword spill (the
    // game's sticky inexact flag always takes it), hence the double store.
    SCFA_X87(
      "fldcw %[bodyControlWord]\n"
      "fldl %[x]\n"
      "fld1\n"
      "fadd %%st(1), %%st\n"
      "fld1\n"
      "fsub %%st(2), %%st\n"
      "fmulp %%st, %%st(1)\n"
      "fsqrt\n"
      "fpatan\n"
      "fstpl %[result]\n"
      "fldcw %[savedControlWord]\n",
      ([result] "=&m"(result)),
      [bodyControlWord] "m"(bodyControlWord),
      [x] "m"(x),
      [savedControlWord] "m"(savedControlWord)
    );
    return result;
#else
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::Asin(x);
    }
#endif
    return msvc8_x87_asin(x);
#endif
  }

  static double PowPositiveBase(double x, double y) noexcept;

  double pow(
    const double x,
    const double y
  ) noexcept
  {
    // Zero, infinite and NaN operands are left to the host CRT. A negative base with a
    // fractional exponent is the CRT's domain error, spelled out (DomainErrorNaN).
    if (!std::isfinite(x) || !std::isfinite(y) || x == 0.0) {
      return std::pow(x, y);
    }
    if (x < 0.0) {
      // Classify the exponent (then whether y * 0.5 is too), run the positive
      // lane on -x and negate for odd y.
      if (y != std::floor(y)) {
        return DomainErrorNaN(); // Added in our engine implementation (plan WPL.11), the CRT's domain error
      }
      const bool oddExponent = (y * 0.5) != std::floor(y * 0.5);
      const double magnitude = PowPositiveBase(-x, y);
      return oddExponent ? -magnitude : magnitude;
    }
    return PowPositiveBase(x, y);
  }

  static double PowPositiveBase(
    const double x,
    const double y
  ) noexcept
  {
#if SCFA_ARCH_X86
    double result;
    const unsigned int controlWord = CurrentControlWord();
    // The body runs with (caller CW & precision) | 0x7F.
    const unsigned short bodyControlWord = static_cast<unsigned short>((controlWord & 0x300u) | 0x7Fu);
    const unsigned short savedControlWord = static_cast<unsigned short>(controlWord);
    SCFA_X87(
      "fldcw %[bodyControlWord]\n"
      "fldl %[y]\n"
      "fldl %[x]\n"
      "fyl2x\n"
      "fld %%st\n"
      "frndint\n"
      "fsub %%st, %%st(1)\n"
      "fxch %%st(1)\n"
      "fchs\n"
      "f2xm1\n"
      "fld1\n"
      "faddp %%st, %%st(1)\n"
      "fscale\n"
      "fstp %%st(1)\n"
      "fstpl %[result]\n"
      "fldcw %[savedControlWord]\n",
      ([result] "=&m"(result)),
      [bodyControlWord] "m"(bodyControlWord),
      [y] "m"(y),
      [x] "m"(x),
      [savedControlWord] "m"(savedControlWord)
    );
    return result;
#else
#if SCFA_X87_KERNELS // sim_FmaMath
    if (FmaMathOn()) [[likely]] {
      return x87::fma::Pow(x, y);
    }
#endif
    return msvc8_x87_pow(x, y);
#endif
  }

  // expf and logf: a double exp/log rounded once, as the x86 CRT's float overloads do; the
  // engine's (fa::libm, plan WPL.11), equal to the Windows x64 UCRT's for every float.
  float expf(
    const float x
  ) noexcept
  {
    return static_cast<float>(libm::exp(static_cast<double>(x)));
  }

  float logf(
    const float x
  ) noexcept
  {
    return static_cast<float>(libm::log(static_cast<double>(x)));
  }

#if !SCFA_SOFT_X87 // X87MathSoft.h has the software ones, visible to their callers
  float VectorLengthZYXX87(
    const float* const lanes
  ) noexcept
  {
#if SCFA_ARCH_X86
    // `length` is a MASM operator, so the result slot is `vectorLength`.
    float vectorLength;
    // Z*z, y*y, sum, x*x, sum, fsqrt, one store.
    SCFA_X87(
      "flds 8(%[lanes])\n"
      "fmul %%st, %%st\n"
      "flds 4(%[lanes])\n"
      "fmul %%st, %%st\n"
      "faddp %%st, %%st(1)\n"
      "flds (%[lanes])\n"
      "fmul %%st, %%st\n"
      "faddp %%st, %%st(1)\n"
      "fsqrt\n"
      "fstps %[vectorLength]\n",
      ([vectorLength] "=m"(vectorLength)),
      [lanes] "r"(lanes)
    );
    return vectorLength;
#else
    return msvc8_x87_vector_length_zyx(lanes);
#endif
  }
#endif
} // namespace fa
