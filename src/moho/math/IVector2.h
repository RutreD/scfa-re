// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Integer 2D vector (grid cells, texel sizes). Ordered by x, then y.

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
  struct IVector2
  {
    Int x{};
    Int y{};

    constexpr IVector2() noexcept = default;
    constexpr IVector2(
      const Int ix,
      const Int iy
    ) noexcept
      : x(ix)
      , y(iy)
    {}

    [[nodiscard]] constexpr Int operator[](
      const int i
    ) const noexcept
    {
      return i == 0 ? x : y;
    }
    [[nodiscard]] constexpr Int& operator[](
      const int i
    ) noexcept
    {
      return i == 0 ? x : y;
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

    [[nodiscard]] constexpr bool operator==(const IVector2&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const IVector2&) const noexcept = default;

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using Vector2i = IVector2<int>;

  static_assert(sizeof(Vector2i) == 8 && std::is_trivially_copyable_v<Vector2i>);
} // namespace moho::math
