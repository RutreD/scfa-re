// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Oriented 3D box: centre, three orthonormal axes, three non-negative extents
// (60 bytes).

#include <cmath>
#include <type_traits>

#include "moho/math/Simd.h"
#include "moho/math/Vector3.h"
#include "platform/NanSign.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Real>
  struct Box3
  {
    Vector3<Real> Center;
    Vector3<Real> Axis[3]; // orthonormal
    Real Extent[3]{};      // non-negative

    constexpr Box3() noexcept = default;
    constexpr Box3(
      const Vector3<Real>& center,
      const Vector3<Real>* const axes,
      const Real* const extents
    ) noexcept
      : Center(center)
      , Axis{axes[0], axes[1], axes[2]}
      , Extent{extents[0], extents[1], extents[2]}
    {}
    constexpr Box3(
      const Vector3<Real>& center,
      const Vector3<Real>& axis0,
      const Vector3<Real>& axis1,
      const Vector3<Real>& axis2,
      const Real extent0,
      const Real extent1,
      const Real extent2
    ) noexcept
      : Center(center)
      , Axis{axis0, axis1, axis2}
      , Extent{extent0, extent1, extent2}
    {}
    constexpr Box3(
      const Vector3<Real>& center,
      const Vector3<Real>& axis0,
      const Vector3<Real>& axis1,
      const Vector3<Real>& axis2,
      const Vector3<Real>& extent
    ) noexcept
      : Center(center)
      , Axis{axis0, axis1, axis2}
      , Extent{extent.x, extent.y, extent.z}
    {}

    /**
     * Each is ((Center -+ e0) -+ e1) -+ e2 with ei = Extent[i] * Axis[i].
     */
    void ComputeVertices(
      Vector3<Real> vertex[8]
    ) const noexcept
    {
      if constexpr (std::is_same_v<Real, float>) {
        const simd::Float4 c = simd::Load3(&Center.x);
        const simd::Float4 e0 = simd::Mul(simd::Splat(Extent[0]), simd::Load3(&Axis[0].x));
        const simd::Float4 e1 = simd::Mul(simd::Splat(Extent[1]), simd::Load3(&Axis[1].x));
        const simd::Float4 e2 = simd::Mul(simd::Splat(Extent[2]), simd::Load3(&Axis[2].x));
        const simd::Float4 m0 = simd::Sub(c, e0);
        const simd::Float4 p0 = simd::Add(c, e0);
        const simd::Float4 m0m1 = simd::Sub(m0, e1);
        const simd::Float4 p0m1 = simd::Sub(p0, e1);
        const simd::Float4 p0p1 = simd::Add(p0, e1);
        const simd::Float4 m0p1 = simd::Add(m0, e1);
        simd::Store3(&vertex[0].x, simd::Sub(m0m1, e2));
        simd::Store3(&vertex[1].x, simd::Sub(p0m1, e2));
        simd::Store3(&vertex[2].x, simd::Sub(p0p1, e2));
        simd::Store3(&vertex[3].x, simd::Sub(m0p1, e2));
        simd::Store3(&vertex[4].x, simd::Add(m0m1, e2));
        simd::Store3(&vertex[5].x, simd::Add(p0m1, e2));
        simd::Store3(&vertex[6].x, simd::Add(p0p1, e2));
        simd::Store3(&vertex[7].x, simd::Add(m0p1, e2));
      } else {
        const Vector3<Real> e0 = Extent[0] * Axis[0];
        const Vector3<Real> e1 = Extent[1] * Axis[1];
        const Vector3<Real> e2 = Extent[2] * Axis[2];
        vertex[0] = Center - e0 - e1 - e2;
        vertex[1] = Center + e0 - e1 - e2;
        vertex[2] = Center + e0 + e1 - e2;
        vertex[3] = Center - e0 + e1 - e2;
        vertex[4] = Center - e0 - e1 + e2;
        vertex[5] = Center + e0 - e1 + e2;
        vertex[6] = Center + e0 + e1 + e2;
        vertex[7] = Center - e0 + e1 + e2;
      }
    }
    void GetCorners(
      Vector3<Real> vertex[8]
    ) const noexcept
    {
      ComputeVertices(vertex);
    }

    /**
     * The axis-aligned bounds: Center -+ (|Axis[0]| * E0 + |Axis[1]| * E1 + |Axis[2]| * E2) per lane.
     */
    void ComputeAABB(
      Vector3<Real>& outMin,
      Vector3<Real>& outMax
    ) const noexcept
    {
      if constexpr (std::is_same_v<Real, float>) {
        const simd::Float4 r = simd::Add(
          simd::Add(
            simd::Mul(simd::Abs(simd::Load3(&Axis[0].x)), simd::Splat(Extent[0])),
            simd::Mul(simd::Abs(simd::Load3(&Axis[1].x)), simd::Splat(Extent[1]))
          ),
          simd::Mul(simd::Abs(simd::Load3(&Axis[2].x)), simd::Splat(Extent[2]))
        );
        const simd::Float4 c = simd::Load3(&Center.x);
        simd::Store3(&outMin.x, simd::Sub(c, r));
        simd::Store3(&outMax.x, simd::Add(c, r));
      } else {
        Vector3<Real> r;
        for (int i = 0; i < 3; ++i) {
          r[i] = platform::Abs(Axis[0][i]) * Extent[0] + platform::Abs(Axis[1][i]) * Extent[1] +
            platform::Abs(Axis[2][i]) * Extent[2];
        }
        outMin = Vector3<Real>(Center.x - r.x, Center.y - r.y, Center.z - r.z);
        outMax = Vector3<Real>(Center.x + r.x, Center.y + r.y, Center.z + r.z);
      }
    }

    /**
     * Within the box, faces included: |Axis[i] . (point - Center)| <= Extent[i] on every axis.
     */
    [[nodiscard]] bool ContainsPoint(
      const Vector3<Real>& point
    ) const noexcept
    {
      const Vector3<Real> delta(point.x - Center.x, point.y - Center.y, point.z - Center.z);
      for (int i = 0; i < 3; ++i) {
        const Real dp = Axis[i].x * delta.x + Axis[i].y * delta.y + Axis[i].z * delta.z;
        if (dp > Extent[i] || dp < -Extent[i]) {
          return false;
        }
      }
      return true;
    }

    /**
     * Reflection (moho/collision/CColPrimitiveBox3f.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using Box3f = Box3<float>;

  static_assert(sizeof(Box3f) == 60 && std::is_trivially_copyable_v<Box3f>);
} // namespace moho::math
