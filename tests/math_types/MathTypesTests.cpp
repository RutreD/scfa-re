// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Golden tests of the engine's geometry types (src/moho/math: vectors,
// quaternions, boxes, spheres, circles, planes, lines, segments, the scalar
// helpers and the geometry queries).
//
// Every case below ran on fixed edge inputs (+-0, denormals, the zero tolerance and
// its neighbours, infinities, NaNs, exact halves) and on seeded random inputs. The
// engine's own types must give the same bits: the simulation hashes positions and
// orientations into every beat's checksum, so one moved bit is a desync.
//
// Cases named `libm.*` go through the C library's transcendental functions
// (sin, cos, acos, atan2), whose last bit differs between C libraries: they are
// compared on Windows x64 only and reported as skipped elsewhere. On Windows x64
// the UCRT also takes an FMA3 path on CPUs that have one, where acosf rounds
// some last bits differently; the golden file was written without it, so main()
// turns that path off and every CPU gives the golden bits.
//
// Usage:
//   scfa_math_types_tests <golden.txt>              check (exit 1 on any difference)
//   scfa_math_types_tests --generate <golden.txt>   write the golden file

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <print>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

#include "platform/PlatformDefines.h"

#include "moho/animation/AnimKernel.h"
#include "moho/math/AxisAlignedBounds.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Box2.h"
#include "moho/math/Box3.h"
#include "moho/math/Circle2.h"
#include "moho/math/GeomQueries.h"
#include "moho/math/IVector2.h"
#include "moho/math/IVector3.h"
#include "moho/math/Line3.h"
#include "moho/math/Plane3.h"
#include "moho/math/Quaternion.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Scalar.h"
#include "moho/math/Segment3.h"
#include "moho/math/Simd.h"
#include "moho/math/Sphere3.h"
#include "moho/sim/STIMap.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/camera/VTransform.h"

/**
 * The cases are written against these names.
 */
namespace mt = moho::math;
namespace scalar
{
  using moho::math::ACos;
  using moho::math::ASin;
  using moho::math::ATan;
  using moho::math::ATan2;
  using moho::math::Cos;
  using moho::math::FAbs;
  using moho::math::InvSqrt;
  using moho::math::Sign;
  using moho::math::Sin;
  using moho::math::Sqr;
  using moho::math::Sqrt;
  inline float ZeroTolerance()
  {
    return moho::math::kZeroTolerance<float>;
  }
  inline float MaxReal()
  {
    return moho::math::kMaxReal<float>;
  }
} // namespace scalar
namespace extras
{
  using moho::AxisAlignedBoundsFromBox;
  using moho::RayBoxSlabClip;
  using moho::RaySlabState;
  inline const moho::math::AxisAlignedBox3f& EmptyAabb()
  {
    return moho::Empty<moho::math::AxisAlignedBox3f>();
  }
} // namespace extras

namespace
{
  using V2 = mt::Vector2f;
  using V3 = mt::Vector3f;
  using Q = mt::Quaternionf;
  using Aabb = mt::AxisAlignedBox3f;
  using B2 = mt::Box2f;
  using B3 = mt::Box3f;

  constexpr int kCases = 384;

  // ---------------------------------------------------------------- formatting
  std::string Hex(
    const float v
  )
  {
    char t[16];
    std::snprintf(t, sizeof(t), "%08X", std::bit_cast<std::uint32_t>(v));
    return t;
  }
  std::string Hex(
    const int v
  )
  {
    char t[16];
    std::snprintf(t, sizeof(t), "i%08X", static_cast<std::uint32_t>(v));
    return t;
  }
  std::string Hex(
    const bool v
  )
  {
    return v ? "b1" : "b0";
  }
  std::string Hex(
    const V2& v
  )
  {
    return Hex(v.x) + " " + Hex(v.y);
  }
  std::string Hex(
    const V3& v
  )
  {
    return Hex(v.x) + " " + Hex(v.y) + " " + Hex(v.z);
  }
  std::string Hex(
    const Q& q
  )
  {
    return Hex(q.w) + " " + Hex(q.x) + " " + Hex(q.y) + " " + Hex(q.z);
  }
  std::string Hex(
    const Aabb& b
  )
  {
    return Hex(b.Min) + " " + Hex(b.Max);
  }
  std::string Hex(
    const B3& b
  )
  {
    return Hex(b.Center) + " " + Hex(b.Axis[0]) + " " + Hex(b.Axis[1]) + " " + Hex(b.Axis[2]) + " " + Hex(b.Extent[0]) +
      " " + Hex(b.Extent[1]) + " " + Hex(b.Extent[2]);
  }
  std::string Hex(
    const B2& b
  )
  {
    return Hex(b.Center) + " " + Hex(b.Axis[0]) + " " + Hex(b.Axis[1]) + " " + Hex(b.Extent[0]) + " " +
      Hex(b.Extent[1]);
  }

  template <class... T>
  std::string Join(
    const T&... values
  )
  {
    std::string out;
    ((out += (out.empty() ? "" : " ") + Hex(values)), ...);
    return out;
  }

  // ------------------------------------------------------------------- inputs

  /**
   * splitmix64 seeded from the case name: the same inputs on every platform.
   */
  struct Inputs
  {
    std::uint64_t state;

