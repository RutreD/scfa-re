// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): fpatan on every register value, by Intel's procedure (MicroOps.h).
#pragma once

#include "legacy/math/x87/intel/MicroOps.h"

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  namespace microcode
  {
    constexpr Reg kPi = Rom(0x6, 0x487ed5110b4611a6, 1); // pi truncated to 67 bits
    constexpr Reg kHalfPi = Rom(0x6, 0x487ed5110b4611a6, 0);

    /**
     * atan(n / 32) for n = 0..32.
     */
    constexpr Reg kAtanTable[33] = {
      Reg{},
      Rom(0x7, 0xff556eea5d892a14, -6),
      Rom(0x7, 0xfd56edcb3f7a71b6, -5),
      Rom(0x5, 0xfb860980bc43a305, -4),
      Rom(0x7, 0xf56ea6ab0bdb7196, -4),
      Rom(0x4, 0xf5bbba31989b161a, -3),
      Rom(0x5, 0xee5ed2f396c089a4, -3),
      Rom(0x6, 0xe435d4a498288118, -3),
      Rom(0x7, 0xd6dd7e4b203758ab, -3),
      Rom(0x4, 0x62fd68c2fc5e0986, -2),
      Rom(0x4, 0xd89dcdc1faf2f34e, -2),
      Rom(0x5, 0x4c2b6654735276d5, -2),
      Rom(0x5, 0xbd86507937bc239c, -2),
      Rom(0x6, 0x2c934e5286c95b6d, -2),
      Rom(0x6, 0x993bb0f308ff2db2, -2),
      Rom(0x7, 0x036d3253b27be33e, -2),
      Rom(0x7, 0x6b19c1586ed3da2b, -2),
      Rom(0x7, 0xd03742d50505f2e3, -2),
      Rom(0x4, 0x195fa536cc33f152, -1),
      Rom(0x4, 0x495766fef4aa3da8, -1),
      Rom(0x4, 0x7802eaf7bfacfcdb, -1),
      Rom(0x4, 0xa563964c238c37b1, -1),
      Rom(0x4, 0xd17c07338deed102, -1),
      Rom(0x4, 0xfc4fee27a5bd0f68, -1),
      Rom(0x5, 0x25e3e8c9a7b84921, -1),
      Rom(0x5, 0x4e3d5ee24187ae45, -1),
      Rom(0x5, 0x756261c5a6c60401, -1),
      Rom(0x5, 0x9b598e48f821b48b, -1),
      Rom(0x5, 0xc029f15e118cf39e, -1),
      Rom(0x5, 0xe3daef574c579407, -1),
      Rom(0x6, 0x06742dc562933204, -1),
      Rom(0x6, 0x27fd7fd5fc7deaa4, -1),
      Rom(0x6, 0x487ed5110b4611a6, -1)
    };

    /**
     * The odd series' coefficients c3, c5, c7 and c9 for |r| <= 1/64, the remainder beside a table
     * entry.
     */
    constexpr Reg kAtanShortSeries[4] = {
      Rom(0x5, 0x55555555555535f0, -2, true),
      Rom(0x6, 0x666666664208b016, -3),
      Rom(0x4, 0x92491e0653ac37b8, -3, true),
      Rom(0x7, 0x1b83f4133889b2f0, -4)
    };

    /**
     * The odd series' coefficients c3, c5, ..., c13 for |r| < 3/64, used without a table entry.
     */
    constexpr Reg kAtanLongSeries[6] = {
      Rom(0x5, 0x5555555555555543, -2, true),
      Rom(0x6, 0x6666666666616b73, -3),
      Rom(0x4, 0x924924920fca4493, -3, true),
      Rom(0x7, 0x1c71c4be6f662c91, -4),
      Rom(0x5, 0xd16e0bde0b12eee8, -4, true),
      Rom(0x4, 0xe403be3e3c725aa0, -4)
    };

    /**
     * atan(y / x) for finite nonzero y and x, in the quadrant of (x, y).
     */
    [[nodiscard]] inline Ext Fpatan(
      const Ext& y,
      const Ext& x
    ) noexcept
    {
      const Reg yr = Load(y);
      const Reg xr = Load(x);
      const u64 ys = static_cast<u64>(yr.m >> 3);
      const u64 xs = static_cast<u64>(xr.m >> 3);
      const int ye = yr.e;
      const int xe = xr.e;
      // The quotient is the smaller magnitude over the larger: N / D in [0, 1].
      const bool swap = ye > xe || (ye == xe && ys > xs);
      const u64 n = swap ? xs : ys;
      const u64 d = swap ? ys : xs;
      const int a = swap ? xe : ye;
      const int b = swap ? ye : xe;
      // The table entry k: round-half-down(32 t) for t = N / D, none below t = 3/64.
      int k = 0;
      if (a - b >= -6) {
        const u128 scaled = static_cast<u128>(n) << (a - b + 6);
        const u128 m = scaled / d; // floor(64 t)
        const bool rem = scaled - m * d != 0;
        if (m >= 3) {
          const u64 mi = static_cast<u64>(m);
          const int nearest = static_cast<int>((mi & 1) == 0 ? mi / 2 : (rem ? (mi + 1) / 2 : (mi - 1) / 2));
          k = nearest < 32 ? nearest : 32;
        }
      }
      // r = (t - k/32) / (1 + t k/32), each side exact, then truncated.
      Reg num;
      Reg den;
      if (k == 0) {
        num = Reg{false, a, static_cast<u128>(n) << 3};
        den = Reg{false, b, static_cast<u128>(d) << 3};
      } else {
        const int lsb = b - 63 - 11;
        const u128 top = static_cast<u128>(n) << (a - b + 11);
        const u128 shift = (static_cast<u128>(d) * static_cast<u64>(k)) << 6;
        num = top == shift ? Reg{} : top > shift ? Truncate(false, lsb, top - shift) : Truncate(true, lsb, shift - top);
        den = Truncate(
          false, lsb, (static_cast<u128>(d) << 11) + ((static_cast<u128>(n) * static_cast<u64>(k)) << (a - b + 6))
        );
      }
      const Reg r = Divide(num, den);
      // atan(r) = r + r^3 (c3 + c5 r^2 + ...), the series skipped below 2^-40. The ROM holds two series:
      // the microcode takes the short one wherever it takes a table entry.
      Reg tail{};
      if (r.m != 0 && r.e >= -40) {
        const Reg w = Nearest(Product(r, Cut64(r)));
        const Reg w2 = Multiply(w, w);
        // The series in two halves, c3 + c7 w^2 + c11 w^4 and c5 + c9 w^2 + c13 w^4.
        Reg even;
        Reg odd;
        if (k == 0) {
          const auto& c = kAtanLongSeries;
          even = AddTruncate(Multiply(AddTruncate(Multiply(c[4], w2), c[2]), w2), c[0]);
          odd = AddTruncate(Multiply(AddTruncate(Multiply(c[5], w2), c[3]), w2), c[1]);
        } else {
          const auto& c = kAtanShortSeries;
          even = AddTruncate(Multiply(c[2], w2), c[0]);
          odd = AddTruncate(Multiply(c[3], w2), c[1]);
        }
        tail = Multiply(Nearest(Add(even, Multiply(odd, w))), Multiply(w, r));
      }
      const bool direct = !swap && !x.negative;
      Sum v;
      if (direct && k == 0) {
        v = Add(r, tail);
      } else if (direct) {
        v = Add(kAtanTable[k], AddTruncate(r, tail));
      } else {
        Reg angle = Truncate(Add(kAtanTable[k], AddTruncate(r, tail)));
        if (!swap) { // x < 0, |y| <= |x|: pi - angle
          angle.neg = !angle.neg;
          v = Add(kPi, angle);
        } else if (!x.negative) { // pi/2 - angle
          angle.neg = !angle.neg;
          v = Add(kHalfPi, angle);
        } else { // pi/2 + angle
          v = Add(kHalfPi, angle);
        }
      }
      return Deliver(v, y.negative);
    }
  } // namespace microcode

  // RN64(pi), RN64(pi/2), RN64(pi/4), RN64(3pi/4): fpatan's exact special values.
  constexpr Ext kPi64 = Finite(false, 1, 0xC90FDAA22168C235ull);
  constexpr Ext kHalfPi64 = Finite(false, 0, 0xC90FDAA22168C235ull);
  constexpr Ext kQuarterPi64 = Finite(false, -1, 0xC90FDAA22168C235ull);
  constexpr Ext kThreeQuarterPi64 = Finite(false, 1, 0x96CBE3F9990E91A8ull);

  /**
   * fpatan: arctan(y / x) in the quadrant of (x, y), with Intel's values for zeros and
   * infinities (no invalid case).
   */
  [[nodiscard]] inline Ext Fpatan(
    const Ext& y,
    const Ext& x
  ) noexcept
  {
    if (y.cls == Class::NaN || x.cls == Class::NaN) {
      return PropagateNaN(y, x);
    }
    const auto withSign = [](Ext value, const bool negative) noexcept {
      value.negative = negative;
      return value;
    };
    if (y.cls == Class::Zero) {
      return x.negative ? withSign(kPi64, y.negative) : Zero(y.negative);
    }
    if (y.cls == Class::Infinity) {
      if (x.cls == Class::Infinity) {
        return withSign(x.negative ? kThreeQuarterPi64 : kQuarterPi64, y.negative);
      }
      return withSign(kHalfPi64, y.negative);
    }
    if (x.cls == Class::Zero) {
      return withSign(kHalfPi64, y.negative);
    }
    if (x.cls == Class::Infinity) {
      return x.negative ? withSign(kPi64, y.negative) : Zero(y.negative);
    }
    return microcode::Fpatan(y, x);
  }
} // namespace fa::x87::detail
