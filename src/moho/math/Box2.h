// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Oriented 2D box: centre, two orthonormal axes, two non-negative extents (32
// bytes).

#include <type_traits>

#include "moho/math/Vector2.h"

namespace moho::math
{
  template <class Real>
  struct Box2
  {
    Vector2<Real> Center;
    Vector2<Real> Axis[2]; // orthonormal
    Real Extent[2]{};      // non-negative

    constexpr Box2() noexcept = default;
    constexpr Box2(
      const Vector2<Real>& center,
      const Vector2<Real>* const axes,
      const Real* const extents
    ) noexcept
      : Center(center)
      , Axis{axes[0], axes[1]}
      , Extent{extents[0], extents[1]}
    {}
    constexpr Box2(
      const Vector2<Real>& center,
      const Vector2<Real>& axis0,
      const Vector2<Real>& axis1,
      const Real extent0,
      const Real extent1
    ) noexcept
      : Center(center)
      , Axis{axis0, axis1}
      , Extent{extent0, extent1}
    {}

    /**
     * Corners with signs (-,-), (+,-), (+,+), (-,+) of (e0, e1), ei = Axis[i] * Extent[i].
     */
    constexpr void ComputeVertices(
      Vector2<Real> vertex[4]
    ) const noexcept
    {
      const Vector2<Real> e0 = Axis[0] * Extent[0];
      const Vector2<Real> e1 = Axis[1] * Extent[1];
      vertex[0] = Center - e0 - e1;
      vertex[1] = Center + e0 - e1;
      vertex[2] = Center + e0 + e1;
      vertex[3] = Center - e0 + e1;
    }
  };

  using Box2f = Box2<float>;

  static_assert(sizeof(Box2f) == 32 && std::is_trivially_copyable_v<Box2f>);
} // namespace moho::math
