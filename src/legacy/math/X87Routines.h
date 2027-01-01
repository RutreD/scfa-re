// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <cstdint>

/**
 * The x87 instruction sequences legacy/math/X87Math.cpp runs on 64-bit targets, with the
 * caller's arguments in and the stored result out. 32-bit x86 inlines the same blocks in
 * X87Math.cpp.
 *
 * SCFA_SOFT_X87 builds it on x86-64 in their place, to compare.
 *
 * `noexcept`, or a caller that is needs a landing pad and a stack frame around each call.
 */
#if SCFA_ARCH_64BIT // math/math-library#sine-power-and-the-like
extern "C" float __cdecl msvc8_x87_sinf(float x) noexcept;
extern "C" float __cdecl msvc8_x87_cosf(float x) noexcept;
extern "C" float __cdecl msvc8_x87_tanf(float x) noexcept;
extern "C" float __cdecl msvc8_x87_atan2f(float y, float x) noexcept;
extern "C" double __cdecl msvc8_x87_acos(double x) noexcept;
extern "C" double __cdecl msvc8_x87_asin(double x) noexcept;
/**
 * The two above for a float whose result is kept as a float, in software only (SCFA_SOFT_X87): the
 * software forms the double at three times the cost, the x87 unit has it for free.
 */
extern "C" float __cdecl msvc8_x87_acosf(float x) noexcept;
extern "C" float __cdecl msvc8_x87_asinf(float x) noexcept;
extern "C" double __cdecl msvc8_x87_pow(double x, double y) noexcept;
extern "C" float __cdecl msvc8_x87_atan2_difference(float firstY, float firstX, float secondY, float secondX) noexcept;
extern "C" float __cdecl msvc8_x87_atan2_plus(float y, float x, float addend) noexcept;
extern "C" float __cdecl msvc8_x87_sin_times_cos(float sinArg, float cosArg) noexcept;
extern "C" float __cdecl msvc8_x87_sin_of_product_times(float a, float b, float factor) noexcept;
extern "C" float __cdecl msvc8_x87_twister_word_in_range(float lower, float upper, std::uint32_t word) noexcept;
extern "C" void __cdecl msvc8_x87_slerp_spherical_blend(
  float* outLanes,
  const float* q1Lanes,
  const float* rhsLanes,
  float angle,
  float oneMinusT,
  float t
) noexcept;
extern "C" float __cdecl msvc8_x87_intrinsic_exp(float x) noexcept;
extern "C" float __cdecl msvc8_x87_intrinsic_ln(float x) noexcept;
extern "C" float __cdecl msvc8_x87_intrinsic_log10(float x) noexcept;
extern "C" float __cdecl msvc8_x87_intrinsic_ln_quotient(float x, double base) noexcept;
extern "C" float __cdecl msvc8_x87_scaled_ln_quotient(float numerator, float denominator, float scale) noexcept;
extern "C" float __cdecl msvc8_x87_cos_times_cos(float firstArg, float secondArg) noexcept;
extern "C" float __cdecl
msvc8_x87_bilinear_height(float h00, float h01, float h10, float h11, float fracX, float fracZ) noexcept;
extern "C" float __cdecl msvc8_x87_subtract_bilinear_height(
  float top,
  float h00,
  float h01,
  float h10,
  float h11,
  float fracX,
  float fracZ
) noexcept;
extern "C" std::int32_t __cdecl msvc8_x87_round_to_int(float value) noexcept;
extern "C" void __cdecl
msvc8_x87_scale_vector_max_length(float* x, float* y, float* z, float maxLength, float lengthSq) noexcept;
extern "C" void __cdecl
msvc8_x87_scale_vector_to_length(float* destLanes, const float* sourceLanes, float lengthSq, float length) noexcept;
extern "C" void __cdecl msvc8_x87_scale_vector(float* destLanes, const float* sourceLanes, float scale) noexcept;
extern "C" float __cdecl msvc8_x87_box_radius_on_axis(const float* boxLanes, const float* axisLanes) noexcept;
extern "C" void __cdecl msvc8_x87_scale_vector_to_length_of(
  float* destLanes,
  const float* sourceLanes,
  const float* targetLanes,
  float sourceLengthSq
) noexcept;
extern "C" float __cdecl msvc8_x87_vector_length_zyx(const float* lanes) noexcept;
#endif
