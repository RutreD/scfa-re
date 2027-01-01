// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the x87 routines without a transcendental instruction, in software (legacy/math/X87Soft.h).
// This file chooses how each one runs: on the fast path where that settles the bits, else on the model of the x87 unit.
//
// Pure functions of their arguments: no state, and no use of the thread\'s floating-point mode beyond round-to-nearest,
// which the game never changes.
#include "legacy/math/X87Soft.h"

#include "legacy/math/X87Routines.h"
#include "legacy/math/x87/common/EngineNaN.h"
#include "legacy/math/x87/fast/ArithmeticAttempt.h"
#include "legacy/math/x87/fast/Round24.h"
#include "legacy/math/x87/model/Arithmetic.h"

#include <cstdint>

namespace fa::x87
{
  using namespace detail;

  // What a fast path leaves undecided, from the entry's own operands: see GUARDED(speed) in X87SoftTrig.cpp.
  namespace
  {
    [[gnu::cold, gnu::noinline]] void ScaleVectorMaxLengthRare(
      float* const x,
      float* const y,
      float* const z,
      const float maxLength,
      const float lengthSq
    ) noexcept
    {
      if (!fast::ScaleVectorMaxZeroLength(x, y, z, maxLength, lengthSq)) {
        exact::ScaleVectorMaxLength<platform::kNanSignDiffers>(x, y, z, maxLength, lengthSq);
      }
    }

    [[gnu::cold, gnu::noinline]] void ScaleVectorToLengthRare(
      float* const destLanes,
      const float* const sourceLanes,
      const float lengthSq,
      const float length
    ) noexcept
    {
      if (!fast::ScaleVectorToZeroLength(destLanes, sourceLanes, lengthSq, length)) {
        exact::ScaleVectorToLength<platform::kNanSignDiffers>(destLanes, sourceLanes, lengthSq, length);
      }
    }

    [[gnu::cold, gnu::noinline]] void ScaleVectorToLengthOfRare(
      float* const destLanes,
      const float* const sourceLanes,
      const float* const targetLanes,
      const float sourceLengthSq
    ) noexcept
    {
      if (!fast::ScaleVectorToZeroLengthOf(destLanes, sourceLanes, targetLanes, sourceLengthSq)) {
        exact::ScaleVectorToLengthOf<platform::kNanSignDiffers>(destLanes, sourceLanes, targetLanes, sourceLengthSq);
      }
    }
  } // namespace

  bool SmallRemainder(
    const double x,
    const double y,
    double& remainder
  ) noexcept
  {
    if constexpr (detail::kHardwareFma) {
      const double dividend = Abs(x);
      const double divisor = Abs(y);
      // It may round up to the next whole number, which leaves the remainder one divisor too small.
      const double whole = __builtin_elementwise_trunc(dividend / divisor);
      // No [[likely]]: Apple's compiler then takes the shared return for the rare path, and the whole function for
      // cold.
      if (whole < 0x1p53 && x != 0.0) {
        // A whole of zero must not multiply an infinite divisor, which leaves the dividend.
        const double rest = whole == 0.0 ? dividend : Fma(-whole, divisor, dividend);
        remainder = __builtin_copysign(rest < 0.0 ? rest + divisor : rest, x);
        return true;
      }
    }
    return false;
  }

  float Multiply(
    const float a,
    const float b
  ) noexcept
  {
    const double product = static_cast<double>(a) * static_cast<double>(b); // exact
    const auto stored = static_cast<float>(product);
    if (__builtin_fabsf(stored) > 0x1p-126f) [[likely]] {
      return stored;
    }
    // A zero needs no more. Below the normal floats the store rounds a second time, and the register has its own NaNs.
    return product == 0.0 ? stored : Exact<exact::Multiply>(a, b);
  }

  float TwisterWordInRange(
    const float lower,
    const float upper,
    const std::uint32_t word
  ) noexcept
  {
    float out;
    if (fast::TwisterWordInRange(lower, upper, word, out)) [[likely]] {
      return out;
    }
    return Exact<exact::TwisterWordInRange>(lower, upper, word);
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
    float out;
    if (fast::BilinearHeight(h00, h01, h10, h11, fracX, fracZ, out)) [[likely]] {
      return out;
    }
    return Exact<exact::BilinearHeight>(h00, h01, h10, h11, fracX, fracZ);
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
    float out;
    if (fast::SubtractBilinearHeight(top, h00, h01, h10, h11, fracX, fracZ, out)) [[likely]] {
      return out;
    }
    return Exact<exact::SubtractBilinearHeight>(top, h00, h01, h10, h11, fracX, fracZ);
  }

  void ScaleVectorMaxLength(
    float* const x,
    float* const y,
    float* const z,
    const float maxLength,
    const float lengthSq
  ) noexcept
  {
    if (!fast::ScaleVectorMaxLength(x, y, z, maxLength, lengthSq)) [[unlikely]] {
      ScaleVectorMaxLengthRare(x, y, z, maxLength, lengthSq);
    }
  }

  void ScaleVectorToLength(
    float* const destLanes,
    const float* const sourceLanes,
    const float lengthSq,
    const float length
  ) noexcept
  {
    if (!fast::ScaleVectorToLength(destLanes, sourceLanes, lengthSq, length)) [[unlikely]] {
      ScaleVectorToLengthRare(destLanes, sourceLanes, lengthSq, length);
    }
  }

