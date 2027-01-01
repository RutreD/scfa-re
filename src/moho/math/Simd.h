// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Four float lanes for the geometry types (moho/math): SSE2 on x86 and x86-64,
// NEON on ARM64, plain floats elsewhere.
//
// Only operations that round exactly as the scalar expression they replace are
// here: lane-wise add, subtract, multiply, negate and compare, and lane selects.
// Each lane is one IEEE operation on the same operands in the same order, so the
// result is the scalar result bit for bit, NaN payloads included (the scalar
// code runs on the same SSE/NEON unit under the same rounding and flush modes).
// What would round differently is left out on purpose: no horizontal sums (they
// reassociate), no reciprocal or rsqrt estimates, no fused multiply-add, and no
// `a + (-b)` in place of `a - b` (a NaN in b would come back with its sign
// flipped). The simulation hashes these results into every beat's checksum.
//
// tests/math_types checks every operation against its scalar form.

#include <bit>
#include <cstring>

#include "platform/NanSign.h"
#include "platform/PlatformDefines.h"

#if SCFA_ARCH_X86 || SCFA_ARCH_X64
#include <emmintrin.h>
#elif SCFA_ARCH_ARM64
#include <arm_neon.h>
#endif

/**
 * GUARDED(sim-parity): four numbers at once give the bits of one after another.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/simd.md#four-lanes
 * - **Differs:** SSE2 on x86 and x86-64, NEON on ARM64, plain floats elsewhere.
 * - **Right:** the scalar expression's bits, NaN included.
 * - **Use:** moho::math::simd
 * - **Never:** a fused product and sum, an estimate of a reciprocal or root, or a sum across the lanes.
 * - **Test:** MathTypes.SimdMatchesScalar, NanSign.TheSizesOfFourLanesAreThoseOfOne
 */
namespace moho::math::simd
{
#if SCFA_ARCH_X86 || SCFA_ARCH_X64
  using Float4 = __m128;

  [[nodiscard]] inline Float4 Load4(
    const float* const p
  ) noexcept
  {
    return _mm_loadu_ps(p);
  }
  inline void Store4(
    float* const p,
    const Float4 v
  ) noexcept
  {
    _mm_storeu_ps(p, v);
  }
  /**
   * x, y, z into lanes 0-2 and zero into lane 3; reads exactly 12 bytes.
   */
  [[nodiscard]] inline Float4 Load3(
    const float* const p
  ) noexcept
  {
    const __m128 xy = _mm_castpd_ps(_mm_load_sd(reinterpret_cast<const double*>(p)));
    return _mm_movelh_ps(xy, _mm_load_ss(p + 2));
  }
  /**
   * Lanes 0-2 to x, y, z; writes exactly 12 bytes.
   */
  inline void Store3(
    float* const p,
    const Float4 v
  ) noexcept
  {
    _mm_store_sd(reinterpret_cast<double*>(p), _mm_castps_pd(v));
    _mm_store_ss(p + 2, _mm_movehl_ps(v, v));
  }
  [[nodiscard]] inline Float4 Splat(
    const float s
  ) noexcept
  {
    return _mm_set1_ps(s);
  }
  [[nodiscard]] inline Float4 Add(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_add_ps(a, b);
  }
  [[nodiscard]] inline Float4 Sub(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_sub_ps(a, b);
  }
  [[nodiscard]] inline Float4 Mul(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_mul_ps(a, b);
  }
  /**
   * `-a` per lane as the original has it, a subtraction: a NaN keeps its sign (platform::Minus).
   */
  [[nodiscard]] inline Float4 Neg(
    const Float4 a
  ) noexcept
  {
    Float4 zero = _mm_set1_ps(-0.0f);
    __asm__("" : "+x"(zero));
    return _mm_sub_ps(zero, a);
  }
  /**
   * `fabs(a)` per lane: the sign bit cleared, as fabs does.
   */
  [[nodiscard]] inline Float4 Abs(
    const Float4 a
  ) noexcept
  {
    return _mm_andnot_ps(_mm_set1_ps(-0.0f), a);
  }
  /**
   * `a < b ? a : b` per lane (minps is defined as exactly that).
   */
  [[nodiscard]] inline Float4 Min(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_min_ps(a, b);
  }
  /**
   * `a > b ? a : b` per lane (maxps is defined as exactly that).
   */
  [[nodiscard]] inline Float4 Max(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_max_ps(a, b);
  }
  /**
   * Lane masks: all ones where the comparison holds (false for NaN).
   */
  [[nodiscard]] inline Float4 CmpLt(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_cmplt_ps(a, b);
  }
  [[nodiscard]] inline Float4 CmpLe(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_cmple_ps(a, b);
  }
  [[nodiscard]] inline Float4 Or(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_or_ps(a, b);
  }
  /**
   * `mask ? a : b` per lane.
   */
  [[nodiscard]] inline Float4 Select(
    const Float4 mask,
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_or_ps(_mm_and_ps(mask, a), _mm_andnot_ps(mask, b));
  }
  /**
   * Bit i set when lane i's mask is set.
   */
  [[nodiscard]] inline int SignBits(
    const Float4 mask
  ) noexcept
  {
    return _mm_movemask_ps(mask);
  }
  /**
   * (a[I0], a[I1], b[I2], b[I3]).
   */
  template <int I0, int I1, int I2, int I3>
  [[nodiscard]] inline Float4 Shuffle(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_shuffle_ps(a, b, _MM_SHUFFLE(I3, I2, I1, I0));
  }
  /**
   * Lane 0 from `a`, lanes 1-3 from `b`.
   */
  [[nodiscard]] inline Float4 BlendLane0(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return _mm_move_ss(b, a);
  }
#elif SCFA_ARCH_ARM64
  using Float4 = float32x4_t;

