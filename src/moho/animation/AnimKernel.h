// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_AnimKernel): four bones of an animation at a time, for
// CAnimationManipulator.cpp. Each lane has the operations of the code for one bone, in its order.
#pragma once

#include "platform/PlatformDefines.h"

// GUARDED(sim-parity):
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/simd.md#intrinsics-beside-the-owner
#if SCFA_ARCH_X64
#include <emmintrin.h>

namespace moho::anim_kernel
{
  /**
   * Added in our engine implementation (sim_AnimKernel): a transform per lane,
   * structure of arrays.
   */
  struct STransform4
  {
    __m128 w, x, y, z; // orientation (scalar first)
    __m128 px, py, pz; // position
  };

  [[nodiscard]] inline STransform4 Compose4(
    const STransform4& l,
    const STransform4& r
  ) noexcept
  {
    STransform4 o;
    o.w = _mm_sub_ps(
      _mm_sub_ps(_mm_sub_ps(_mm_mul_ps(l.w, r.w), _mm_mul_ps(l.x, r.x)), _mm_mul_ps(l.y, r.y)), _mm_mul_ps(l.z, r.z)
    );
    o.x = _mm_sub_ps(
      _mm_add_ps(_mm_add_ps(_mm_mul_ps(l.z, r.y), _mm_mul_ps(l.w, r.x)), _mm_mul_ps(l.x, r.w)), _mm_mul_ps(l.y, r.z)
    );
    o.y = _mm_sub_ps(
      _mm_add_ps(_mm_add_ps(_mm_mul_ps(l.x, r.z), _mm_mul_ps(l.w, r.y)), _mm_mul_ps(l.y, r.w)), _mm_mul_ps(l.z, r.x)
    );
    o.z = _mm_sub_ps(
      _mm_add_ps(_mm_add_ps(_mm_mul_ps(l.y, r.x), _mm_mul_ps(l.w, r.z)), _mm_mul_ps(l.z, r.w)), _mm_mul_ps(l.x, r.y)
    );

    const __m128 two = _mm_set1_ps(2.0f);
    const __m128 one = _mm_set1_ps(1.0f);
    const __m128 twoX = _mm_mul_ps(r.x, two);
    const __m128 twoY = _mm_mul_ps(r.y, two);
    const __m128 twoZ = _mm_mul_ps(r.z, two);
    const __m128 xw = _mm_mul_ps(r.w, twoX);
    const __m128 wy = _mm_mul_ps(r.w, twoY);
    const __m128 wz = _mm_mul_ps(r.w, twoZ);
    const __m128 xx = _mm_mul_ps(r.x, twoX);
    const __m128 xy = _mm_mul_ps(r.x, twoY);
    const __m128 xz = _mm_mul_ps(r.x, twoZ);
    const __m128 yy = _mm_mul_ps(r.y, twoY);
    const __m128 yz = _mm_mul_ps(r.y, twoZ);
    const __m128 zz = _mm_mul_ps(r.z, twoZ);
    const __m128 m00 = _mm_sub_ps(one, _mm_add_ps(zz, yy));
    const __m128 m01 = _mm_sub_ps(xy, wz);
    const __m128 m02 = _mm_add_ps(xz, wy);
    const __m128 m10 = _mm_add_ps(xy, wz);
    const __m128 m11 = _mm_sub_ps(one, _mm_add_ps(zz, xx));
    const __m128 m12 = _mm_sub_ps(yz, xw);
    const __m128 m20 = _mm_sub_ps(xz, wy);
    const __m128 m21 = _mm_add_ps(yz, xw);
    const __m128 m22 = _mm_sub_ps(one, _mm_add_ps(yy, xx));
    const __m128 zero = _mm_setzero_ps();
    const auto row = [&](const __m128 a, const __m128 b, const __m128 c) {
      __m128 t = _mm_add_ps(_mm_mul_ps(l.px, a), zero); // `0 + x` turns -0 into +0, as the scalar loop does
      t = _mm_add_ps(_mm_mul_ps(l.py, b), t);
      return _mm_add_ps(_mm_mul_ps(l.pz, c), t);
    };
    o.px = _mm_add_ps(r.px, row(m00, m01, m02));
    o.py = _mm_add_ps(r.py, row(m10, m11, m12));
    o.pz = _mm_add_ps(r.pz, row(m20, m21, m22));
    return o;
  }

  [[nodiscard]] inline __m128 Select4(
    const __m128 mask,
    const __m128 ifSet,
    const __m128 ifClear
  ) noexcept
  {
    return _mm_or_ps(_mm_and_ps(mask, ifSet), _mm_andnot_ps(mask, ifClear));
  }

