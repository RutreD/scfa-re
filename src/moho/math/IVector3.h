// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Integer 3D vector. Ordered by x, then y, then z.

#include <compare>
#include <type_traits>

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Int>
  struct IVector3
  {
    Int x{};
    Int y{};
    Int z{};

    constexpr IVector3() noexcept = default;
    constexpr IVector3(
      const Int ix,
      const Int iy,
      const Int iz
    ) noexcept
      : x(ix)
      , y(iy)
      , z(iz)
    {}

    [[nodiscard]] constexpr Int operator[](
      const int i
    ) const noexcept
    {
      return i == 0 ? x : (i == 1 ? y : z);
    }
    [[nodiscard]] constexpr Int& operator[](
      const int i
    ) noexcept
    {
      return i == 0 ? x : (i == 1 ? y : z);
    }
    [[nodiscard]] constexpr Int X() const noexcept
    {
      return x;
    }
    [[nodiscard]] constexpr Int& X() noexcept
    {
      return x;
    }
    [[nodiscard]] constexpr Int Y() const noexcept
    {
      return y;
    }
    [[nodiscard]] constexpr Int& Y() noexcept
    {
      return y;
    }
    [[nodiscard]] constexpr Int Z() const noexcept
    {
      return z;
    }
    [[nodiscard]] constexpr Int& Z() noexcept
    {
      return z;
    }

    [[nodiscard]] constexpr bool operator==(const IVector3&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const IVector3&) const noexcept = default;

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using Vector3i = IVector3<int>;

  static_assert(sizeof(Vector3i) == 12 && std::is_trivially_copyable_v<Vector3i>);
} // namespace moho::math
