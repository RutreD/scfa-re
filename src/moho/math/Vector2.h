// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// It stays scalar: two lanes cost more in register moves than they save, and
// the compiler pairs the operations itself. Comparisons are bitwise (memcmp).

#include <cmath>
#include <compare>
#include <cstring>
#include <type_traits>

#include "moho/math/IVector2.h" // Vector2i comes with the float vector, as it always has
#include "moho/math/Scalar.h"
#include "platform/NanSign.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Real>
  struct Vector2
  {
    Real x{};
    Real y{};

    constexpr Vector2() noexcept = default;
    constexpr Vector2(
      const Real fx,
      const Real fy
    ) noexcept
      : x(fx)
      , y(fy)
    {}
    constexpr explicit Vector2(
      const Real* const tuple
    ) noexcept
      : x(tuple[0])
      , y(tuple[1])
    {}

    // ------------------------------------------------------------ access
    [[nodiscard]] constexpr Real operator[](
      const int i
    ) const noexcept
    {
      return i == 0 ? x : y;
    }
    [[nodiscard]] constexpr Real& operator[](
      const int i
    ) noexcept
    {
      return i == 0 ? x : y;
    }
    [[nodiscard]] Real* data() noexcept
    {
      return reinterpret_cast<Real*>(this);
    }
    [[nodiscard]] const Real* data() const noexcept
    {
      return reinterpret_cast<const Real*>(this);
    }
    [[nodiscard]] constexpr Real X() const noexcept
    {
      return x;
    }
    [[nodiscard]] constexpr Real& X() noexcept
    {
      return x;
    }
    [[nodiscard]] constexpr Real Y() const noexcept
    {
      return y;
    }
    [[nodiscard]] constexpr Real& Y() noexcept
    {
      return y;
    }

    // -------------------------------------------------------- comparison
    [[nodiscard]] bool operator==(
      const Vector2& v
    ) const noexcept
    {
      return std::memcmp(this, &v, sizeof(Vector2)) == 0;
    }
    [[nodiscard]] std::strong_ordering operator<=>(
      const Vector2& v
    ) const noexcept
    {
      return std::memcmp(this, &v, sizeof(Vector2)) <=> 0;
    }

    // -------------------------------------------------------- arithmetic
    [[nodiscard]] constexpr Vector2 operator+(
      const Vector2& v
    ) const noexcept
    {
      return Vector2(x + v.x, y + v.y);
    }
    [[nodiscard]] constexpr Vector2 operator-(
      const Vector2& v
    ) const noexcept
    {
      return Vector2(x - v.x, y - v.y);
    }
    /**
     * `s * component`, the scalar first.
     */
    [[nodiscard]] constexpr Vector2 operator*(
      const Real s
    ) const noexcept
    {
      return Vector2(s * x, s * y);
    }
    [[nodiscard]] friend constexpr Vector2 operator*(
      const Real s,
      const Vector2& v
    ) noexcept
    {
      return Vector2(s * v.x, s * v.y);
    }
    /**
     * Multiplies by `1 / s`; both components FLT_MAX when `s` is zero.
     */
    [[nodiscard]] constexpr Vector2 operator/(
      const Real s
    ) const noexcept
    {
      if (s != Real(0)) {
        const Real inv = Real(1) / s;
        return Vector2(inv * x, inv * y);
      }
      return Vector2(kMaxReal<Real>, kMaxReal<Real>);
    }
    [[nodiscard]] constexpr Vector2 operator-() const noexcept
    {
      return Vector2(platform::Minus(x), platform::Minus(y));
    }

    constexpr Vector2& operator+=(
      const Vector2& v
    ) noexcept
    {
      x += v.x;
      y += v.y;
      return *this;
    }
    constexpr Vector2& operator-=(
      const Vector2& v
    ) noexcept
    {
      x -= v.x;
      y -= v.y;
      return *this;
    }
    /**
     * `component * s`, the component first.
     */
    constexpr Vector2& operator*=(
      const Real s
    ) noexcept
    {
      x *= s;
      y *= s;
      return *this;
    }
    constexpr Vector2& operator/=(
      const Real s
    ) noexcept
    {
      if (s != Real(0)) {
        const Real inv = Real(1) / s;
        x *= inv;
        y *= inv;
      } else {
        x = y = kMaxReal<Real>;
      }
      return *this;
    }

    // --------------------------------------------------------- products
    [[nodiscard]] Real Length() const noexcept
    {
      return Sqrt(x * x + y * y);
    }
    [[nodiscard]] constexpr Real SquaredLength() const noexcept
    {
      return x * x + y * y;
    }
    [[nodiscard]] constexpr Real Dot(
      const Vector2& v
    ) const noexcept
    {
      return x * v.x + y * v.y;
    }
    /**
     * Scales to unit length and returns the old length; above the zero tolerance only, else zeroes.
     */
    Real Normalize() noexcept
    {
      Real length = Length();
      if (length > kZeroTolerance<Real>) {
        const Real inv = Real(1) / length;
        x *= inv;
        y *= inv;
      } else {
        length = Real(0);
        x = y = Real(0);
      }
      return length;
    }
    /**
     * (y, -x).
     */
    [[nodiscard]] constexpr Vector2 Perp() const noexcept
    {
      return Vector2(y, -x);
    }
    [[nodiscard]] Vector2 UnitPerp() const noexcept
    {
      Vector2 p(y, -x);
      p.Normalize();
      return p;
    }
    /**
     * x * v.y - y * v.x.
     */
    [[nodiscard]] constexpr Real DotPerp(
      const Vector2& v
    ) const noexcept
    {
      return x * v.y - y * v.x;
    }

    // ---------------------------------------------- engine-side helpers
    // Their square roots are float sqrt (std::sqrt(float)), unlike Length() above.
    [[nodiscard]] static constexpr Vector2 Zero() noexcept
    {
      return Vector2();
    }
    [[nodiscard]] static constexpr Real Dot(
      const Vector2& a,
      const Vector2& b
    ) noexcept
    {
      return a.Dot(b);
    }
    [[nodiscard]] static constexpr Real LengthSq(
      const Vector2& v
    ) noexcept
    {
      return v.SquaredLength();
    }
    [[nodiscard]] static Real Length(
      const Vector2& v
    ) noexcept
    {
      return std::sqrt(LengthSq(v));
    }
    [[nodiscard]] static Vector2 NormalizeOrZero(
      const Vector2& v,
      const Real minLenSq = Real(1e-6)
    ) noexcept
    {
      const Real lenSq = LengthSq(v);
      if (lenSq <= minLenSq) {
        return Zero();
      }
      const Real inv = Real(1) / std::sqrt(lenSq);
      return Vector2(v.x * inv, v.y * inv);
    }

    static const Vector2 ZERO;

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  template <class Real>
  inline constexpr Vector2<Real> Vector2<Real>::ZERO{};

  using Vector2f = Vector2<float>;
  using Vector2d = Vector2<double>;

  static_assert(sizeof(Vector2f) == 8 && std::is_standard_layout_v<Vector2f> && std::is_trivially_copyable_v<Vector2f>);
} // namespace moho::math