  [[nodiscard]] inline Float4 Load4(
    const float* const p
  ) noexcept
  {
    return vld1q_f32(p);
  }
  inline void Store4(
    float* const p,
    const Float4 v
  ) noexcept
  {
    vst1q_f32(p, v);
  }
  [[nodiscard]] inline Float4 Load3(
    const float* const p
  ) noexcept
  {
    return vcombine_f32(vld1_f32(p), vld1_lane_f32(p + 2, vdup_n_f32(0.0f), 0));
  }
  inline void Store3(
    float* const p,
    const Float4 v
  ) noexcept
  {
    vst1_f32(p, vget_low_f32(v));
    vst1q_lane_f32(p + 2, v, 2);
  }
  [[nodiscard]] inline Float4 Splat(
    const float s
  ) noexcept
  {
    return vdupq_n_f32(s);
  }
  [[nodiscard]] inline Float4 Add(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vaddq_f32(a, b);
  }
  [[nodiscard]] inline Float4 Sub(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vsubq_f32(a, b);
  }
  [[nodiscard]] inline Float4 Mul(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vmulq_f32(a, b);
  }
  [[nodiscard]] inline Float4 Neg(
    const Float4 a
  ) noexcept
  {
    Float4 zero = vdupq_n_f32(-0.0f);
    __asm__("" : "+w"(zero));
    return vsubq_f32(zero, a);
  }
  [[nodiscard]] inline Float4 Abs(
    const Float4 a
  ) noexcept
  {
    // A NaN gets the sign: on ARM64 the engine holds one the other way round (platform/NanSign.h).
    const uint32x4_t signOfNan = vbicq_u32(vdupq_n_u32(0x80000000u), vceqq_f32(a, a));
    return vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(vabsq_f32(a)), signOfNan));
  }
  [[nodiscard]] inline Float4 CmpLt(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vreinterpretq_f32_u32(vcltq_f32(a, b));
  }
  [[nodiscard]] inline Float4 CmpLe(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vreinterpretq_f32_u32(vcleq_f32(a, b));
  }
  [[nodiscard]] inline Float4 Or(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
  }
  [[nodiscard]] inline Float4 Select(
    const Float4 mask,
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vbslq_f32(vreinterpretq_u32_f32(mask), a, b);
  }
  /**
   * vminq/vmaxq return NaN when either lane is NaN; the scalar select doesn't.
   */
  [[nodiscard]] inline Float4 Min(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Select(CmpLt(a, b), a, b);
  }
  [[nodiscard]] inline Float4 Max(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Select(CmpLt(b, a), a, b);
  }
  [[nodiscard]] inline int SignBits(
    const Float4 mask
  ) noexcept
  {
    const uint32x4_t m = vshrq_n_u32(vreinterpretq_u32_f32(mask), 31);
    return static_cast<int>(
      vgetq_lane_u32(m, 0) | (vgetq_lane_u32(m, 1) << 1) | (vgetq_lane_u32(m, 2) << 2) | (vgetq_lane_u32(m, 3) << 3)
    );
  }
  template <int I0, int I1, int I2, int I3>
  [[nodiscard]] inline Float4 Shuffle(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return float32x4_t{vgetq_lane_f32(a, I0), vgetq_lane_f32(a, I1), vgetq_lane_f32(b, I2), vgetq_lane_f32(b, I3)};
  }
  [[nodiscard]] inline Float4 BlendLane0(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return vsetq_lane_f32(vgetq_lane_f32(a, 0), b, 0);
  }