    explicit Inputs(
      const std::string_view name
    )
      : state(0x9E3779B97F4A7C15ull)
    {
      for (const char c : name) {
        state = (state ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
      }
    }

    std::uint64_t Next()
    {
      std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      return z ^ (z >> 31);
    }

    float Unit()
    {
      return static_cast<float>(Next() >> 40) * (1.0f / 16777216.0f);
    }
    float Range(
      const float lo,
      const float hi
    )
    {
      return lo + (hi - lo) * Unit();
    }

    /**
     * One float: edge values, several magnitudes, raw bit patterns (quiet NaNs only) and exact halves.
     */
    float F()
    {
      static const std::uint32_t kEdge[] = {
        0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x00800000u, 0x80800000u, 0x3F800000u,
        0xBF800000u, 0x3F000000u, 0xBF000000u, 0x358637BDu, // 1e-6f, the zero tolerance
        0x358637BCu, 0x358637BEu, 0xB58637BDu, 0x2B8CBCCCu, // 1e-12f, the tolerance squared
        0x3A83126Fu, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x40400000u,
        0x60AD78ECu, 0x1E3CE508u, 0x3F3504F3u, 0xBF3504F3u, 0x39800000u, 0x3F7FFFFFu, 0x3F800001u, 0x5F000000u,
      };
      const std::uint64_t k = Next();
      switch (k % 9) {
      case 0:
      case 1:
        return std::bit_cast<float>(kEdge[(k >> 8) % std::size(kEdge)]);
      case 2:
        return Range(-1.0f, 1.0f);
      case 3:
        return Range(-100.0f, 100.0f);
      case 4:
        return Range(-100000.0f, 100000.0f);
      case 5:
        return Range(-0.001f, 0.001f);
      case 6: {
        std::uint32_t bits = static_cast<std::uint32_t>(k >> 32);
        if ((bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0) {
          bits |= 0x00400000u; // quiet: a signalling NaN changes when the x86 ABI returns it through x87
        }
        return std::bit_cast<float>(bits);
      }
      case 7:
        return static_cast<float>(static_cast<int>((k >> 16) % 17) - 8) * 0.5f;
      default:
        return Range(-4.0f, 4.0f);
      }
    }

    /**
     * A finite float in [-lo, lo]: geometry inputs that are mostly well formed.
     */
    float G(
      const float lo = 1000.0f
    )
    {
      const std::uint64_t k = Next();
      if (k % 13 == 0) {
        return F();
      }
      if (k % 13 == 1) {
        return 0.0f;
      }
      return Range(-lo, lo);
    }

    /**
     * Each component is drawn into a named local, last component first: the order clang-cl evaluated
     * `V3(F(), F(), F())` in when the golden file was written.
     */
    V2 Vec2()
    {
      const float y = F();
      const float x = F();
      return V2(x, y);
    }
    V3 Vec3()
    {
      const float z = F();
      const float y = F();
      const float x = F();
      return V3(x, y, z);
    }
    V2 GVec2(
      const float lo = 1000.0f
    )
    {
      const float y = G(lo);
      const float x = G(lo);
      return V2(x, y);
    }
    V3 GVec3(
      const float lo = 1000.0f
    )
    {
      const float z = G(lo);
      const float y = G(lo);
      const float x = G(lo);
      return V3(x, y, z);
    }
    Q Quat()
    {
      const float z = F();
      const float y = F();
      const float x = F();
      const float w = F();
      return Q(w, x, y, z);
    }

    /**
     * A unit vector normalised with the test's own arithmetic, so neither type set computes the input.
     */
    V3 Unit3()
    {
      for (;;) {
        const float x = Range(-1.0f, 1.0f);
        const float y = Range(-1.0f, 1.0f);
        const float z = Range(-1.0f, 1.0f);
        const float l = x * x + y * y + z * z;
        if (l > 0.01f && l <= 1.0f) {
          const float inv = 1.0f / std::sqrt(l);
          return V3(x * inv, y * inv, z * inv);
        }
      }
    }
    V2 Unit2()
    {
      for (;;) {
        const float x = Range(-1.0f, 1.0f);
        const float y = Range(-1.0f, 1.0f);
        const float l = x * x + y * y;
        if (l > 0.01f && l <= 1.0f) {
          const float inv = 1.0f / std::sqrt(l);
          return V2(x * inv, y * inv);
        }
      }
    }
    Q UnitQuat()
    {
      for (;;) {
        const float w = Range(-1.0f, 1.0f);
        const float x = Range(-1.0f, 1.0f);
        const float y = Range(-1.0f, 1.0f);
        const float z = Range(-1.0f, 1.0f);
        const float l = w * w + x * x + y * y + z * z;
        if (l > 0.01f && l <= 1.0f) {
          const float inv = 1.0f / std::sqrt(l);
          return Q(w * inv, x * inv, y * inv, z * inv);
        }
      }
    }

    /**
     * An oriented box with an orthonormal frame from the test's own arithmetic.
     */
    B3 Box3()
    {
      const V3 a = Unit3();
      V3 h = Unit3();
      // b = normalise(h - (a.h) a), c = a x b
      const float d = a.x * h.x + a.y * h.y + a.z * h.z;
      float bx = h.x - d * a.x;
      float by = h.y - d * a.y;
      float bz = h.z - d * a.z;
      const float bl = std::sqrt(bx * bx + by * by + bz * bz);
      if (bl < 0.01f) {
        bx = -a.y;
        by = a.x;
        bz = 0.0f;
      } else {
        bx /= bl;
        by /= bl;
        bz /= bl;
      }
      const V3 b(bx, by, bz);
      const V3 c(a.y * bz - a.z * by, a.z * bx - a.x * bz, a.x * by - a.y * bx);
      B3 box;
      box.Center = GVec3(25.0f);
      box.Axis[0] = a;
      box.Axis[1] = b;
      box.Axis[2] = c;
      box.Extent[0] = std::fabs(G(20.0f));
      box.Extent[1] = std::fabs(G(20.0f));
      box.Extent[2] = std::fabs(G(20.0f));
      return box;
    }
    B2 Box2()
    {
      const V2 a = Unit2();
      B2 box;
      box.Center = GVec2(30.0f);
      box.Axis[0] = a;
      box.Axis[1] = V2(-a.y, a.x);
      box.Extent[0] = std::fabs(G(20.0f));
      box.Extent[1] = std::fabs(G(20.0f));
      return box;
    }
    Aabb Aabb3()
    {
      const V3 p = GVec3(30.0f);
      const V3 q = GVec3(30.0f);
      return Aabb(
        V3(std::min(p.x, q.x), std::min(p.y, q.y), std::min(p.z, q.z)),
        V3(std::max(p.x, q.x), std::max(p.y, q.y), std::max(p.z, q.z))
      );
    }
  };

  // -------------------------------------------------------------------- inputs that a case computes

  /**
   * @brief `value`, computed `from` these, with the same bits on every processor.
   *
   * An operation that makes a NaN out of numbers (inf - inf, 0 * inf) answers `FFC00000` on x86, which wrote the golden
   * file, and `7FC00000` on ARM64: https://github.com/Draiget/scfa-re/issues/807. Which of two NaNs it hands on depends
   * on the compiler too. Here it is the first of `from`, and x86's own NaN where there is none.
   */
  float Computed(
    const float value,
    const std::initializer_list<float> from
  )
  {
    if (!std::isnan(value)) {
      return value;
    }
    const float* const given = std::ranges::find_if(from, [](const float one) {
      return std::isnan(one);
    });
    return given != from.end() ? *given : std::bit_cast<float>(0xFFC00000u);
  }

  V3 Moved(
    const V3& point,
    const V3& by
  )
  {
    return V3(
      Computed(point.x + by.x, {point.x, by.x}),
      Computed(point.y + by.y, {point.y, by.y}),
      Computed(point.z + by.z, {point.z, by.z})
    );
  }

  /**
   * MakeSegment3fFromEndpoints (src/moho/math/Segment3.cpp), whose sums name the values that each part comes from.
   */
  mt::Segment3f SegmentBetween(
    const V3& a,
    const V3& b
  )
  {
    mt::Segment3f s = mt::MakeSegment3fFromEndpoints(a, b);
    s.Origin = V3(Computed(s.Origin.x, {a.x, b.x}), Computed(s.Origin.y, {a.y, b.y}), Computed(s.Origin.z, {a.z, b.z}));
    s.Direction =
      V3(Computed(s.Direction.x, {a.x, b.x}), Computed(s.Direction.y, {a.y, b.y}), Computed(s.Direction.z, {a.z, b.z}));
    const float deltaY = Computed(b.y - a.y, {a.y, b.y});
    const float deltaZ = Computed(b.z - a.z, {a.z, b.z});
    const float deltaX = Computed(b.x - a.x, {a.x, b.x});
    s.Extent = Computed(s.Extent, {deltaY, deltaZ, deltaX});
    return s;
  }

  // -------------------------------------------------------------------- cases
  struct Collector
  {
    std::vector<std::string> lines;

    template <class Fn>
    void Run(
      const std::string& name,
      Fn&& fn,
      const int count = kCases
    )
    {
      Inputs in(name);
      for (int i = 0; i < count; ++i) {
        lines.push_back(name + " " + std::to_string(i) + " " + fn(in));
      }
    }
  };

  std::string Arrow(
    const std::string& inputs,
    const std::string& outputs
  )
  {
    return inputs + " -> " + outputs;
  }

  void Scalars(
    Collector& c
  )
  {
    c.Run("Scalar.Sqrt", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::Sqrt(a)));
    });
    c.Run("Scalar.InvSqrt", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::InvSqrt(a)));
    });
    c.Run("Scalar.FAbs", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::FAbs(a)));
    });
    c.Run("Scalar.Sqr", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::Sqr(a)));
    });
    c.Run("Scalar.Sign", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::Sign(a)));
    });
    c.Run("Scalar.Constants", [](Inputs&) {
      return Arrow("", Join(scalar::ZeroTolerance(), scalar::MaxReal()));
    }, 1);
    c.Run("libm.ACos", [](Inputs& in) {
      const float a = in.Next() % 2 ? in.Range(-1.1f, 1.1f) : in.F();
      return Arrow(Join(a), Join(scalar::ACos(a)));
    });
    c.Run("libm.ASin", [](Inputs& in) {
      const float a = in.Next() % 2 ? in.Range(-1.1f, 1.1f) : in.F();
      return Arrow(Join(a), Join(scalar::ASin(a)));
    });
    c.Run("libm.ATan", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(scalar::ATan(a)));
    });
    c.Run("libm.ATan2", [](Inputs& in) {
      const float a = in.F();
      const float b = in.F();
      return Arrow(Join(a, b), Join(scalar::ATan2(a, b)));
    });
    c.Run("libm.Sin", [](Inputs& in) {
      const float a = in.G(10.0f);
      return Arrow(Join(a), Join(scalar::Sin(a)));
    });
    c.Run("libm.Cos", [](Inputs& in) {
      const float a = in.G(10.0f);
      return Arrow(Join(a), Join(scalar::Cos(a)));
    });
  }

  void Vectors3(
    Collector& c
  )
  {
    c.Run("V3.Construct", [](Inputs& in) {
      const float a = in.F(), b = in.F(), d = in.F();
      const V3 v(a, b, d);
      const V3 z;
      return Arrow(Join(a, b, d), Join(v, z, v[0], v[1], v[2], v.X(), v.Y(), v.Z()));
    });
    c.Run("V3.Add", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      return Arrow(Join(a, b), Join(a + b));
    });
    c.Run("V3.Sub", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      return Arrow(Join(a, b), Join(a - b));
    });
    c.Run("V3.MulScalar", [](Inputs& in) {
      const V3 a = in.Vec3();
      const float s = in.F();
      return Arrow(Join(a, s), Join(a * s, s * a));
    });
    c.Run("V3.DivScalar", [](Inputs& in) {
      const V3 a = in.Vec3();
      const float s = in.F();
      return Arrow(Join(a, s), Join(a / s));
    });
    c.Run("V3.Neg", [](Inputs& in) {
      const V3 a = in.Vec3();
      return Arrow(Join(a), Join(-a));
    });
    c.Run("V3.Compound", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      const float s = in.F();
      V3 p = a;
      p += b;
      V3 m = a;
      m -= b;
      V3 t = a;
      t *= s;
      V3 d = a;
      d /= s;
      return Arrow(Join(a, b, s), Join(p, m, t, d));
    });
    c.Run("V3.Compare", [](Inputs& in) {
      V3 a = in.Vec3();
      V3 b = in.Next() % 4 == 0 ? a : in.Vec3();
      if (in.Next() % 5 == 0) {
        b.y = -b.y;
      }
      return Arrow(Join(a, b), Join(a == b, a != b, a<b, a <= b, a> b, a >= b));
    });
    c.Run("V3.Length", [](Inputs& in) {
      const V3 a = in.Vec3();
      return Arrow(Join(a), Join(a.Length(), a.SquaredLength()));
    });
    c.Run("V3.Dot", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      return Arrow(Join(a, b), Join(a.Dot(b)));
    });
    c.Run("V3.Normalize", [](Inputs& in) {
      V3 a = in.Next() % 3 == 0 ? in.Vec3() * 1e-6f : in.Vec3();
      const V3 src = a;
      const float l = a.Normalize();
      return Arrow(Join(src), Join(l, a));
    });
    c.Run("V3.Cross", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      return Arrow(Join(a, b), Join(a.Cross(b), a.UnitCross(b)));
    });
    c.Run("V3.Zero", [](Inputs&) {
      return Arrow("", Join(V3::ZERO, V3::Zero(), V3::NaN()));
    }, 1);
    c.Run("V3.StaticLength", [](Inputs& in) {
      const V3 a = in.Vec3();
      return Arrow(Join(a), Join(V3::LengthSq(a), V3::Length(a)));
    });
    c.Run("V3.StaticNormalize", [](Inputs& in) {
      const V3 src = in.Next() % 3 == 0 ? in.Vec3() * 1e-6f : in.Vec3();
      const float eps = in.Next() % 2 ? 1e-6f : in.F();
      V3 a = src;
      const float l = V3::Normalize(a, eps);
      V3 b = src;
      const float lp = V3::Normalize(&b);
      const V3 z = V3::NormalizeOrZero(src);
      return Arrow(Join(src, eps), Join(l, a, lp, b, z));
    });
    c.Run("V3.Distance", [](Inputs& in) {
      const V3 a = in.Vec3(), b = in.Vec3();
      return Arrow(Join(a, b), Join(V3::DistanceSq3D(a, b), V3::DistanceSqXZ(a, b)));
    });
    c.Run("V3.LimitLengthTo", [](Inputs& in) {
      const V3 src = in.Vec3();
      const float m = in.Next() % 2 ? in.Range(0.0f, 50.0f) : in.F();
      V3 a = src;
      V3::LimitLengthTo(a, m);
      V3 b = src;
      b.LimitLengthTo(m);
      return Arrow(Join(src, m), Join(a, b));
    });
    c.Run("V3.IsntNaN", [](Inputs& in) {
      const V3 a = in.Vec3();
      return Arrow(
        Join(a), Join(V3::IsntNaN(a), V3::IsntNaN(&a), a.IsntNaN(), V3::IsInvalid(a), mt::Vector3fIsntNaN(&a))
      );
    });
    c.Run("V3.SqrtfBinary", [](Inputs& in) {
      const float a = in.F();
      return Arrow(Join(a), Join(mt::SqrtfBinary(a)));
    });
  }

  void Vectors2(
    Collector& c
  )
  {
    c.Run("V2.Construct", [](Inputs& in) {
      const float a = in.F(), b = in.F();
      const V2 v(a, b);
      const V2 z;
      return Arrow(Join(a, b), Join(v, z, v[0], v[1], v.X(), v.Y()));
    });
    c.Run("V2.Arith", [](Inputs& in) {
      const V2 a = in.Vec2(), b = in.Vec2();
      const float s = in.F();
      V2 p = a;
      p += b;
      V2 m = a;
      m -= b;
      V2 t = a;
      t *= s;
      V2 d = a;
      d /= s;
      return Arrow(Join(a, b, s), Join(a + b, a - b, a * s, s * a, a / s, -a, p, m, t, d));
    });
    c.Run("V2.Compare", [](Inputs& in) {
      const V2 a = in.Vec2();
      const V2 b = in.Next() % 4 == 0 ? a : in.Vec2();
      return Arrow(Join(a, b), Join(a == b, a != b, a<b, a <= b, a> b, a >= b));
    });
    c.Run("V2.Products", [](Inputs& in) {
      const V2 a = in.Vec2(), b = in.Vec2();
      return Arrow(Join(a, b), Join(a.Length(), a.SquaredLength(), a.Dot(b), a.Perp(), a.UnitPerp(), a.DotPerp(b)));
    });
    c.Run("V2.Normalize", [](Inputs& in) {
      V2 a = in.Next() % 3 == 0 ? in.Vec2() * 1e-6f : in.Vec2();
      const V2 src = a;
      const float l = a.Normalize();
      return Arrow(Join(src), Join(l, a));
    });
    c.Run("V2.Statics", [](Inputs& in) {
      const V2 a = in.Vec2(), b = in.Vec2();
      return Arrow(Join(a, b), Join(V2::Dot(a, b), V2::LengthSq(a), V2::Length(a), V2::NormalizeOrZero(a)));
    });
    c.Run("V2.Zero", [](Inputs&) {
      return Arrow("", Join(V2::ZERO, V2::Zero()));
    }, 1);
  }

  void IntVectors(
    Collector& c
  )
  {
    c.Run("IV.Compare", [](Inputs& in) {
      const auto r = [&] {
        return static_cast<int>(in.Next() % 5) - 2;
      };
      const int a1 = r(), a0 = r(), b1 = r(), b0 = r();
      const int d2 = r(), d1 = r(), d0 = r(), e2 = r(), e1 = r(), e0 = r();
      const mt::Vector2i a(a0, a1), b(b0, b1);
      const mt::Vector3i d(d0, d1, d2), e(e0, e1, e2);
      return Arrow(
        Join(a.x, a.y, b.x, b.y, d.x, d.y, d.z, e.x, e.y, e.z),
        Join(a == b, a != b, a < b, d == e, d != e, a[0], a[1], d[2], a.X(), d.Z())
      );
    });
  }

  void Quaternions(
    Collector& c
  )
  {
    c.Run("Q.Arith", [](Inputs& in) {
      const Q a = in.Quat(), b = in.Quat();
      const float s = in.F();
      Q p = a;
      p += b;
      Q m = a;
      m -= b;
      Q t = a;
      t *= s;
      Q d = a;
      d /= s;
      return Arrow(Join(a, b, s), Join(a + b, a - b, a * s, s * a, a / s, -a, p, m, t, d));
    });
    c.Run("Q.Multiply", [](Inputs& in) {
      const Q a = in.Quat(), b = in.Quat();
      return Arrow(Join(a, b), Join(a * b, Q::Multiply(a, b)));
    });
    c.Run("Q.Compare", [](Inputs& in) {
      const Q a = in.Quat();
      const Q b = in.Next() % 4 == 0 ? a : in.Quat();
      return Arrow(Join(a, b), Join(a == b, a != b, a<b, a <= b, a> b, a >= b));
    });
    c.Run("Q.Norms", [](Inputs& in) {
      const Q a = in.Quat(), b = in.Quat();
      Q n = a;
      const float l = n.Normalize();
      return Arrow(Join(a, b), Join(a.Length(), a.SquaredLength(), a.Dot(b), l, n, a.Inverse(), a.Conjugate()));
    });
    c.Run("Q.Statics", [](Inputs& in) {
      const Q a = in.Quat(), b = in.Quat();
      return Arrow(Join(a, b), Join(Q::LengthSq(a), Q::Length(a), Q::Dot(a, b), Q::Conjugate(a), Q::Inverse(a)));
    });
    c.Run("Q.Identity", [](Inputs&) {
      return Arrow("", Join(Q::Identity(), Q()));
    }, 1);
    c.Run("Q.ToMat3", [](Inputs& in) {
      const Q a = in.Next() % 2 ? in.UnitQuat() : in.Quat();
      float m[3][3];
      a.ToMat3(m);
      return Arrow(Join(a), Join(m[0][0], m[0][1], m[0][2], m[1][0], m[1][1], m[1][2], m[2][0], m[2][1], m[2][2]));
    });
    c.Run("Q.Rotate", [](Inputs& in) {
      const Q q = in.Next() % 2 ? in.UnitQuat() : in.Quat();
      const V3 v = in.Vec3();
      return Arrow(Join(q, v), Join(q.Rotate(v)));
    });
    c.Run("Q.MultiplyQuaternionVector", [](Inputs& in) {
      const Q q = in.Next() % 2 ? in.UnitQuat() : in.Quat();
      const V3 v = in.Vec3();
      V3 out;
      const bool ret = mt::MultiplyQuaternionVector(&out, v, q) == &out;
      return Arrow(Join(q, v), Join(out, ret));
    });
    c.Run("libm.Q.FromAxisAngle", [](Inputs& in) {
      const V3 axis = in.Next() % 4 ? in.Unit3() : in.Vec3();
      const float angle = in.G(10.0f);
      Q a;
      a.FromAxisAngle(axis, angle);
      const Q b(axis, angle);
      return Arrow(Join(axis, angle), Join(a, b, Q::MakeFromAxisAngle(axis, angle)));
    });
    c.Run("libm.Q.FromEulerXYZ", [](Inputs& in) {
      const float r = in.G(10.0f), p = in.G(10.0f), y = in.G(10.0f);
      return Arrow(Join(r, p, y), Join(Q::FromEulerXYZ(r, p, y)));
    });
    c.Run("libm.Q.Slerp", [](Inputs& in) {
      const Q a = in.UnitQuat();
      const Q b = in.Next() % 5 == 0 ? a : in.UnitQuat();
      const float t = in.Next() % 4 ? in.Range(0.0f, 1.0f) : in.F();
      Q m;
      m.Slerp(t, a, b);
      return Arrow(Join(a, b, t), Join(m, Q::Slerp(a, b, t), Q::Nlerp(a, b, t)));
    });
  }

  void Boxes(
    Collector& c
  )
  {
    c.Run("Aabb.Construct", [](Inputs& in) {
      const float a = in.F(), b = in.F(), d = in.F(), e = in.F(), f = in.F(), g = in.F();
      const Aabb x(a, b, d, e, f, g);
      const Aabb y(V3(a, d, f), V3(b, e, g));
      return Arrow(Join(a, b, d, e, f, g), Join(x, y, Aabb()));
    });
    c.Run("Aabb.Overlap", [](Inputs& in) {
      const auto loose = [&] {
        const V3 max = in.Vec3();
        const V3 min = in.Vec3();
        return Aabb(min, max);
      };
      const Aabb a = in.Next() % 4 ? in.Aabb3() : loose();
      const Aabb b = in.Next() % 4 ? in.Aabb3() : loose();
      Aabb r(V3(7.0f, 7.0f, 7.0f), V3(9.0f, 9.0f, 9.0f));
      const bool found = a.FindIntersection(b, r);
      return Arrow(
        Join(a, b), Join(a.HasXOverlap(b), a.HasYOverlap(b), a.HasZOverlap(b), a.TestIntersection(b), found, r)
      );
    });
    c.Run("Aabb.FromBox", [](Inputs& in) {
      const B3 b = in.Box3();
      return Arrow(Join(b), Join(extras::AxisAlignedBoundsFromBox(b)));
    });
    c.Run("Aabb.Empty", [](Inputs&) {
      return Arrow("", Join(extras::EmptyAabb()));
    }, 1);
    c.Run("Aabb.RaySlabClip", [](Inputs& in) {
      const Aabb box = in.Aabb3();
      extras::RaySlabState s{};
      const auto inside = [&] {
        const float gz = in.G(20.0f);
        const float gy = in.G(20.0f);
        const float gx = in.G(20.0f);
        const V3 corners = Moved(box.Min, box.Max);
        return Moved(V3(0.5f * corners.x, 0.5f * corners.y, 0.5f * corners.z), V3(gx, gy, gz));
      };
      const V3 o = in.Next() % 2 ? in.GVec3(60.0f) : inside();
      const V3 d = in.Next() % 5 ? in.Unit3() : in.Vec3();
      s.originX = o.x;
      s.originY = o.y;
      s.originZ = o.z;
      s.dirX = d.x;
      s.dirY = d.y;
      s.dirZ = d.z;
      s.tEnter = in.Next() % 2 ? 0.0f : in.G(10.0f);
      s.tExit = in.Next() % 2 ? 1000.0f : in.G(500.0f);
      const float e0 = s.tEnter, x0 = s.tExit;
      const bool hit = extras::RayBoxSlabClip(s, box);
      return Arrow(Join(box, o, d, e0, x0), Join(hit, s.tEnter, s.tExit));
    });
    c.Run("B3.Vertices", [](Inputs& in) {
      B3 b = in.Box3();
      if (in.Next() % 6 == 0) {
        b.Center = in.Vec3();
        b.Extent[1] = in.F();
      }
      V3 v[8];
      b.ComputeVertices(v);
      V3 w[8];
      b.GetCorners(w);
      V3 lo, hi;
      b.ComputeAABB(lo, hi);
      return Arrow(Join(b), Join(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], w[7], lo, hi));
    });
    c.Run("B3.Construct", [](Inputs& in) {
      const V3 ctr = in.Vec3(), a0 = in.Vec3(), a1 = in.Vec3(), a2 = in.Vec3(), ext = in.Vec3();
      const B3 x(ctr, a0, a1, a2, ext.x, ext.y, ext.z);
      const B3 y(ctr, a0, a1, a2, ext);
      const V3 axes[3] = {a0, a1, a2};
      const float exts[3] = {ext.x, ext.y, ext.z};
      const B3 z(ctr, axes, exts);
      return Arrow(Join(ctr, a0, a1, a2, ext), Join(x, y, z));
    });
    c.Run("B3.ContainsPoint", [](Inputs& in) {
      const B3 b = in.Box3();
      const auto closeBy = [&] {
        const float gz = in.G(25.0f);
        const float gy = in.G(25.0f);
        const float gx = in.G(25.0f);
        return Moved(b.Center, V3(gx, gy, gz));
      };
      const V3 p = in.Next() % 3 ? closeBy() : in.Vec3();
      return Arrow(Join(b, p), Join(b.ContainsPoint(p), mt::PointInBox3(p, b)));
    });
    c.Run("B2.Vertices", [](Inputs& in) {
      const B2 b = in.Box2();
      V2 v[4];
      b.ComputeVertices(v);
      const V2 axes[2] = {b.Axis[0], b.Axis[1]};
      const float exts[2] = {b.Extent[0], b.Extent[1]};
      const B2 x(b.Center, axes, exts);
      const B2 y(b.Center, b.Axis[0], b.Axis[1], b.Extent[0], b.Extent[1]);
      return Arrow(Join(b), Join(v[0], v[1], v[2], v[3], x, y));
    });
  }

  void Shapes(
    Collector& c
  )
  {
    c.Run("Sphere3.Construct", [](Inputs& in) {
      const V3 ctr = in.Vec3();
      const float r = in.F();
      const mt::Sphere3f s(ctr, r);
      mt::Sphere3f t(V3(1.0f, 2.0f, 3.0f), 4.0f);
      t = s;
      const mt::Sphere3f u(s);
      return Arrow(Join(ctr, r), Join(s.Center, s.Radius, t.Center, t.Radius, u.Center, u.Radius));
    });
    c.Run("Circle2.Construct", [](Inputs& in) {
      const V2 ctr = in.Vec2();
      const float r = in.F();
      const mt::Circle2f s(ctr, r);
      return Arrow(Join(ctr, r), Join(s.Center, s.Radius));
    });
    c.Run("Line3.Construct", [](Inputs& in) {
      const V3 o = in.Vec3(), d = in.Vec3();
      const mt::Line3f l(o, d);
      return Arrow(Join(o, d), Join(l.Origin, l.Direction));
    });
    c.Run("Segment3.Ends", [](Inputs& in) {
      const V3 o = in.Vec3(), d = in.Vec3();
      const float e = in.F();
      const mt::Segment3f s(o, d, e);
      return Arrow(Join(o, d, e), Join(s.Origin, s.Direction, s.Extent, s.GetPosEnd(), s.GetNegEnd()));
    });
    c.Run("Segment3.FromEndpoints", [](Inputs& in) {
      const V3 a = in.Next() % 4 ? in.GVec3() : in.Vec3();
      const V3 b = in.Next() % 7 == 0 ? a : (in.Next() % 4 ? in.GVec3() : in.Vec3());
      const mt::Segment3f s = mt::MakeSegment3fFromEndpoints(a, b);
      return Arrow(Join(a, b), Join(s.Origin, s.Direction, s.Extent));
    });
    c.Run("Plane3.Construct", [](Inputs& in) {
      const V3 n = in.Vec3(), p = in.Vec3(), q = in.Vec3(), r = in.Vec3();
      const float k = in.F();
      const mt::Plane3f a(n, k);
      const mt::Plane3f b(n, p);
      const mt::Plane3f d(p, q, r);
      mt::Plane3f e(V3(1.0f, 0.0f, 0.0f), 2.0f);
      e = d;
      const mt::Plane3f f(e);
      return Arrow(
        Join(n, p, q, r, k),
        Join(a.Normal, a.Constant, b.Normal, b.Constant, d.Normal, d.Constant, f.Normal, f.Constant)
      );
    });
    c.Run("Plane3.Side", [](Inputs& in) {
      const float k = in.Next() % 3 ? in.G(100.0f) : in.F();
      const V3 n = in.Next() % 3 ? in.Unit3() : in.Vec3();
      const mt::Plane3f pl(n, k);
      const V3 q = in.Next() % 3 ? in.GVec3(100.0f) : in.Vec3();
      return Arrow(Join(pl.Normal, pl.Constant, q), Join(pl.DistanceTo(q), pl.WhichSide(q)));
    });
  }

  mt::Segment3f GSegment(
    Inputs& in
  )
  {
    const V3 a = in.GVec3(60.0f);
    const V3 b = in.Next() % 9 == 0 ? a : in.GVec3(60.0f);
    return SegmentBetween(a, b);
  }

  /**
   * A point near `centre`: about half the query cases then touch the shape around it.
   */
  V3 Near(
    Inputs& in,
    const V3& centre,
    const float spread
  )
  {
    const V3 d = in.GVec3(spread);
    return Moved(centre, d);
  }

  mt::Segment3f SegmentNear(
    Inputs& in,
    const V3& centre,
    const float spread
  )
  {
    const V3 a = Near(in, centre, spread);
    const V3 b = in.Next() % 9 == 0 ? a : Near(in, centre, spread);
    return SegmentBetween(a, b);
  }

  void Queries(
    Collector& c
  )
  {
    c.Run("Query.FindSegment3Box3", [](Inputs& in) {
      const B3 b = in.Box3();
      const mt::Segment3f s = in.Next() % 4 ? SegmentNear(in, b.Center, 35.0f) : GSegment(in);
      const bool solid = in.Next() % 2 == 0;
      V3 pts[2];
      const int n = mt::FindSegment3Box3(s, b, solid, pts);
      return Arrow(Join(s.Origin, s.Direction, s.Extent, b, solid), Join(n, pts[0], pts[1]));
    });
    c.Run("Query.FindSegment3Sphere3", [](Inputs& in) {
      const float radius = std::fabs(in.G(30.0f));
      const mt::Sphere3f sp(in.GVec3(40.0f), radius);
      const mt::Segment3f s = in.Next() % 4 ? SegmentNear(in, sp.Center, 45.0f) : GSegment(in);
      V3 pts[2];
      const int n = mt::FindSegment3Sphere3(s, sp, pts);
      return Arrow(Join(s.Origin, s.Direction, s.Extent, sp.Center, sp.Radius), Join(n, pts[0], pts[1]));
    });
    c.Run("Query.TestBox3Sphere3", [](Inputs& in) {
      const B3 b = in.Box3();
      const float radius = std::fabs(in.G(25.0f));
      const mt::Sphere3f sp(Near(in, b.Center, 40.0f), radius);
      return Arrow(Join(b, sp.Center, sp.Radius), Join(mt::TestBox3Sphere3(b, sp)));
    });
    c.Run("Query.FindBox3Sphere3", [](Inputs& in) {
      const B3 b = in.Box3();
      const float radius = std::fabs(in.G(25.0f));
      const mt::Sphere3f sp(in.GVec3(40.0f), radius);
      const float tMax = std::fabs(in.G(10.0f));
      const V3 v0 = in.GVec3(50.0f), v1 = in.GVec3(50.0f);
      float t = -1.0f;
      V3 p(-1.0f, -1.0f, -1.0f);
      const bool hit = mt::FindBox3Sphere3(b, sp, tMax, v0, v1, t, p);
      return Arrow(Join(b, sp.Center, sp.Radius, tMax, v0, v1), Join(hit, t, p));
    });
    c.Run("Query.DistanceVector3Box3", [](Inputs& in) {
      const B3 b = in.Box3();
      const V3 p = in.GVec3(50.0f);
      V3 closest;
      const float d = mt::SquaredDistanceVector3Box3(p, b, closest);
      return Arrow(Join(b, p), Join(d, closest));
    });
    c.Run("Query.DistanceVector3Segment3", [](Inputs& in) {
      const mt::Segment3f s = GSegment(in);
      const V3 p = in.GVec3(50.0f);
      V3 closest;
      const float d = mt::SquaredDistanceVector3Segment3(p, s, closest);
      return Arrow(Join(s.Origin, s.Direction, s.Extent, p), Join(d, closest, mt::DistanceVector3Segment3(p, s)));
    });
    c.Run("Query.TestBox2Box2", [](Inputs& in) {
      const B2 a = in.Box2(), b = in.Box2();
      return Arrow(Join(a, b), Join(mt::TestBox2Box2(a, b)));
    });
    c.Run("Query.TestBox2Circle2", [](Inputs& in) {
      const B2 a = in.Box2();
      const float radius = std::fabs(in.G(25.0f));
      const mt::Circle2f ci(in.GVec2(40.0f), radius);
      return Arrow(Join(a, ci.Center, ci.Radius), Join(mt::TestBox2Circle2(a, ci)));
    });
    c.Run("Query.TestLine3Box3", [](Inputs& in) {
      const B3 b = in.Box3();
      const V3 dir = in.Next() % 5 ? in.Unit3() : in.Vec3();
      const mt::Line3f l(Near(in, b.Center, 40.0f), dir);
      return Arrow(Join(l.Origin, l.Direction, b), Join(mt::TestLine3Box3(l, b)));
    });
    c.Run("Query.ContAlignedBox3", [](Inputs& in) {
      V3 pts[9];
      const int n = 1 + static_cast<int>(in.Next() % 9);
      std::string ins;
      for (int i = 0; i < n; ++i) {
        pts[i] = in.Next() % 6 ? in.GVec3(200.0f) : in.Vec3();
        ins += (i ? " " : "") + Hex(pts[i]);
      }
      return Arrow(ins, Join(mt::ContAlignedBox3(n, pts)));
    });
  }

  std::vector<std::string> Collect()
  {
    Collector c;
    Scalars(c);
    Vectors3(c);
    Vectors2(c);
    IntVectors(c);
    Quaternions(c);
    Boxes(c);
    Shapes(c);
    Queries(c);
    return std::move(c.lines);
  }

  std::string KeyOf(
    const std::string& line
  )
  {
    const std::size_t a = line.find(' ');
    const std::size_t b = line.find(' ', a + 1);
    return line.substr(0, b);
  }

  bool ComparesLibm()
  {
#if SCFA_PLATFORM_WINDOWS && SCFA_ARCH_X64
    return true;
#else
    return false;
#endif
  }

  std::vector<std::string_view> Tokens(
    const std::string_view line
  )
  {
    std::vector<std::string_view> out;
    std::size_t at = 0;
    while (at < line.size()) {
      const std::size_t end = std::min(line.find(' ', at), line.size());
      out.push_back(line.substr(at, end - at));
      at = end + 1;
    }
    return out;
  }

  bool IsNaNToken(
    const std::string_view token
  )
  {
    if (token.size() != 8) {
      return false;
    }
    std::uint32_t bits = 0;
    for (const char c : token) {
      const int digit = c >= '0' && c <= '9' ? c - '0' : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1);
      if (digit < 0) {
        return false;
      }
      bits = (bits << 4) | static_cast<std::uint32_t>(digit);
    }
    return (bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0;
  }

  /**
   * Which NaN comes out of an operation that meets two different NaNs - two NaN inputs, or a NaN input and the default
   * NaN an invalid operation (inf - inf, 0 * inf) makes.
   */
  bool MatchesUpToNaNs(
    const std::string& golden,
    const std::string& now
  )
  {
    const std::vector<std::string_view> g = Tokens(golden);
    const std::vector<std::string_view> n = Tokens(now);
    if (g.size() != n.size()) {
      return false;
    }
    const auto arrow = std::find(g.begin(), g.end(), std::string_view("->"));
    if (arrow == g.end() || !std::equal(g.begin(), arrow + 1, n.begin())) {
      return false; // the inputs are the same by construction
    }
#if SCFA_ARCH_X86 || SCFA_ARCH_X64
    if (std::none_of(g.begin() + 2, arrow, IsNaNToken)) {
      return false;
    }
#endif
    for (std::size_t i = static_cast<std::size_t>(arrow - g.begin()) + 1; i < g.size(); ++i) {
      if (g[i] != n[i] && !(IsNaNToken(g[i]) && IsNaNToken(n[i]))) {
        return false;
      }
    }
    return true;
  }

  /**
   * The vector types compute lane-wise operations with SIMD at run time and with plain scalar code in constant
   * evaluation. Both must agree with the scalar reference bit for bit: checked on every input the golden cases draw.
   */
  int CheckSimdAgainstScalar()
  {
    namespace simd = moho::math::simd;
    Inputs in("Simd.Lanes");
    int failures = 0;
    for (int i = 0; i < 20000; ++i) {
      const float a[4] = {in.F(), in.F(), in.F(), in.F()};
      const float b[4] = {in.F(), in.F(), in.F(), in.F()};
      const float s = in.F();
      float wide[4];
      float ref[4];
      bool abNaN[4];
      bool sbNaN[4];
      for (int k = 0; k < 4; ++k) {
        abNaN[k] = std::isnan(a[k]) || std::isnan(b[k]);
        sbNaN[k] = std::isnan(s) || std::isnan(b[k]);
      }
      const auto lanesMatch = [&](const bool* laneHasNaN) {
        for (int k = 0; k < 4; ++k) {
          if (std::memcmp(&wide[k], &ref[k], sizeof(float)) == 0) {
            continue;
          }
          bool nanInput = true;
#if SCFA_ARCH_X86 || SCFA_ARCH_X64
          nanInput = laneHasNaN != nullptr && laneHasNaN[k];
#endif
          if (!(laneHasNaN != nullptr && nanInput && std::isnan(wide[k]) && std::isnan(ref[k]))) {
            return false;
          }
        }
        return true;
      };
      const auto check = [&](const char* what, const bool* laneHasNaN = nullptr) {
        if (!lanesMatch(laneHasNaN)) {
          if (failures++ < 10) {
            std::println(
              stderr,
              "simd {} differs: {} {} {} {} vs {} {} {} {}",
              what,
              Hex(wide[0]),
              Hex(wide[1]),
              Hex(wide[2]),
              Hex(wide[3]),
              Hex(ref[0]),
              Hex(ref[1]),
              Hex(ref[2]),
              Hex(ref[3])
            );
          }
        }
      };
      simd::Store4(wide, simd::Add(simd::Load4(a), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = a[k] + b[k];
      check("add", abNaN);
      simd::Store4(wide, simd::Sub(simd::Load4(a), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = a[k] - b[k];
      check("sub", abNaN);
      simd::Store4(wide, simd::Mul(simd::Load4(a), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = a[k] * b[k];
      check("mul", abNaN);
      simd::Store4(wide, simd::Mul(simd::Splat(s), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = s * b[k];
      check("scale", sbNaN);
      simd::Store4(wide, simd::Neg(simd::Load4(a)));
      for (int k = 0; k < 4; ++k)
        ref[k] = platform::Minus(a[k]); // as the minus of the vector types has it
      check("neg");
      simd::Store4(wide, simd::Min(simd::Load4(a), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = a[k] < b[k] ? a[k] : b[k];
      check("min");
      simd::Store4(wide, simd::Max(simd::Load4(a), simd::Load4(b)));
      for (int k = 0; k < 4; ++k)
        ref[k] = a[k] > b[k] ? a[k] : b[k];
      check("max");
      float w3[4] = {9.0f, 9.0f, 9.0f, 9.0f};
      simd::Store3(w3, simd::Load3(a));
      std::memcpy(wide, w3, sizeof(wide));
      ref[0] = a[0];
      ref[1] = a[1];
      ref[2] = a[2];
      ref[3] = 9.0f;
      check("load3/store3");
    }
    return failures;
  }

  /**
   * Constant evaluation takes the scalar path of the same functions.
   */
  static_assert((moho::math::Vector3f(1.0f, 2.0f, 3.0f) + moho::math::Vector3f(0.5f, 0.25f, 0.125f)).z == 3.125f);
  static_assert((moho::math::Vector3f(1.0f, 2.0f, 3.0f) * 2.0f).y == 4.0f);
  static_assert(moho::math::Vector3f(1.0f, 2.0f, 3.0f).Dot(moho::math::Vector3f(4.0f, 5.0f, 6.0f)) == 32.0f);
  static_assert(
    (moho::math::Quaternionf(1.0f, 2.0f, 3.0f, 4.0f) - moho::math::Quaternionf(1.0f, 1.0f, 1.0f, 1.0f)).z == 3.0f
  );
  static_assert(
    sizeof(moho::math::Vector3f) == 12 && sizeof(moho::math::Vector2f) == 8 && sizeof(moho::math::Quaternionf) == 16
  );
  static_assert(
    sizeof(moho::math::AxisAlignedBox3f) == 24 && sizeof(moho::math::Box3f) == 60 && sizeof(moho::math::Sphere3f) == 16
  );
  static_assert(
    sizeof(moho::math::Box2f) == 32 && sizeof(moho::math::Circle2f) == 12 && sizeof(moho::math::Plane3f) == 16
  );
  static_assert(sizeof(moho::math::Segment3f) == 28 && sizeof(moho::math::Line3f) == 24);
  static_assert(sizeof(moho::math::Vector2i) == 8 && sizeof(moho::math::Vector3i) == 12);
  static_assert(
    std::is_trivially_copyable_v<moho::math::Vector3f> && std::is_trivially_copyable_v<moho::math::Quaternionf>
  );
} // namespace

namespace
{
  std::string gGoldenPath;

  /**
   * Compares every case with the golden file; returns the number of differences and prints the first ones.
   */
  int CompareWithGolden(
    const std::vector<std::string>& lines,
    int& checked,
    int& skipped,
    int& nanOnly
  )
  {
    std::ifstream in(gGoldenPath, std::ios::binary);
    if (!in) {
      std::println(stderr, "cannot read {}", gGoldenPath);
      return 1;
    }
    std::map<std::string, std::string> golden;
    for (std::string l; std::getline(in, l);) {
      if (!l.empty() && l.back() == '\r') {
        l.pop_back();
      }
      if (l.empty() || l[0] == '#') {
        continue;
      }
      golden.emplace(KeyOf(l), l);
    }

    int failures = 0;
    for (const std::string& l : lines) {
      const std::string key = KeyOf(l);
      if (!ComparesLibm() && key.starts_with("libm.")) {
        ++skipped;
        golden.erase(key);
        continue;
      }
      const auto it = golden.find(key);
      if (it == golden.end()) {
        if (failures++ < 25) {
          std::println(stderr, "not in the golden file: {}", l);
        }
        continue;
      }
      ++checked;
      if (it->second != l) {
        if (MatchesUpToNaNs(it->second, l)) {
          ++nanOnly;
        } else if (failures++ < 25) {
          std::println(stderr, "differs:\n  golden: {}\n  now:    {}", it->second, l);
        }
      }
      golden.erase(it);
    }
    for (const auto& [key, l] : golden) {
      if (failures++ < 25) {
        std::println(stderr, "golden case not run: {}", l);
      }
    }
    return failures;
  }
} // namespace

TEST(
  MathTypes,
  MatchesGolden
)
{
  ASSERT_FALSE(gGoldenPath.empty()) << "pass the golden file's path";
  int checked = 0;
  int skipped = 0;
  int nanOnly = 0;
  const int failures = CompareWithGolden(Collect(), checked, skipped, nanOnly);
  std::println(
    "math types: {} cases checked ({} differ only in which NaN came out), {} skipped (libm, compared on Windows x64 "
    "only)",
    checked,
    nanOnly,
    skipped
  );
  EXPECT_EQ(failures, 0);
  EXPECT_GT(checked, 0);
}

TEST(
  MathTypes,
  ComputedInputsHaveTheSameBitsEverywhere
)
{
  constexpr float kInf = std::numeric_limits<float>::infinity();
  constexpr float kMax = std::numeric_limits<float>::max();
  const auto bits = [](const mt::Segment3f& s) {
    const float values[] = {s.Origin.x, s.Origin.y, s.Origin.z, s.Direction.x, s.Direction.y, s.Direction.z, s.Extent};
    return std::bit_cast<std::array<std::uint32_t, 7>>(values);
  };
  using Bits = std::array<std::uint32_t, 7>;
  // Both ends infinite, one end infinite, and a difference that overflows: each NaN is made here.
  EXPECT_EQ(
    bits(SegmentBetween({kInf, 0.0f, 0.0f}, {kInf, 0.0f, 0.0f})), (Bits{0xFFC00000u, 0, 0, 0, 0, 0, 0xFFC00000u})
  );
  EXPECT_EQ(
    bits(SegmentBetween({0.0f, 0.0f, 0.0f}, {kInf, 0.0f, 0.0f})),
    (Bits{0x7F800000u, 0, 0, 0xFFC00000u, 0, 0, 0x7F800000u})
  );
  EXPECT_EQ(
    bits(SegmentBetween({-kMax, 0.0f, 0.0f}, {kMax, 0.0f, 0.0f})),
    (Bits{0x7F800000u, 0, 0, 0xFFC00000u, 0, 0, 0x7F800000u})
  );
  // A NaN that was drawn keeps its sign and its payload. Of two the first stays, of a drawn and a made one as well.
  const float one = std::bit_cast<float>(0x7FC12345u);
  const float two = std::bit_cast<float>(0xFFC12346u);
  EXPECT_EQ(
    bits(SegmentBetween({one, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f})), (Bits{0x7FC12345u, 0, 0, 0, 0, 0, 0x7FC12345u})
  );
  EXPECT_EQ(
    bits(SegmentBetween({one, 0.0f, 0.0f}, {two, 0.0f, 0.0f})), (Bits{0x7FC12345u, 0, 0, 0, 0, 0, 0x7FC12345u})
  );
  EXPECT_EQ(
    bits(SegmentBetween({0.0f, kInf, 0.0f}, {0.0f, kInf, one})),
    (Bits{0, 0xFFC00000u, 0x7FC12345u, 0, 0, 0, 0xFFC00000u})
  );
  const V3 moved = Moved({kInf, one, 1.0f}, {-kInf, two, 2.0f});
  EXPECT_EQ(std::bit_cast<std::uint32_t>(moved.x), 0xFFC00000u);
  EXPECT_EQ(std::bit_cast<std::uint32_t>(moved.y), 0x7FC12345u);
  EXPECT_EQ(moved.z, 3.0f);
}

TEST(
  MathTypes,
  SimdMatchesScalar
)
{
  EXPECT_EQ(CheckSimdAgainstScalar(), 0);
}

namespace moho
{
  extern bool map_HeightErrorWide;
}

/**
 * How far each square of the terrain's detail levels is from the ground, four samples at a time (x64) and one at a
 * time, and the same on every system: the simulation finds what a shot hits with it.
 */
TEST(
  MathTypes,
  TheTerrainsErrorHasOneResult
)
{
  const bool before = moho::map_HeightErrorWide;
  std::array<std::uint32_t, 2> digests{};
  for (const bool wide : {false, true}) {
    moho::map_HeightErrorWide = wide;
    moho::CHeightField field(64, 64);
    std::uint32_t random = 20261230u;
    for (int at = 0; at < field.Width() * field.Height(); ++at) {
      random = random * 1664525u + 1013904223u;
      field.data[at] = static_cast<std::uint16_t>(random >> (at % 3 == 0 ? 16u : 22u)); // steep and flat ground
    }
    field.UpdateError(scfa::Rect2i{0, 0, field.Width(), field.Height()});
    std::uint32_t digest = 2166136261u;
    for (int tier = 1; tier <= 6; ++tier) {
      for (int z = 0; z < (64 >> tier); ++z) {
        for (int x = 0; x < (64 >> tier); ++x) {
          digest = (digest ^ std::bit_cast<std::uint32_t>(field.GetTierMaxError(tier, x, z))) * 16777619u;
        }
      }
    }
    digests[wide ? 1 : 0] = digest;
  }
  moho::map_HeightErrorWide = before;
  EXPECT_EQ(digests[0], digests[1]) << "one sample at a time and four";
  EXPECT_EQ(digests[0], 3778524623u) << "another system";
}

namespace
{
  /**
   * A number that a simulation can have: small and large ones of both signs, and zeros of both.
   */
  float Number(
    std::uint32_t& random
  )
  {
    random = random * 1664525u + 1013904223u;
    const std::uint32_t kind = (random >> 24) & 15u;
    if (kind < 2u) {
      return kind == 0u ? 0.0f : -0.0f;
    }
    const float part = static_cast<float>(static_cast<std::int32_t>(random << 8) >> 8) / 8388608.0f;
    return kind < 12u ? part : (kind < 14u ? part * 4096.0f : part * 1.0e-6f);
  }

  template <class T>
  std::array<std::uint32_t, sizeof(T) / sizeof(float)> BitsOf(
    const T& value
  )
  {
    std::array<std::uint32_t, sizeof(T) / sizeof(float)> bits{};
    std::memcpy(bits.data(), static_cast<const void*>(&value), sizeof(value));
    return bits;
  }
} // namespace

// SSE2 on x86-64 and the plain sums elsewhere: here both are compared with the sums written out, in their order.
TEST(
  MathTypes,
  AMatrixProductIsItsSumsInOrder
)
{
  std::uint32_t random = 20261231u;
  for (int round = 0; round < 20000; ++round) {
    float a[4][4];
    float b[4][4];
    for (int at = 0; at < 16; ++at) {
      a[at / 4][at % 4] = Number(random);
      b[at / 4][at % 4] = Number(random);
    }
    moho::VMatrix4 left{};
    moho::VMatrix4 right{};
    std::memcpy(static_cast<void*>(&left), a, sizeof(a));
    std::memcpy(static_cast<void*>(&right), b, sizeof(b));
    float product[4][4];
    float turned[4][4];
    for (int row = 0; row < 4; ++row) {
      for (int column = 0; column < 4; ++column) {
        product[row][column] =
          a[row][0] * b[0][column] + a[row][1] * b[1][column] + a[row][2] * b[2][column] + a[row][3] * b[3][column];
        turned[row][column] = a[column][row];
      }
    }
    ASSERT_EQ(BitsOf(moho::VMatrix4::Multiply(left, right)), BitsOf(product)) << round;
    ASSERT_EQ(BitsOf(moho::VMatrix4::Transpose(left)), BitsOf(turned)) << round;
    ASSERT_EQ(BitsOf(left.r[1] * right), BitsOf(product[1])) << round;
  }
}

#if SCFA_ARCH_X64
/**
 * x64 moves four bones of an animation at a time, every other processor one.
 */
TEST(
  MathTypes,
  FourBonesMoveAsEachAlone
)
{
  namespace kernel = moho::anim_kernel;
  std::uint32_t random = 20270101u;
  const auto transform = [&random] {
    moho::VTransform one{};
    const moho::math::Quaternionf turn(Number(random), Number(random), Number(random), Number(random));
    const float length = std::sqrt(turn.w * turn.w + turn.x * turn.x + turn.y * turn.y + turn.z * turn.z);
    one.orient_ = length > 0.0f
      ? moho::math::Quaternionf(turn.w / length, turn.x / length, turn.y / length, turn.z / length)
      : turn;
    one.pos_ = V3(Number(random), Number(random), Number(random));
    return one;
  };
  const auto load = [](const std::array<moho::VTransform, 4>& each) {
    float lanes[7][4];
    for (int lane = 0; lane < 4; ++lane) {
      const moho::VTransform& one = each[static_cast<std::size_t>(lane)];
      const float turn[4] = {one.orient_.w, one.orient_.x, one.orient_.y, one.orient_.z};
      const float place[3] = {one.pos_.x, one.pos_.y, one.pos_.z};
      kernel::SetLane(lanes, lane, turn, place);
    }
    return kernel::Load4(lanes);
  };
  const auto lane = [](const kernel::STransform4& four, const int at) {
    float lanes[7][4];
    kernel::Store4(four, lanes);
    moho::VTransform one{};
    one.orient_ = moho::math::Quaternionf(lanes[0][at], lanes[1][at], lanes[2][at], lanes[3][at]);
    one.pos_ = V3(lanes[4][at], lanes[5][at], lanes[6][at]);
    return one;
  };
  for (int round = 0; round < 20000; ++round) {
    std::array<moho::VTransform, 4> left{transform(), transform(), transform(), transform()};
    const std::array<moho::VTransform, 4> right{transform(), transform(), transform(), transform()};
    if (round % 3 == 0) {
      left[1].orient_ = right[1].orient_; // equal ends take another way through the blend
    }
    const float amount = static_cast<float>(round % 101) / 100.0f;
    const kernel::STransform4 composed = kernel::Compose4(load(left), load(right));
    kernel::STransform4 blended = load(left);
    kernel::Lerp4(load(left), load(right), amount, blended);
    for (int at = 0; at < 4; ++at) {
      const auto index = static_cast<std::size_t>(at);
      ASSERT_EQ(BitsOf(lane(composed, at)), BitsOf(moho::VTransform::Compose(left[index], right[index])))
        << "composed, round " << round << ", bone " << at;
      moho::VTransform one = left[index];
      (void)moho::QuatLERP(&left[index].orient_, &right[index].orient_, &one.orient_, amount);
      ASSERT_EQ(BitsOf(lane(blended, at)), BitsOf(one)) << "blended by " << amount << ", round " << round;
    }
  }
}
#endif

/**
 * The simulation steers units with these four, so their bits are those that the axis and the angle give through the C
 * library, as the original computes them. The sines and cosines lie millions of double ulps from where a float rounds
 * the other way, so the library of any system on which this runs has to give the same floats.
 */
TEST(
  MathTypes,
  YawConstantsAreTheRotationsTheyName
)
{
  struct Yaw
  {
    moho::math::Quaternionf constant;
    float angle;
  };
  const auto bits = [](const moho::math::Quaternionf& q) {
    return std::array{
      std::bit_cast<std::uint32_t>(q.w),
      std::bit_cast<std::uint32_t>(q.x),
      std::bit_cast<std::uint32_t>(q.y),
      std::bit_cast<std::uint32_t>(q.z)
    };
  };
  for (const Yaw& yaw : {
         Yaw{moho::kQuatYawNeg90, -1.5707964f},
         Yaw{moho::kQuatYawPos90, 1.5707964f},
         Yaw{moho::kQuatYawNeg45, -0.78539819f},
         Yaw{moho::kQuatYawPos45, 0.78539819f},
       }) {
    const volatile float angle = yaw.angle; // so the compiler cannot compute the expected value itself
    EXPECT_EQ(bits(yaw.constant), bits(moho::math::Quaternionf(V3(0.0f, 1.0f, 0.0f), angle)))
      << "angle " << yaw.angle << ", the bits of w, x, y, z";
  }
}

int main(
  int argc,
  char** argv
)
{
#if SCFA_PLATFORM_WINDOWS && SCFA_ARCH_X64
  // The libm cases on the UCRT's baseline path on every CPU (see the file comment).
  (void)_set_FMA3_enable(0);
#endif
  if (argc > 2 && std::strcmp(argv[1], "--generate") == 0) {
    const std::vector<std::string> lines = Collect();
    std::ofstream out(argv[2], std::ios::binary);
    out
      << "# scfa_math_types_tests golden values: Wild Magic 3.8's results (the engine's types before December 2026),\n"
         "# generated on windows-x64. One line per case: name index inputs -> outputs (hex bit patterns;\n"
         "# i prefix for integers, b0/b1 for booleans). libm.* cases are compared on Windows x64 only.\n";
    for (const std::string& l : lines) {
      out << l << '\n';
    }
    std::println("wrote {} cases to {}", lines.size(), argv[2]);
    return out ? 0 : 1;
  }

  ::testing::InitGoogleTest(&argc, argv);
  for (int i = 1; i < argc; ++i) {
    if (argv[i][0] != '-') {
      gGoldenPath = argv[i];
    }
  }
  return RUN_ALL_TESTS();
}