  /**
   * `QuatLERP(q1, q2, out, amount)` per lane with `amount` already clamped (it is the same for every lane):
   * `QuatsNearEqual(q2, q1)` keeps q2, else the hemisphere flip, the blend and `NormalizeQuatInPlace`.
   */
  inline void Lerp4(
    const STransform4& q1,
    const STransform4& q2,
    const float amount,
    STransform4& out
  ) noexcept
  {
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 eps = _mm_set1_ps(1.0e-6f);
    const __m128 nearEqual = _mm_and_ps(
      _mm_and_ps(
        _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(q2.x, q1.x), absMask), eps),
        _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(q2.y, q1.y), absMask), eps)
      ),
      _mm_and_ps(
        _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(q2.z, q1.z), absMask), eps),
        _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(q2.w, q1.w), absMask), eps)
      )
    );
    const __m128 a = _mm_set1_ps(amount);
    const __m128 oneMinus = _mm_set1_ps(1.0f - amount);
    const __m128 dot = _mm_add_ps(
      _mm_add_ps(_mm_add_ps(_mm_mul_ps(q2.w, q1.w), _mm_mul_ps(q2.x, q1.x)), _mm_mul_ps(q2.y, q1.y)),
      _mm_mul_ps(q2.z, q1.z)
    );
    const __m128 flip =
      _mm_and_ps(_mm_cmplt_ps(dot, _mm_setzero_ps()), _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x80000000u))));
    const __m128 bw = _mm_add_ps(_mm_mul_ps(q2.w, oneMinus), _mm_mul_ps(a, _mm_xor_ps(q1.w, flip)));
    const __m128 bx = _mm_add_ps(_mm_mul_ps(q2.x, oneMinus), _mm_mul_ps(a, _mm_xor_ps(q1.x, flip)));
    const __m128 by = _mm_add_ps(_mm_mul_ps(q2.y, oneMinus), _mm_mul_ps(a, _mm_xor_ps(q1.y, flip)));
    const __m128 bz = _mm_add_ps(_mm_mul_ps(q2.z, oneMinus), _mm_mul_ps(a, _mm_xor_ps(q1.z, flip)));
    const __m128 length = _mm_sqrt_ps(
      _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(bw, bw), _mm_mul_ps(bx, bx)), _mm_mul_ps(by, by)), _mm_mul_ps(bz, bz))
    );
    const __m128 keep = _mm_cmpgt_ps(length, eps); // false for NaN: the lanes are zeroed
    const __m128 inv = _mm_div_ps(_mm_set1_ps(1.0f), length);
    out.w = Select4(nearEqual, q2.w, _mm_and_ps(keep, _mm_mul_ps(bw, inv)));
    out.x = Select4(nearEqual, q2.x, _mm_and_ps(keep, _mm_mul_ps(bx, inv)));
    out.y = Select4(nearEqual, q2.y, _mm_and_ps(keep, _mm_mul_ps(by, inv)));
    out.z = Select4(nearEqual, q2.z, _mm_and_ps(keep, _mm_mul_ps(bz, inv)));
  }

  /**
   * Loads lane `lane` of a transform given as orientation (w, x, y, z) and position.
   */
  inline void SetLane(
    float (&dst)[7][4],
    const int lane,
    const float* const orient,
    const float* const pos
  ) noexcept
  {
    for (int c = 0; c < 4; ++c) {
      dst[c][lane] = orient[c];
    }
    for (int c = 0; c < 3; ++c) {
      dst[4 + c][lane] = pos[c];
    }
  }

  [[nodiscard]] inline STransform4 Load4(
    const float (&src)[7][4]
  ) noexcept
  {
    return {
      _mm_loadu_ps(src[0]),
      _mm_loadu_ps(src[1]),
      _mm_loadu_ps(src[2]),
      _mm_loadu_ps(src[3]),
      _mm_loadu_ps(src[4]),
      _mm_loadu_ps(src[5]),
      _mm_loadu_ps(src[6])
    };
  }

  inline void Store4(
    const STransform4& t,
    float (&dst)[7][4]
  ) noexcept
  {
    _mm_storeu_ps(dst[0], t.w);
    _mm_storeu_ps(dst[1], t.x);
    _mm_storeu_ps(dst[2], t.y);
    _mm_storeu_ps(dst[3], t.z);
    _mm_storeu_ps(dst[4], t.px);
    _mm_storeu_ps(dst[5], t.py);
    _mm_storeu_ps(dst[6], t.pz);
  }
} // namespace moho::anim_kernel
#endif