#else
  struct Float4
  {
    float v[4];
  };

  [[nodiscard]] inline Float4 Load4(
    const float* const p
  ) noexcept
  {
    return {{p[0], p[1], p[2], p[3]}};
  }
  inline void Store4(
    float* const p,
    const Float4 a
  ) noexcept
  {
    std::memcpy(p, a.v, sizeof(a.v));
  }
  [[nodiscard]] inline Float4 Load3(
    const float* const p
  ) noexcept
  {
    return {{p[0], p[1], p[2], 0.0f}};
  }
  inline void Store3(
    float* const p,
    const Float4 a
  ) noexcept
  {
    std::memcpy(p, a.v, 3 * sizeof(float));
  }
  [[nodiscard]] inline Float4 Splat(
    const float s
  ) noexcept
  {
    return {{s, s, s, s}};
  }
  template <class Fn>
  [[nodiscard]] inline Float4 Lanes(
    Fn&& fn
  ) noexcept
  {
    Float4 r;
    for (int i = 0; i < 4; ++i) {
      r.v[i] = fn(i);
    }
    return r;
  }
  [[nodiscard]] inline float Mask(
    const bool on
  ) noexcept
  {
    return on ? std::bit_cast<float>(~0u) : 0.0f;
  }
  [[nodiscard]] inline Float4 Add(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return a.v[i] + b.v[i];
    });
  }
  [[nodiscard]] inline Float4 Sub(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return a.v[i] - b.v[i];
    });
  }
  [[nodiscard]] inline Float4 Mul(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return a.v[i] * b.v[i];
    });
  }
  [[nodiscard]] inline Float4 Neg(
    const Float4 a
  ) noexcept
  {
    return Lanes([&](const int i) {
      return platform::Minus(a.v[i]);
    });
  }
  [[nodiscard]] inline Float4 Abs(
    const Float4 a
  ) noexcept
  {
    return Lanes([&](const int i) {
      return std::bit_cast<float>(std::bit_cast<unsigned>(a.v[i]) & 0x7FFFFFFFu);
    });
  }
  [[nodiscard]] inline Float4 Min(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return a.v[i] < b.v[i] ? a.v[i] : b.v[i];
    });
  }
  [[nodiscard]] inline Float4 Max(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return a.v[i] > b.v[i] ? a.v[i] : b.v[i];
    });
  }
  [[nodiscard]] inline Float4 CmpLt(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return Mask(a.v[i] < b.v[i]);
    });
  }
  [[nodiscard]] inline Float4 CmpLe(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return Mask(a.v[i] <= b.v[i]);
    });
  }
  [[nodiscard]] inline Float4 Or(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return std::bit_cast<float>(std::bit_cast<unsigned>(a.v[i]) | std::bit_cast<unsigned>(b.v[i]));
    });
  }
  [[nodiscard]] inline Float4 Select(
    const Float4 m,
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return Lanes([&](const int i) {
      return std::bit_cast<unsigned>(m.v[i]) != 0 ? a.v[i] : b.v[i];
    });
  }
  [[nodiscard]] inline int SignBits(
    const Float4 m
  ) noexcept
  {
    int bits = 0;
    for (int i = 0; i < 4; ++i) {
      bits |= static_cast<int>(std::bit_cast<unsigned>(m.v[i]) >> 31) << i;
    }
    return bits;
  }
  template <int I0, int I1, int I2, int I3>
  [[nodiscard]] inline Float4 Shuffle(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return {{a.v[I0], a.v[I1], b.v[I2], b.v[I3]}};
  }
  [[nodiscard]] inline Float4 BlendLane0(
    const Float4 a,
    const Float4 b
  ) noexcept
  {
    return {{a.v[0], b.v[1], b.v[2], b.v[3]}};
  }
#endif
} // namespace moho::math::simd
