// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The lane-wise operations (+, -, scaling, negation) run as SIMD at run time
// (moho/math/Simd.h, exact per lane) and as scalar code in constant evaluation.
// Comparisons are bitwise (memcmp), a NaN equals itself.

#include <cmath>
#include <compare>
#include <cstring>
#include <limits>
#include <type_traits>

#include "moho/math/IVector3.h" // Vector3i comes with the float vector, as it always has
#include "moho/math/Scalar.h"
#include "moho/math/Simd.h"
#include "platform/NanSign.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho::math
{
  template <class Real>
  struct Vector3
  {
    Real x{};
    Real y{};
    Real z{};

    static constexpr bool kSimd = std::is_same_v<Real, float>;

    constexpr Vector3() noexcept = default;
    constexpr Vector3(
      const Real fx,
      const Real fy,
      const Real fz
    ) noexcept
      : x(fx)
      , y(fy)
      , z(fz)
    {}
    constexpr explicit Vector3(
      const Real* const tuple
    ) noexcept
      : x(tuple[0])
      , y(tuple[1])
      , z(tuple[2])
    {}

    // ------------------------------------------------------------ access
    [[nodiscard]] constexpr Real operator[](
      const int i
    ) const noexcept
    {
      if consteval {
        return i == 0 ? x : (i == 1 ? y : z);
      } else {
        return data()[i];
      }
    }
    [[nodiscard]] constexpr Real& operator[](
      const int i
    ) noexcept
    {
      if consteval {
        return i == 0 ? x : (i == 1 ? y : z);
      } else {
        return data()[i];
      }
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
    [[nodiscard]] constexpr Real Z() const noexcept
    {
      return z;
    }
    [[nodiscard]] constexpr Real& Z() noexcept
    {
      return z;
    }

    // -------------------------------------------------------- comparison

    /**
     * Bitwise, as memcmp: +0 != -0, and a NaN equals the same NaN.
     */
    [[nodiscard]] bool operator==(
      const Vector3& v
    ) const noexcept
    {
      return std::memcmp(this, &v, sizeof(Vector3)) == 0;
    }
    /**
     * memcmp's byte order: an arbitrary but fixed total order, for sorted containers.
     */
    [[nodiscard]] std::strong_ordering operator<=>(
      const Vector3& v
    ) const noexcept
    {
      return std::memcmp(this, &v, sizeof(Vector3)) <=> 0;
    }

    // -------------------------------------------------------- arithmetic
    [[nodiscard]] constexpr Vector3 operator+(
      const Vector3& v
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Add(Lanes(), v.Lanes()));
        }
      }
      return Vector3(x + v.x, y + v.y, z + v.z);
    }
    [[nodiscard]] constexpr Vector3 operator-(
      const Vector3& v
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Sub(Lanes(), v.Lanes()));
        }
      }
      return Vector3(x - v.x, y - v.y, z - v.z);
    }
    /**
     * `s * component`, the scalar first.
     */
    [[nodiscard]] constexpr Vector3 operator*(
      const Real s
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Mul(simd::Splat(s), Lanes()));
        }
      }
      return Vector3(s * x, s * y, s * z);
    }
    [[nodiscard]] friend constexpr Vector3 operator*(
      const Real s,
      const Vector3& v
    ) noexcept
    {
      return v * s;
    }
    /**
     * Multiplies by `1 / s`; all components FLT_MAX when `s` is zero.
     */
    [[nodiscard]] constexpr Vector3 operator/(
      const Real s
    ) const noexcept
    {
      if (s != Real(0)) {
        return *this * (Real(1) / s);
      }
      return Vector3(kMaxReal<Real>, kMaxReal<Real>, kMaxReal<Real>);
    }
    [[nodiscard]] constexpr Vector3 operator-() const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Neg(Lanes()));
        }
      }
      return Vector3(platform::Minus(x), platform::Minus(y), platform::Minus(z));
    }

    constexpr Vector3& operator+=(
      const Vector3& v
    ) noexcept
    {
      return *this = *this + v;
    }
    constexpr Vector3& operator-=(
      const Vector3& v
    ) noexcept
    {
      return *this = *this - v;
    }
    /**
     * `component * s`, the component first.
     */
    constexpr Vector3& operator*=(
      const Real s
    ) noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return *this = FromLanes(simd::Mul(Lanes(), simd::Splat(s)));
        }
      }
      x *= s;
      y *= s;
      z *= s;
      return *this;
    }
    constexpr Vector3& operator/=(
      const Real s
    ) noexcept
    {
      if (s != Real(0)) {
        return *this *= Real(1) / s;
      }
      x = y = z = kMaxReal<Real>;
      return *this;
    }

    // --------------------------------------------------------- products
    [[nodiscard]] Real Length() const noexcept
    {
      return Sqrt(x * x + y * y + z * z);
    }
    [[nodiscard]] constexpr Real SquaredLength() const noexcept
    {
      return x * x + y * y + z * z;
    }
    [[nodiscard]] constexpr Real Dot(
      const Vector3& v
    ) const noexcept
    {
      return x * v.x + y * v.y + z * v.z;
    }
    /**
     * Scales to unit length and returns the old length; above the zero tolerance only, else zeroes.
     */
    Real Normalize() noexcept
    {
      Real length = Length();
      if (length > kZeroTolerance<Real>) {
        *this *= Real(1) / length;
      } else {
        length = Real(0);
        x = y = z = Real(0);
      }
      return length;
    }
    /**
     * Right-handed cross product.
     */
    [[nodiscard]] constexpr Vector3 Cross(
      const Vector3& v
    ) const noexcept
    {
      return Vector3(y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x);
    }
    [[nodiscard]] Vector3 UnitCross(
      const Vector3& v
    ) const noexcept
    {
      Vector3 c = Cross(v);
      c.Normalize();
      return c;
    }

    /**
     * Static forms the engine's code calls. Their square roots are float sqrt (std::sqrt(float)), unlike Length()
     * above.
     */
    [[nodiscard]] static constexpr Vector3 Zero() noexcept
    {
      return Vector3();
    }
    [[nodiscard]] static constexpr Vector3 NaN() noexcept
    {
      constexpr auto qnan = static_cast<Real>(platform::kPositiveNaN);
      return Vector3(qnan, qnan, qnan);
    }
    [[nodiscard]] static constexpr Vector3 Add(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      return a + b;
    }
    [[nodiscard]] static constexpr Vector3 Sub(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      return a - b;
    }
    /**
     * `component * s`.
     */
    [[nodiscard]] static constexpr Vector3 Scale(
      const Vector3& v,
      const Real s
    ) noexcept
    {
      return Vector3(v.x * s, v.y * s, v.z * s);
    }
    [[nodiscard]] static constexpr Real Dot(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      return a.Dot(b);
    }
    [[nodiscard]] static constexpr Vector3 Cross(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      return a.Cross(b);
    }
    [[nodiscard]] static constexpr Real LengthSq(
      const Vector3& v
    ) noexcept
    {
      return v.SquaredLength();
    }
    [[nodiscard]] static Real Length(
      const Vector3& v
    ) noexcept
    {
      return std::sqrt(LengthSq(v));
    }
    /**
     * Unit length when longer than `eps`, else zero; returns the old length (0 when zeroed).
     */
    static Real Normalize(
      Vector3& v,
      const Real eps = Real(1e-6)
    ) noexcept
    {
      const Real len = Length(v);
      if (!(len > eps)) {
        v.x = v.y = v.z = Real(0);
        return Real(0);
      }
      const Real inv = Real(1) / len;
      v.x *= inv;
      v.y *= inv;
      v.z *= inv;
      return len;
    }
    static Real Normalize(
      Vector3* const v,
      const Real eps = Real(1e-6)
    ) noexcept
    {
      if (v == nullptr) {
        return Real(0);
      }
      return Normalize(*v, eps);
    }
    [[nodiscard]] static Vector3 NormalizeOrZero(
      const Vector3& v,
      const Real minLenSq = Real(1e-6)
    ) noexcept
    {
      if (LengthSq(v) <= minLenSq) {
        return Zero();
      }
      Vector3 out = v;
      Normalize(out);
      return out;
    }
    static Vector3* NormalizeInto(
      const Vector3& source,
      Vector3* const dest,
      const Real eps = Real(1e-6)
    ) noexcept
    {
      if (dest == nullptr) {
        return nullptr;
      }
      const Real len = Length(source);
      if (len > eps) {
        const Real inv = Real(1) / len;
        *dest = Vector3(source.x * inv, source.y * inv, source.z * inv);
      } else {
        *dest = Zero();
      }
      return dest;
    }
    [[nodiscard]] static constexpr Real DistanceSq3D(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      const Real dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
      return dx * dx + dy * dy + dz * dz;
    }
    [[nodiscard]] static constexpr Real DistanceSqXZ(
      const Vector3& a,
      const Vector3& b
    ) noexcept
    {
      const Real dx = a.x - b.x, dz = a.z - b.z;
      return dx * dx + dz * dz;
    }
    /**
     * Scales down to `maxLen` when longer; vectors within `eps` of zero are left alone.
     */
    static void LimitLengthTo(
      Vector3& v,
      const Real maxLen,
      const Real eps = Real(1e-6)
    ) noexcept
    {
      const Real lenSq = LengthSq(v);
      if (lenSq <= (maxLen * maxLen) || lenSq <= (eps * eps)) {
        return;
      }
      const Real scale = maxLen / std::sqrt(lenSq);
      v.x *= scale;
      v.y *= scale;
      v.z *= scale;
    }
    void LimitLengthTo(
      const Real maxLen,
      const Real eps = Real(1e-6)
    ) noexcept
    {
      LimitLengthTo(*this, maxLen, eps);
    }
    [[nodiscard]] static bool IsntNaN(
      const Vector3* const v
    ) noexcept
    {
      return v != nullptr && !std::isnan(v->x) && !std::isnan(v->y) && !std::isnan(v->z);
    }
    [[nodiscard]] static bool IsntNaN(
      const Vector3& v
    ) noexcept
    {
      return IsntNaN(&v);
    }
    [[nodiscard]] bool IsntNaN() const noexcept
    {
      return IsntNaN(this);
    }
    [[nodiscard]] static bool IsInvalid(
      const Vector3& v
    ) noexcept
    {
      return !IsntNaN(v);
    }
    /**
     * True when the vectors differ by more than `eps` in any component (or exactly one is null).
     */
    [[nodiscard]] static bool Compare(
      const Vector3* const lhs,
      const Vector3* const rhs,
      const Real eps = Real(1e-5)
    ) noexcept
    {
      if (lhs == nullptr || rhs == nullptr) {
        return lhs != rhs;
      }
      return platform::Abs(lhs->x - rhs->x) > eps || platform::Abs(lhs->y - rhs->y) > eps ||
        platform::Abs(lhs->z - rhs->z) > eps;
    }

    static const Vector3 ZERO;

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    [[nodiscard]] simd::Float4 Lanes() const noexcept
    {
      return simd::Load3(reinterpret_cast<const float*>(this));
    }
    [[nodiscard]] static Vector3 FromLanes(
      const simd::Float4 lanes
    ) noexcept
    {
      Vector3 r;
      simd::Store3(reinterpret_cast<float*>(&r), lanes);
      return r;
    }
  };

  template <class Real>
  inline constexpr Vector3<Real> Vector3<Real>::ZERO{};

  using Vector3f = Vector3<float>;
  using Vector3d = Vector3<double>;

  static_assert(
    sizeof(Vector3f) == 12 && std::is_standard_layout_v<Vector3f> && std::is_trivially_copyable_v<Vector3f>
  );

  [[nodiscard]] inline bool Vector3fIsntNaN(
    const Vector3f* const value
  ) noexcept
  {
    return Vector3f::IsntNaN(value);
  }

  /**
   * Float sqrt (std::sqrt(float)).
   */
  [[nodiscard]] inline float SqrtfBinary(
    const float value
  ) noexcept
  {
    return std::sqrt(value);
  }
} // namespace moho::math

// What a sum, a file or a message takes of it is turned word by word (platform/NanSign.h).
template <>
inline constexpr bool platform::kFloatsAlone<moho::math::Vector3<float>> = true;
