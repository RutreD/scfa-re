// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): fsin, fcos and fptan on every register value, by Intel's procedures (MicroOps.h).
#pragma once

#include "legacy/math/x87/common/IntelConstants.h"
#include "legacy/math/x87/intel/Convert.h"
#include "legacy/math/x87/intel/MicroOps.h"

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  namespace microcode
  {
    /**
     * (sin r - r) / r and (cos r - 1), in powers of r^2 from the first: |r| < 1/4.
     */
    constexpr Reg kSineSeries[6] = {
      Rom(0x5, 0x5555555555555555, -3, true),
      Rom(0x4, 0x4444444444443e35, -7),
      Rom(0x6, 0x806806806773c774, -13, true),
      Rom(0x5, 0xc778e94f50956d70, -19),
      Rom(0x6, 0xb991122efa0532f0, -26, true),
      Rom(0x5, 0x8303f02614d5e4d8, -33)
    };
    constexpr Reg kCosineSeries[6] = {
      Rom(0x7, 0xfffffffffffffffe, -2, true),
      Rom(0x5, 0x5555555555554277, -5),
      Rom(0x5, 0xb05b05b05a18a1ba, -10, true),
      Rom(0x6, 0x80680675b559f2cf, -16),
      Rom(0x4, 0x9f93af61f5349300, -22, true),
      Rom(0x4, 0x7a4f2483514c1af8, -29)
    };

    /**
     * The same two series for the distance from a table point.
     */
    constexpr Reg kSineNear[4] = {
      Rom(0x5, 0x5555555555555445, -3, true),
      Rom(0x4, 0x4444444443a3fdb6, -7),
      Rom(0x6, 0x8068060b2044e9ae, -13, true),
      Rom(0x5, 0xc75716e60f321240, -19)
    };
    constexpr Reg kCosineNear[4] = {
      Rom(0x7, 0xfffffffffffffa28, -2, true),
      Rom(0x5, 0x55555555539cfae6, -5),
      Rom(0x5, 0xb05b050f31b2e713, -10, true),
      Rom(0x6, 0x803988d56e3bff10, -16)
    };

    /**
     * sin and cos at the middles of [1/2, 1)'s eighths, then of [1/4, 1/2)'s sixteenths.
     */
    constexpr Reg kSinePoints[8] = {
      Rom(0x4, 0x4434312da70edd92, -1),
      Rom(0x5, 0x13ace073ce1aac13, -1),
      Rom(0x5, 0xcedda037a95df6ee, -1),
      Rom(0x6, 0x72daa6ef3992b586, -1),
      Rom(0x4, 0x70df5931ae1d9460, -2),
      Rom(0x5, 0x646f27e8bd65cbe4, -2),
      Rom(0x6, 0x529afa7d51b12963, -2),
      Rom(0x7, 0x3a74b8f52947b682, -2)
    };
    constexpr Reg kCosinePoints[8] = {
      Rom(0x6, 0xc4741058a93188ef, -1),
      Rom(0x6, 0x2ec4169772401864, -1),
      Rom(0x5, 0x806149bd58f7d46d, -1),
      Rom(0x4, 0xbc044c9908390c72, -1),
      Rom(0x7, 0xaf8853ddbbe9efd0, -1),
      Rom(0x7, 0x882fd26b35b03d34, -1),
      Rom(0x7, 0x594fc1cf900fe89e, -1),
      Rom(0x7, 0x2316fe3386a10d5a, -1)
    };

    /**
     * |x| = N pi/2 + r with pi/2 the ROM's: r exactly, and N mod 4.
     */
    struct Angle
    {
      Reg r;
      unsigned quadrant = 0;
    };

    [[nodiscard]] inline Angle ReduceAngle(
      const Ext& x
    ) noexcept
    {
      if (x.exp < -1) { // |x| < 1/2
        return {WithSign(Load(x), false), 0};
      }
      const u128 units = static_cast<u128>(x.sig) << (x.exp + 2); // |x| in units of 2^-65
      const auto n = static_cast<unsigned>((units / kPi66) & 3);
      const u128 rest = units % kPi66;
      if (2 * rest > kPi66) { // kPi66 is odd: no ties
        return {Truncate(true, -65, kPi66 - rest), (n + 1) & 3};
      }
      return {Truncate(false, -65, rest), n};
    }

    /**
     * sin and cos of a in [1/4, 1), from the table value at the middle b of a's interval and short
     * series in d = a - b.
     */
    struct NearTablePoint
    {
      Reg sineB;
      Reg cosineB;
      Reg cosineDMinusOne;
      Reg sineD;

      explicit NearTablePoint(
        const Reg& a
      ) noexcept
      {
        // Intervals of 1/16 below 1/2 and of 1/8 above; the point in 64ths.
        const bool fine = a.e < -1;
        const auto interval = static_cast<unsigned>(a.m >> (66 - a.e - (fine ? 4 : 3)));
        const unsigned index = fine ? interval : interval - 4;
        const unsigned point = fine ? 4 * interval + 2 : 8 * interval + 4;
        const Reg d = AddTruncate(a, Truncate(true, -6, point)); // exact
        const Reg distance = WithSign(d, false);
        const Reg q = Multiply(distance, distance);
        const Reg tail = Multiply(Multiply(Horner(kSineNear, q), q), distance);
        sineB = kSinePoints[index];
        cosineB = kCosinePoints[index];
        cosineDMinusOne = Nearest(Product(Horner(kCosineNear, q), q));
        sineD = WithSign(Nearest(Add(distance, tail)), d.neg);
      }

      /**
       * p + (p (cos d - 1) + q s).
       */
      [[nodiscard]] inline Sum Combine(
        const Reg& p,
        const Reg& q,
        const Reg& s
      ) const noexcept
      {
        return Add(p, AddTruncate(Multiply(p, cosineDMinusOne), Multiply(q, s)));
      }
      [[nodiscard]] inline Sum Sine() const noexcept
      {
        return Combine(sineB, cosineB, sineD);
      }
      [[nodiscard]] inline Sum Cosine() const noexcept
      {
        return Combine(cosineB, sineB, Negated(sineD));
      }
    };

    /**
     * Below 2^-68 an angle is its own sine and tangent, and its cosine is 1.
     */
    constexpr int kTinyAngleExp = -68;

    /**
     * sin(x) or cos(x) for finite nonzero |x| < 2^63.
     */
    [[nodiscard]] inline Ext SineOrCosine(
      const Ext& x,
      const bool cosine
    ) noexcept
    {
      const Reg loaded = Load(x);
      if (loaded.e < kTinyAngleExp) {
        return Deliver(Exact(cosine ? kOne : loaded), false);
      }
      const Angle angle = ReduceAngle(x);
      const Reg a = WithSign(angle.r, false);
      // By quadrant sin|x| is sin r, cos r, -sin r, -cos r; cos|x| is one place further.
      const unsigned selected = (angle.quadrant + (cosine ? 1 : 0)) & 3;
      const bool fromSine = (selected & 1) == 0;
      Sum v;
      if (a.e >= -2) {
        const NearTablePoint near(a);
        v = fromSine ? near.Sine() : near.Cosine();
      } else {
        const Reg q = Multiply(a, a);
        const Reg q2 = Multiply(q, Cut64(q));
        v = fromSine ? Add(a, Multiply(Nearest(SplitSeries(kSineSeries, q, q2)), a))
                     : Add(kOne, Truncate(SplitSeries(kCosineSeries, q, q2)));
      }
      bool negative = (selected & 2) != 0;
      negative ^= fromSine && angle.r.neg;
      negative ^= !cosine && x.negative;
      return Deliver(v, negative);
    }

    /**
     * tan(x) for finite nonzero |x| < 2^63. The series run in one chain here, not in two halves.
     */
    [[nodiscard]] inline Ext Tangent(
      const Ext& x
    ) noexcept
    {
      const Reg loaded = Load(x);
      if (loaded.e < kTinyAngleExp) {
        return Deliver(Exact(loaded), false);
      }
      const Angle angle = ReduceAngle(x);
      const Reg a = WithSign(angle.r, false);
      Reg sine;
      Reg cosine;
      if (a.e >= -2) {
        const NearTablePoint near(a);
        sine = Truncate(near.Sine());
        cosine = Truncate(near.Cosine());
      } else {
        const Reg q = Multiply(a, a);
        sine = AddTruncate(a, Multiply(Nearest(Product(Horner(kSineSeries, q), q)), a));
        cosine = AddTruncate(kOne, Multiply(Horner(kCosineSeries, q), q));
      }
      // tan(r + N pi/2): tan r for even N, -1 / tan r for odd N.
      const bool odd = (angle.quadrant & 1) != 0;
      return Deliver(odd ? Quotient(cosine, sine) : Quotient(sine, cosine), (angle.r.neg != odd) != x.negative);
    }
  } // namespace microcode

  /**
   * fsin / fcos / fptan's shared cases. Returns false when the instruction leaves the register
   * alone (|x| >= 2^63: C2 set) or the result is decided without the kernel (`out` holds it).
   */
  [[nodiscard]] inline bool TrigSpecial(
    const Ext& x,
    Ext& out,
    const bool cosine
  ) noexcept
  {
    switch (x.cls) {
    case Class::NaN:
      out = Quiet(x);
      return true;
    case Class::Infinity:
      out = Indefinite();
      return true;
    case Class::Zero:
      out = cosine ? kFld1 : x;
      return true;
    case Class::Finite:
      break;
    }
    return false;
  }

  [[nodiscard]] inline Ext Fsin(
    const Ext& x
  ) noexcept
  {
    Ext out;
    if (TrigSpecial(x, out, false)) {
      return out;
    }
    return x.exp >= 63 ? x : microcode::SineOrCosine(x, false); // out of range: unchanged
  }

  [[nodiscard]] inline Ext Fcos(
    const Ext& x
  ) noexcept
  {
    Ext out;
    if (TrigSpecial(x, out, true)) {
      return out;
    }
    return x.exp >= 63 ? x : microcode::SineOrCosine(x, true);
  }

  /**
   * fptan. Returns false when |x| >= 2^63: nothing is pushed and ST0 is left as it was.
   */
  [[nodiscard]] inline bool Fptan(
    const Ext& x,
    Ext& tangent
  ) noexcept
  {
    if (TrigSpecial(x, tangent, false)) {
      return true;
    }
    if (x.exp >= 63) {
      return false;
    }
    tangent = microcode::Tangent(x);
    return true;
  }
} // namespace fa::x87::detail
