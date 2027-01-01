// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The engine's quaternion, x, y, z (16 bytes).
//
// The lane-wise operations and the product run as SIMD at run time
// (moho/math/Simd.h, exact per lane: four products per lane) and as scalar code
// in constant evaluation.

#include <bit>
#include <cmath>
#include <compare>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "moho/math/Scalar.h"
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
  struct Quaternion
  {
    Real w{};
    Real x{};
    Real y{};
    Real z{};

    static constexpr bool kSimd = std::is_same_v<Real, float>;

    constexpr Quaternion() noexcept = default;
    constexpr Quaternion(
      const Real fw,
      const Real fx,
      const Real fy,
      const Real fz
    ) noexcept
      : w(fw)
      , x(fx)
      , y(fy)
      , z(fz)
    {}
    /**
     * The rotation by `angle` radians about the unit `axis` (FromAxisAngle).
     */
    Quaternion(
      const Vector3<Real>& axis,
      const Real angle
    ) noexcept
    {
      FromAxisAngle(axis, angle);
    }

    // ------------------------------------------------------------ access
    [[nodiscard]] constexpr Real operator[](
      const int i
    ) const noexcept
    {
      if consteval {
        return i == 0 ? w : (i == 1 ? x : (i == 2 ? y : z));
      } else {
        return data()[i];
      }
    }
    [[nodiscard]] constexpr Real& operator[](
      const int i
    ) noexcept
    {
      if consteval {
        return i == 0 ? w : (i == 1 ? x : (i == 2 ? y : z));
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
    [[nodiscard]] constexpr Real W() const noexcept
    {
      return w;
    }
    [[nodiscard]] constexpr Real& W() noexcept
    {
      return w;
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
     * Bitwise, as memcmp.
     */
    [[nodiscard]] bool operator==(
      const Quaternion& q
    ) const noexcept
    {
      return std::memcmp(this, &q, sizeof(Quaternion)) == 0;
    }
    [[nodiscard]] std::strong_ordering operator<=>(
      const Quaternion& q
    ) const noexcept
    {
      return std::memcmp(this, &q, sizeof(Quaternion)) <=> 0;
    }

    // -------------------------------------------------------- arithmetic
    [[nodiscard]] constexpr Quaternion operator+(
      const Quaternion& q
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Add(Lanes(), q.Lanes()));
        }
      }
      return Quaternion(w + q.w, x + q.x, y + q.y, z + q.z);
    }
    [[nodiscard]] constexpr Quaternion operator-(
      const Quaternion& q
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Sub(Lanes(), q.Lanes()));
        }
      }
      return Quaternion(w - q.w, x - q.x, y - q.y, z - q.z);
    }
    /**
     * Hamilton product (not commutative).
     */
    [[nodiscard]] constexpr Quaternion operator*(
      const Quaternion& q
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          // lane w: ((w*q.w - x*q.x) - y*q.y) - z*q.z
          // lane x: ((w*q.x + x*q.w) + y*q.z) - z*q.y
          // lane y: ((w*q.y + y*q.w) + z*q.x) - x*q.z
          // lane z: ((w*q.z + z*q.w) + x*q.y) - y*q.x
          const simd::Float4 a = Lanes();
          const simd::Float4 b = q.Lanes();
          const simd::Float4 t1 = simd::Mul(simd::Shuffle<0, 0, 0, 0>(a, a), b);
          const simd::Float4 t2 = simd::Mul(simd::Shuffle<1, 1, 2, 3>(a, a), simd::Shuffle<1, 0, 0, 0>(b, b));
          const simd::Float4 t3 = simd::Mul(simd::Shuffle<2, 2, 3, 1>(a, a), simd::Shuffle<2, 3, 1, 2>(b, b));
          const simd::Float4 t4 = simd::Mul(simd::Shuffle<3, 3, 1, 2>(a, a), simd::Shuffle<3, 2, 3, 1>(b, b));
          simd::Float4 r = simd::BlendLane0(simd::Sub(t1, t2), simd::Add(t1, t2));
          r = simd::BlendLane0(simd::Sub(r, t3), simd::Add(r, t3));
          return FromLanes(simd::Sub(r, t4));
        }
      }
      return Quaternion(
        w * q.w - x * q.x - y * q.y - z * q.z,
        w * q.x + x * q.w + y * q.z - z * q.y,
        w * q.y + y * q.w + z * q.x - x * q.z,
        w * q.z + z * q.w + x * q.y - y * q.x
      );
    }
    /**
     * `s * component`, the scalar first.
     */
    [[nodiscard]] constexpr Quaternion operator*(
      const Real s
    ) const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Mul(simd::Splat(s), Lanes()));
        }
      }
      return Quaternion(s * w, s * x, s * y, s * z);
    }
    [[nodiscard]] friend constexpr Quaternion operator*(
      const Real s,
      const Quaternion& q
    ) noexcept
    {
      return q * s;
    }
    /**
     * Multiplies by `1 / s`; all components FLT_MAX when `s` is zero.
     */
    [[nodiscard]] constexpr Quaternion operator/(
      const Real s
    ) const noexcept
    {
      if (s != Real(0)) {
        return *this * (Real(1) / s);
      }
      return Quaternion(kMaxReal<Real>, kMaxReal<Real>, kMaxReal<Real>, kMaxReal<Real>);
    }
    [[nodiscard]] constexpr Quaternion operator-() const noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return FromLanes(simd::Neg(Lanes()));
        }
      }
      return Quaternion(platform::Minus(w), platform::Minus(x), platform::Minus(y), platform::Minus(z));
    }

    constexpr Quaternion& operator+=(
      const Quaternion& q
    ) noexcept
    {
      return *this = *this + q;
    }
    constexpr Quaternion& operator-=(
      const Quaternion& q
    ) noexcept
    {
      return *this = *this - q;
    }
    /**
     * `component * s`, the component first.
     */
    constexpr Quaternion& operator*=(
      const Real s
    ) noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          return *this = FromLanes(simd::Mul(Lanes(), simd::Splat(s)));
        }
      }
      w *= s;
      x *= s;
      y *= s;
      z *= s;
      return *this;
    }
    constexpr Quaternion& operator/=(
      const Real s
    ) noexcept
    {
      if (s != Real(0)) {
        return *this *= Real(1) / s;
      }
      w = x = y = z = kMaxReal<Real>;
      return *this;
    }

    // ------------------------------------------------------------ norms
    [[nodiscard]] Real Length() const noexcept
    {
      return Sqrt(w * w + x * x + y * y + z * z);
    }
    [[nodiscard]] constexpr Real SquaredLength() const noexcept
    {
      return w * w + x * x + y * y + z * z;
    }
    [[nodiscard]] constexpr Real Dot(
      const Quaternion& q
    ) const noexcept
    {
      Real dot = Real(0);
      dot += w * q.w;
      dot += x * q.x;
      dot += y * q.y;
      dot += z * q.z;
      return dot;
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
        w = x = y = z = Real(0);
      }
      return length;
    }
    /**
     * Conjugate over the squared norm (accumulated from +0); zero when the norm isn't positive.
     */
    [[nodiscard]] constexpr Quaternion Inverse() const noexcept
    {
      Real norm = Real(0);
      norm += w * w;
      norm += x * x;
      norm += y * y;
      norm += z * z;
      if (norm > Real(0)) {
        const Real inv = Real(1) / norm;
        return Quaternion(w * inv, platform::Minus(x) * inv, platform::Minus(y) * inv, platform::Minus(z) * inv);
      }
      return Quaternion();
    }
    [[nodiscard]] constexpr Quaternion Conjugate() const noexcept
    {
      return Quaternion(w, platform::Minus(x), platform::Minus(y), platform::Minus(z));
    }

    // --------------------------------------------------------- rotation

    /**
     * The rotation matrix, row-major (m[row][column])
     * ToRotationMatrix: the doubled components first, then their products.
     */
    constexpr void ToRotationMatrix(
      Real m[3][3]
    ) const noexcept
    {
      const Real tx = Real(2) * x;
      const Real ty = Real(2) * y;
      const Real tz = Real(2) * z;
      const Real twx = tx * w;
      const Real twy = ty * w;
      const Real twz = tz * w;
      const Real txx = tx * x;
      const Real txy = ty * x;
      const Real txz = tz * x;
      const Real tyy = ty * y;
      const Real tyz = tz * y;
      const Real tzz = tz * z;
      m[0][0] = Real(1) - (tyy + tzz);
      m[0][1] = txy - twz;
      m[0][2] = txz + twy;
      m[1][0] = txy + twz;
      m[1][1] = Real(1) - (txx + tzz);
      m[1][2] = tyz - twx;
      m[2][0] = txz - twy;
      m[2][1] = tyz + twx;
      m[2][2] = Real(1) - (txx + tyy);
    }
    /**
     * `v` rotated by this unit quaternion: the rotation matrix times `v`.
     */
    [[nodiscard]] constexpr Vector3<Real> Rotate(
      const Vector3<Real>& v
    ) const noexcept
    {
      Real m[3][3]{};
      ToRotationMatrix(m);
      Vector3<Real> out;
      for (int row = 0; row < 3; ++row) {
        Real sum = Real(0);
        sum += m[row][0] * v.x;
        sum += m[row][1] * v.y;
        sum += m[row][2] * v.z;
        out[row] = sum;
      }
      return out;
    }
    /**
     * cos(angle/2) + sin(angle/2) * axis, through double sin/cos. `axis` must be unit length.
     */
    Quaternion& FromAxisAngle(
      const Vector3<Real>& axis,
      const Real angle
    ) noexcept
    {
      const Real half = Real(0.5) * angle;
      const Real s = Sin(half);
      w = Cos(half);
      x = s * axis.x;
      y = s * axis.y;
      z = s * axis.z;
      return *this;
    }
    Quaternion& Slerp(
      const Real t,
      const Quaternion& p,
      const Quaternion& q
    ) noexcept
    {
      const Real cosAngle = p.Dot(q);
      const Real angle = ACos(cosAngle);
      if (FAbs(angle) >= kZeroTolerance<Real>) {
        const Real invSin = Real(1) / Sin(angle);
        const Real coeff0 = Sin((Real(1) - t) * angle) * invSin;
        const Real coeff1 = Sin(t * angle) * invSin;
        *this = coeff0 * p + coeff1 * q;
      } else {
        *this = p;
      }
      return *this;
    }

    /**
     * The engine's own static forms. Their sqrt, sin, cos and acos are the float functions (std::sqrt(float), ...),
     * unlike the members above.
     */
    [[nodiscard]] static constexpr Quaternion Identity() noexcept
    {
      return Quaternion(Real(1), Real(0), Real(0), Real(0));
    }
    [[nodiscard]] static constexpr Real LengthSq(
      const Quaternion& q
    ) noexcept
    {
      return q.SquaredLength();
    }
    [[nodiscard]] static Real Length(
      const Quaternion& q
    ) noexcept
    {
      return std::sqrt(LengthSq(q));
    }
    [[nodiscard]] static constexpr Real Dot(
      const Quaternion& a,
      const Quaternion& b
    ) noexcept
    {
      return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    }
    [[nodiscard]] static constexpr Quaternion Conjugate(
      const Quaternion& q
    ) noexcept
    {
      return q.Conjugate();
    }
    /**
     * Conjugate over the squared norm; the identity for a zero quaternion.
     */
    [[nodiscard]] static constexpr Quaternion Inverse(
      const Quaternion& q
    ) noexcept
    {
      const Real lsq = LengthSq(q);
      if (lsq == Real(0)) {
        return Identity();
      }
      const Real inv = Real(1) / lsq;
      return Quaternion(q.w * inv, platform::Minus(q.x) * inv, platform::Minus(q.y) * inv, platform::Minus(q.z) * inv);
    }
    /**
     * Hamilton product with the engine's term order (see the file comment).
     */
    [[nodiscard]] static constexpr Quaternion Multiply(
      const Quaternion& a,
      const Quaternion& b
    ) noexcept
    {
      if constexpr (kSimd) {
        if !consteval {
          // lane w: ((a.w*b.w - a.x*b.x) - a.y*b.y) - a.z*b.z
          // lane x: ((a.w*b.x + a.x*b.w) + a.y*b.z) - a.z*b.y
          // lane y: ((a.w*b.y - a.x*b.z) + a.y*b.w) + a.z*b.x
          // lane z: ((a.w*b.z + a.x*b.y) - a.y*b.x) + a.z*b.w
          constexpr float kOn = std::bit_cast<float>(0xFFFFFFFFu);
          alignas(16) static constexpr float kSub1[4] = {kOn, 0.0f, kOn, 0.0f};
          alignas(16) static constexpr float kSub2[4] = {kOn, 0.0f, 0.0f, kOn};
          alignas(16) static constexpr float kSub3[4] = {kOn, kOn, 0.0f, 0.0f};
          const simd::Float4 va = a.Lanes();
          const simd::Float4 vb = b.Lanes();
          const simd::Float4 t1 = simd::Mul(simd::Shuffle<0, 0, 0, 0>(va, va), vb);
          const simd::Float4 t2 = simd::Mul(simd::Shuffle<1, 1, 1, 1>(va, va), simd::Shuffle<1, 0, 3, 2>(vb, vb));
          const simd::Float4 t3 = simd::Mul(simd::Shuffle<2, 2, 2, 2>(va, va), simd::Shuffle<2, 3, 0, 1>(vb, vb));
          const simd::Float4 t4 = simd::Mul(simd::Shuffle<3, 3, 3, 3>(va, va), simd::Shuffle<3, 2, 1, 0>(vb, vb));
          simd::Float4 r = simd::Select(simd::Load4(kSub1), simd::Sub(t1, t2), simd::Add(t1, t2));
          r = simd::Select(simd::Load4(kSub2), simd::Sub(r, t3), simd::Add(r, t3));
          r = simd::Select(simd::Load4(kSub3), simd::Sub(r, t4), simd::Add(r, t4));
          return FromLanes(r);
        }
      }
      return Quaternion(
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
      );
    }
    [[nodiscard]] static Quaternion MakeFromAxisAngle(
      const Vector3<Real>& axis,
      const Real angle
    ) noexcept
    {
      const Real half = angle * Real(0.5);
      const Real s = std::sin(half);
      const Real c = std::cos(half);
      return Quaternion(c, axis.x * s, axis.y * s, axis.z * s);
    }
    [[nodiscard]] static Quaternion FromEulerXYZ(
      const Real roll,
      const Real pitch,
      const Real yaw
    ) noexcept
    {
      const Real cx = std::cos(roll * Real(0.5));
      const Real sx = std::sin(roll * Real(0.5));
      const Real cy = std::cos(pitch * Real(0.5));
      const Real sy = std::sin(pitch * Real(0.5));
      const Real cz = std::cos(yaw * Real(0.5));
      const Real sz = std::sin(yaw * Real(0.5));
      return Quaternion(
        cz * cy * cx + sz * sy * sx,
        cz * cy * sx - sz * sy * cx,
        cz * sy * cx + sz * cy * sx,
        sz * cy * cx - cz * sy * sx
      );
    }
    /**
     * Normalised linear interpolation along the shorter arc; the identity when the result is near zero.
     */
    [[nodiscard]] static Quaternion Nlerp(
      const Quaternion& a,
      const Quaternion& b,
      const Real t
    ) noexcept
    {
      const Quaternion q1 = a;
      Quaternion q2 = b;
      if (Dot(q1, q2) < Real(0)) {
        q2 = Quaternion(platform::Minus(q2.w), platform::Minus(q2.x), platform::Minus(q2.y), platform::Minus(q2.z));
      }
      Quaternion out(
        q1.w + (q2.w - q1.w) * t, q1.x + (q2.x - q1.x) * t, q1.y + (q2.y - q1.y) * t, q1.z + (q2.z - q1.z) * t
      );
      const Real len = Length(out);
      if (len > Real(1e-6)) {
        const Real inv = Real(1) / len;
        out = Quaternion(out.w * inv, out.x * inv, out.y * inv, out.z * inv);
      } else {
        out = Identity();
      }
      return out;
    }
    /**
     * Rotation matrix, row-major: m[row][column].
     */
    constexpr void ToMat3(
      Real m[3][3]
    ) const noexcept
    {
      const Real xx = x + x, yy = y + y, zz = z + z;
      const Real xy = x * yy, xz = x * zz, yz = y * zz;
      const Real wx = w * xx, wy = w * yy, wz = w * zz;
      const Real xx2 = x * xx, yy2 = y * yy, zz2 = z * zz;
      m[0][0] = Real(1) - (yy2 + zz2);
      m[0][1] = xy - wz;
      m[0][2] = xz + wy;
      m[1][0] = xy + wz;
      m[1][1] = Real(1) - (xx2 + zz2);
      m[1][2] = yz - wx;
      m[2][0] = xz - wy;
      m[2][1] = yz + wx;
      m[2][2] = Real(1) - (xx2 + yy2);
    }
    /**
     * Spherical interpolation of the normalised inputs along the shorter arc; Nlerp when they are within `eps`.
     */
    [[nodiscard]] static Quaternion Slerp(
      const Quaternion& a,
      const Quaternion& b,
      const Real t,
      const Real eps = Real(1e-5)
    ) noexcept
    {
      Quaternion q1 = a;
      Quaternion q2 = b;
      const Real l1 = Length(q1);
      if (l1 > eps) {
        const Real inv = Real(1) / l1;
        q1 = Quaternion(q1.w * inv, q1.x * inv, q1.y * inv, q1.z * inv);
      }
      const Real l2 = Length(q2);
      if (l2 > eps) {
        const Real inv = Real(1) / l2;
        q2 = Quaternion(q2.w * inv, q2.x * inv, q2.y * inv, q2.z * inv);
      }
      Real cosTheta = Dot(q1, q2);
      if (cosTheta < Real(0)) {
        q2 = Quaternion(platform::Minus(q2.w), platform::Minus(q2.x), platform::Minus(q2.y), platform::Minus(q2.z));
        cosTheta = platform::Minus(cosTheta);
      }
      if (cosTheta > Real(1) - eps) {
        return Nlerp(q1, q2, t);
      }
      const Real theta = std::acos(cosTheta);
      const Real s = std::sin(theta);
      const Real w1 = std::sin((Real(1) - t) * theta) / s;
      const Real w2 = std::sin(t * theta) / s;
      Quaternion out(q1.w * w1 + q2.w * w2, q1.x * w1 + q2.x * w2, q1.y * w1 + q2.y * w2, q1.z * w1 + q2.z * w2);
      const Real len = Length(out);
      if (len > eps) {
        const Real inv = Real(1) / len;
        out = Quaternion(out.w * inv, out.x * inv, out.y * inv, out.z * inv);
      }
      return out;
    }

    static const Quaternion IDENTITY;
    static const Quaternion ZERO;

    /**
     * Reflection (moho/math/MathReflection.cpp).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    [[nodiscard]] simd::Float4 Lanes() const noexcept
    {
      return simd::Load4(reinterpret_cast<const float*>(this));
    }
    [[nodiscard]] static Quaternion FromLanes(
      const simd::Float4 lanes
    ) noexcept
    {
      Quaternion r;
      simd::Store4(reinterpret_cast<float*>(&r), lanes);
      return r;
    }
  };

  template <class Real>
  inline constexpr Quaternion<Real> Quaternion<Real>::IDENTITY{Real(1), Real(0), Real(0), Real(0)};
  template <class Real>
  inline constexpr Quaternion<Real> Quaternion<Real>::ZERO{};

  using Quaternionf = Quaternion<float>;
  using Quaterniond = Quaternion<double>;

  static_assert(
    sizeof(Quaternionf) == 16 && std::is_standard_layout_v<Quaternionf> && std::is_trivially_copyable_v<Quaternionf>
  );

  /**
   * `quat`'s rotation matrix (ToMat3) times `vec`, into `dest`; returns `dest` (null stays null).
   */
  inline Vector3f* MultiplyQuaternionVector(
    Vector3f* const dest,
    const Vector3f& vec,
    const Quaternionf& quat
  ) noexcept
  {
    if (dest == nullptr) {
      return nullptr;
    }
    float m[3][3]{};
    quat.ToMat3(m);
    dest->x = vec.x * m[0][0] + vec.y * m[0][1] + vec.z * m[0][2];
    dest->y = vec.x * m[1][0] + vec.y * m[1][1] + vec.z * m[1][2];
    dest->z = vec.x * m[2][0] + vec.y * m[2][1] + vec.z * m[2][2];
    return dest;
  }
} // namespace moho::math

// What a sum, a file or a message takes of it is turned word by word (platform/NanSign.h).
template <>
inline constexpr bool platform::kFloatsAlone<moho::math::Quaternion<float>> = true;
