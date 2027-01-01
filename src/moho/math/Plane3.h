// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Plane Dot(Normal, X) = Constant (16 bytes).

#include <type_traits>

#include "moho/math/Vector3.h"

namespace moho::math
{
  template <class Real>
  struct Plane3
  {
    Vector3<Real> Normal;
    Real Constant{};

    constexpr Plane3() noexcept = default;
    constexpr Plane3(
      const Vector3<Real>& normal,
      const Real constant
    ) noexcept
      : Normal(normal)
      , Constant(constant)
    {}
    /**
     * The plane through `point` with `normal`.
     */
    constexpr Plane3(
      const Vector3<Real>& normal,
      const Vector3<Real>& point
    ) noexcept
      : Normal(normal)
      , Constant(normal.Dot(point))
    {}
    /**
     * The plane through three points, normal (p1 - p0) x (p2 - p0) normalised.
     */
    Plane3(
      const Vector3<Real>& p0,
      const Vector3<Real>& p1,
      const Vector3<Real>& p2
    ) noexcept
      : Normal((p1 - p0).UnitCross(p2 - p0))
      , Constant(Normal.Dot(p0))
    {}

    /**
     * Signed distance, positive on the normal's side (for a unit normal).
     */
    [[nodiscard]] constexpr Real DistanceTo(
      const Vector3<Real>& point
    ) const noexcept
    {
      return Normal.Dot(point) - Constant;
    }

    /**
     * +1 on the normal's side, -1 behind, 0 on the plane (and for NaN).
     */
    [[nodiscard]] constexpr int WhichSide(
      const Vector3<Real>& point
    ) const noexcept
    {
      const Real distance = DistanceTo(point);
      if (distance < Real(0)) {
        return -1;
      }
      if (distance > Real(0)) {
        return +1;
      }
      return 0;
    }
  };

  using Plane3f = Plane3<float>;

  static_assert(sizeof(Plane3f) == 16 && std::is_trivially_copyable_v<Plane3f>);
} // namespace moho::math
