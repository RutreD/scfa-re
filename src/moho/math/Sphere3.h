// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Sphere: centre and radius (16 bytes).

#include <type_traits>

#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Real>
  struct Sphere3
  {
    Vector3<Real> Center;
    Real Radius{};

    constexpr Sphere3() noexcept = default;
    constexpr Sphere3(
      const Vector3<Real>& center,
      const Real radius
    ) noexcept
      : Center(center)
      , Radius(radius)
    {}

    /**
     * Reflection (moho/collision/CColPrimitiveSphere3f.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using Sphere3f = Sphere3<float>;

  static_assert(sizeof(Sphere3f) == 16 && std::is_trivially_copyable_v<Sphere3f>);
} // namespace moho::math
