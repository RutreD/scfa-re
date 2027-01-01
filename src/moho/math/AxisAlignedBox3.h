// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Axis-aligned 3D box: two corners, Min then Max (24 bytes).

#include <type_traits>

#include "moho/math/Simd.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Real>
  struct AxisAlignedBox3
  {
    Vector3<Real> Min;
    Vector3<Real> Max;

    static constexpr bool kSimd = std::is_same_v<Real, float>;

    constexpr AxisAlignedBox3() noexcept = default;
    constexpr AxisAlignedBox3(
      const Real xMin,
      const Real xMax,
      const Real yMin,
      const Real yMax,
      const Real zMin,
      const Real zMax
    ) noexcept
      : Min(xMin, yMin, zMin)
      , Max(xMax, yMax, zMax)
    {}
    constexpr AxisAlignedBox3(
      const Vector3<Real>& min,
      const Vector3<Real>& max
    ) noexcept
      : Min(min)
      , Max(max)
    {}

    /**
     * Overlap along one axis, touching included.
     */
    [[nodiscard]] constexpr bool HasXOverlap(
      const AxisAlignedBox3& box
    ) const noexcept
    {
      return Max.x >= box.Min.x && Min.x <= box.Max.x;
    }
    [[nodiscard]] constexpr bool HasYOverlap(
      const AxisAlignedBox3& box
    ) const noexcept
    {
      return Max.y >= box.Min.y && Min.y <= box.Max.y;
    }
    [[nodiscard]] constexpr bool HasZOverlap(
      const AxisAlignedBox3& box
    ) const noexcept
    {
      return Max.z >= box.Min.z && Min.z <= box.Max.z;
    }

    /**
     * False when the boxes are apart along some axis (`Max < box.Min` or `Min > box.Max`); touching overlaps.
     */
    [[nodiscard]] constexpr bool TestIntersection(
      const AxisAlignedBox3& box
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          const simd::Float4 apart = simd::Or(
            simd::CmpLt(simd::Load3(&Max.x), simd::Load3(&box.Min.x)),
            simd::CmpLt(simd::Load3(&box.Max.x), simd::Load3(&Min.x))
          );
          return (simd::SignBits(apart) & 7) == 0;
        }
      }
      for (int i = 0; i < 3; ++i) {
        if (Max[i] < box.Min[i] || Min[i] > box.Max[i]) {
          return false;
        }
      }
      return true;
    }

    /**
     * The overlap into `intersection` and true; false and `intersection` untouched
     * when the boxes are apart. Ties take this box's Max and `box`'s Min.
     */
    constexpr bool FindIntersection(
      const AxisAlignedBox3& box,
      AxisAlignedBox3& intersection
    ) const noexcept
    {
      if (!TestIntersection(box)) {
        return false;
      }
      if constexpr (kSimd) {
        if !consteval {
          const simd::Float4 min = simd::Load3(&Min.x);
          const simd::Float4 max = simd::Load3(&Max.x);
          const simd::Float4 boxMin = simd::Load3(&box.Min.x);
          const simd::Float4 boxMax = simd::Load3(&box.Max.x);
          // Max <= box.Max ? Max : box.Max, and Min <= box.Min ? box.Min : Min.
          const simd::Float4 newMax = simd::Select(simd::CmpLe(max, boxMax), max, boxMax);
          const simd::Float4 newMin = simd::Select(simd::CmpLe(min, boxMin), boxMin, min);
          simd::Store3(&intersection.Max.x, newMax);
          simd::Store3(&intersection.Min.x, newMin);
          return true;
        }
      }
      for (int i = 0; i < 3; ++i) {
        intersection.Max[i] = Max[i] <= box.Max[i] ? Max[i] : box.Max[i];
        intersection.Min[i] = Min[i] <= box.Min[i] ? box.Min[i] : Min[i];
      }
      return true;
    }

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using AxisAlignedBox3f = AxisAlignedBox3<float>;

  static_assert(sizeof(AxisAlignedBox3f) == 24 && std::is_trivially_copyable_v<AxisAlignedBox3f>);
} // namespace moho::math