  void ScaleVector(
    float* const destLanes,
    const float* const sourceLanes,
    const float scale
  ) noexcept
  {
    if (!fast::ScaleVector(destLanes, sourceLanes, scale)) [[unlikely]] {
      exact::ScaleVector<platform::kNanSignDiffers>(destLanes, sourceLanes, scale);
    }
  }

  float BoxRadiusOnAxis(
    const float* const boxLanes,
    const float* const axisLanes
  ) noexcept
  {
    return BoxRadiiOnAxes(boxLanes, axisLanes[0], axisLanes[1], axisLanes[2])[0];
  }

  namespace
  {
    [[nodiscard, gnu::cold, gnu::noinline]] FloatLanes RedoBoxRadii(
      const float* const boxLanes,
      const FloatLanes axesX,
      const FloatLanes axesY,
      const FloatLanes axesZ
    ) noexcept
    {
      FloatLanes radii;
      const fast::Mask decided = fast::BoxRadiiOnAxes<fast::BoxCheck::Products>(boxLanes, axesX, axesY, axesZ, radii);
      for (int lane = 0; lane < 4; ++lane) {
        if (decided[lane] == 0) {
          const float axis[3] = {axesX[lane], axesY[lane], axesZ[lane]};
          radii[lane] = Exact<exact::BoxRadiusOnAxis>(EngineLanes<15>{boxLanes}, EngineLanes<3>{axis});
        }
      }
      return radii;
    }
  } // namespace

  FloatLanes BoxRadiiOnAxes(
    const float* const boxLanes,
    const FloatLanes axesX,
    const FloatLanes axesY,
    const FloatLanes axesZ
  ) noexcept
  {
    FloatLanes radii;
    const fast::Mask decided = fast::BoxRadiiOnAxes<fast::BoxCheck::Operands>(boxLanes, axesX, axesY, axesZ, radii);
    if (__builtin_reduce_and(decided)) [[likely]] {
      return radii;
    }
    return RedoBoxRadii(boxLanes, axesX, axesY, axesZ);
  }

  void ScaleVectorToLengthOf(
    float* const destLanes,
    const float* const sourceLanes,
    const float* const targetLanes,
    const float sourceLengthSq
  ) noexcept
  {
    if (!fast::ScaleVectorToLengthOf(destLanes, sourceLanes, targetLanes, sourceLengthSq)) [[unlikely]] {
      ScaleVectorToLengthOfRare(destLanes, sourceLanes, targetLanes, sourceLengthSq);
    }
  }

  float VectorLengthZYX(
    const float* const lanes
  ) noexcept
  {
    float out;
    if (fast::VectorLengthZYX(lanes, out)) [[likely]] {
      return out;
    }
    return Exact<exact::VectorLengthZYX>(EngineLanes<3>{lanes});
  }
} // namespace fa::x87

#if SCFA_SOFT_X87 // math/rounding#x87-in-software
/**
 * The routines' C names, for legacy/math/X87Math.cpp (legacy/math/X87Routines.h).
 */
extern "C" float __cdecl msvc8_x87_twister_word_in_range(
  const float lower,
  const float upper,
  const std::uint32_t word
) noexcept
{
  return fa::x87::TwisterWordInRange(lower, upper, word);
}
extern "C" float __cdecl msvc8_x87_bilinear_height(
  const float h00,
  const float h01,
  const float h10,
  const float h11,
  const float fracX,
  const float fracZ
) noexcept
{
  return fa::x87::BilinearHeight(h00, h01, h10, h11, fracX, fracZ);
}
extern "C" float __cdecl msvc8_x87_subtract_bilinear_height(
  const float top,
  const float h00,
  const float h01,
  const float h10,
  const float h11,
  const float fracX,
  const float fracZ
) noexcept
{
  return fa::x87::SubtractBilinearHeight(top, h00, h01, h10, h11, fracX, fracZ);
}
extern "C" std::int32_t __cdecl msvc8_x87_round_to_int(
  const float value
) noexcept
{
  return fa::x87::RoundToInt(value);
}
extern "C" void __cdecl msvc8_x87_scale_vector_max_length(
  float* const x,
  float* const y,
  float* const z,
  const float maxLength,
  const float lengthSq
) noexcept
{
  fa::x87::ScaleVectorMaxLength(x, y, z, maxLength, lengthSq);
}
extern "C" void __cdecl msvc8_x87_scale_vector_to_length(
  float* const destLanes,
  const float* const sourceLanes,
  const float lengthSq,
  const float length
) noexcept
{
  fa::x87::ScaleVectorToLength(destLanes, sourceLanes, lengthSq, length);
}
extern "C" void __cdecl msvc8_x87_scale_vector(
  float* const destLanes,
  const float* const sourceLanes,
  const float scale
) noexcept
{
  fa::x87::ScaleVector(destLanes, sourceLanes, scale);
}
extern "C" float __cdecl msvc8_x87_box_radius_on_axis(
  const float* const boxLanes,
  const float* const axisLanes
) noexcept
{
  return fa::x87::BoxRadiusOnAxis(boxLanes, axisLanes);
}
extern "C" void __cdecl msvc8_x87_scale_vector_to_length_of(
  float* const destLanes,
  const float* const sourceLanes,
  const float* const targetLanes,
  const float sourceLengthSq
) noexcept
{
  fa::x87::ScaleVectorToLengthOf(destLanes, sourceLanes, targetLanes, sourceLengthSq);
}
extern "C" float __cdecl msvc8_x87_vector_length_zyx(
  const float* const lanes
) noexcept
{
  return fa::x87::VectorLengthZYX(lanes);
}
#endif
