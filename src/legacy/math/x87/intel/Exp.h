// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): f2xm1 on every register value, by Intel's procedure (MicroOps.h).
#pragma once

#include "legacy/math/x87/intel/Convert.h"
#include "legacy/math/x87/intel/MicroOps.h"

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  namespace microcode
  {
    constexpr Reg kLn2 = Rom(0x5, 0x8b90bfbe8e7bcd5e, -1);

    /**
     * The terms of 2^d - 1 after d ln 2, d the distance from a table point: even powers, then odd.
     */
    constexpr Reg kExpNearEven[3] =
      {Rom(0x4, 0x0000000000000000, -1), Rom(0x5, 0x55555555397fffd4, -5), Rom(0x5, 0xb05c3dd3901cea50, -10)};
    constexpr Reg kExpNearOdd[3] =
      {Rom(0x5, 0x555555555555584f, -3), Rom(0x4, 0x44444444250ced0c, -7), Rom(0x6, 0x806988938f4f2318, -13)};

    /**
     * The terms after t + t^2 / 2 of e^t - 1, t = x ln 2, |x| < 1/4: even powers, then odd.
     */
    constexpr Reg kExpEven[5] = {
      Rom(0x5, 0x555555555555558b, -5),
      Rom(0x5, 0xb05b05b05afd42f4, -10),
      Rom(0x6, 0x806806815d1b6d8a, -16),
      Rom(0x4, 0x9f93e0ef41d6086b, -22),
      Rom(0x4, 0x7c5b695d0d1289a8, -29)
    };
    constexpr Reg kExpOdd[5] = {
      Rom(0x5, 0x555555555555558e, -3),
      Rom(0x4, 0x44444444443db621, -7),
      Rom(0x6, 0x8068068163b44194, -13),
      Rom(0x5, 0xc778d8e0384c73ab, -19),
      Rom(0x6, 0xba8b65b40f9c0ce8, -26)
    };

    /**
     * 2^c - 1 for c = 66/128, 70/128, ..., 126/128, then 33/128, 35/128, ..., 63/128; below, for -c.
     */
    constexpr Reg kExpPositivePoints[32] = {
      Rom(0x6, 0xdfb23c651a2ef221, -2), Rom(0x7, 0x5feb564267c8bf6f, -2), Rom(0x7, 0xe2f336cf4e62105d, -2),
      Rom(0x4, 0x346ccda249764072, -1), Rom(0x4, 0x78d74c8abb9b15cc, -1), Rom(0x4, 0xbec14fef2727c5cf, -1),
      Rom(0x5, 0x06333daef2b2594d, -1), Rom(0x5, 0x4f35aabcfedfa1f6, -1), Rom(0x5, 0x99d15c278afd7b60, -1),
      Rom(0x5, 0xe60f4825e0e9123e, -1), Rom(0x6, 0x33f8972be8a5a511, -1), Rom(0x6, 0x8396a503c4bdc688, -1),
      Rom(0x6, 0xd4f301ed9942b846, -1), Rom(0x7, 0x281773c59ffb139f, -1), Rom(0x7, 0x7d0df730ad13bb90, -1),
      Rom(0x7, 0xd3e0c0cf486c1748, -1), Rom(0x6, 0x42e1f899b0626a74, -3), Rom(0x6, 0xad8abf253fe1928c, -3),
      Rom(0x7, 0x195cda0bb0cb0b54, -3), Rom(0x7, 0x865b862751c90800, -3), Rom(0x7, 0xf48a09590037417f, -3),
      Rom(0x4, 0x31f5d950a896dc70, -2), Rom(0x4, 0x6a41ed1d00577251, -2), Rom(0x4, 0xa32af0d7d3de672e, -2),
      Rom(0x4, 0xdcb299fddd0d63b3, -2), Rom(0x5, 0x16daa2cf6641c113, -2), Rom(0x5, 0x51a4ca5d920ec52f, -2),
      Rom(0x5, 0x8d12d497c7fd252c, -2), Rom(0x5, 0xc9268a5946b701c5, -2), Rom(0x6, 0x05e1b976dc08b077, -2),
      Rom(0x6, 0x434634ccc31fc770, -2), Rom(0x6, 0x8155d44ca973081c, -2)
    };
    constexpr Reg kExpNegativePoints[32] = {
      Rom(0x4, 0xcee3bed56eedb76c, -2, true), Rom(0x5, 0x0c4875296f5bc8b2, -2, true),
      Rom(0x5, 0x485c64a56c12cc8a, -2, true), Rom(0x5, 0x8326c4b169aca966, -2, true),
      Rom(0x5, 0xbcaea51f6197f61f, -2, true), Rom(0x5, 0xf4faef0468eb03de, -2, true),
      Rom(0x6, 0x2c12658d30048af2, -2, true), Rom(0x6, 0x61fba6cdf48059b2, -2, true),
      Rom(0x6, 0x96bd2c8dfe7a5ffb, -2, true), Rom(0x6, 0xca5d4d0ec1916d43, -2, true),
      Rom(0x6, 0xfce23bceb994e239, -2, true), Rom(0x7, 0x2e520a481a4561a5, -2, true),
      Rom(0x7, 0x5eb2a8ab6910265f, -2, true), Rom(0x7, 0x8e09e696172efefc, -2, true),
      Rom(0x7, 0xbc5d73c5321bfb9e, -2, true), Rom(0x7, 0xe9b2e0c43fcf88c8, -2, true),
      Rom(0x5, 0x3c94402c0c863f24, -3, true), Rom(0x5, 0x8661eccf4ca790d2, -3, true),
      Rom(0x5, 0xcf6413b5d2cca73f, -3, true), Rom(0x6, 0x179ce61cdcdce7db, -3, true),
      Rom(0x6, 0x5f0e8f35f84645cf, -3, true), Rom(0x6, 0xa5bb3437adf1164b, -3, true),
      Rom(0x6, 0xeba4f46e003a775a, -3, true), Rom(0x7, 0x30cde94abb7410d5, -3, true),
      Rom(0x7, 0x75382675996699ad, -3, true), Rom(0x7, 0xb8e5b9dc385331ad, -3, true),
      Rom(0x7, 0xfbd8abc1e5ee49f2, -3, true), Rom(0x4, 0x1f097f679f66c1db, -2, true),
      Rom(0x4, 0x3fcb5810d1604f33, -2, true), Rom(0x4, 0x6032dbad3f462152, -2, true),
      Rom(0x4, 0x8041035735be183c, -2, true), Rom(0x4, 0x9ff6c57a12a08945, -2, true)
    };

    /**
     * 2^x - 1 for 0 < |x| < 1.
     */
    [[nodiscard]] inline Ext ExpMinusOne(
      const Ext& x
    ) noexcept
    {
      const Reg v = Load(x);
      const Sum scaled = Product(v, kLn2);
      if (v.e < -68) {
        return Deliver(scaled, false);
      }
      if (v.e < -2) { // |x| < 1/4: one series, t + (t^2 / 2 + ...)
        const Reg t = Truncate(scaled);
        const Reg q = Multiply(t, Nearest(scaled));
        const Reg even = Multiply(Nearest(Product(Horner(kExpEven, q), q)), q);
        const Reg odd = Multiply(Nearest(Product(Horner(kExpOdd, q), q)), t);
        return Deliver(Add(t, Nearest(Add(Scaled(q, -1), Nearest(Add(even, odd))))), false);
      }
      // 2^x - 1 = (2^c - 1) + 2^c (2^(x - c) - 1), c the middle of x's interval: intervals of 1/64
      // below 1/2 and of 1/32 above, c in 128ths.
      const bool fine = v.e < -1;
      const auto interval = static_cast<unsigned>(v.m >> (66 - v.e - (fine ? 6 : 5))) - 16;
      const unsigned point = fine ? 33 + 2 * interval : 66 + 4 * interval;
      const Reg base = (v.neg ? kExpNegativePoints : kExpPositivePoints)[fine ? 16 + interval : interval];
      const Reg d = AddTruncate(v, Truncate(!v.neg, -7, point)); // exact
      const Reg t = Nearest(Product(d, kLn2));
      const Reg q = Multiply(t, t);
      const Reg partial = Nearest(Add(t, Multiply(Horner(kExpNearEven, q), q)));
      const Reg e = Nearest(Add(partial, Multiply(Multiply(Horner(kExpNearOdd, q), q), t)));
      return Deliver(Add(base, Multiply(Nearest(Add(kOne, base)), e)), false);
    }
  } // namespace microcode

  /**
   * f2xm1: 2^x - 1 for |x| <= 1. Beyond it the instruction is undefined; Intel leaves the operand.
   */
  [[nodiscard]] inline Ext F2xm1(
    const Ext& x
  ) noexcept
  {
    switch (x.cls) {
    case Class::NaN:
      return Quiet(x);
    case Class::Zero:
      return x;
    case Class::Infinity:
      return x.negative ? Negate(kFld1) : x;
    case Class::Finite:
      break;
    }
    if (x.sig == kIntegerBit && x.exp == 0) { // +-1: 1 or -1/2
      return x.negative ? Finite(true, -1, kIntegerBit) : kFld1;
    }
    return x.exp >= 0 ? x : microcode::ExpMinusOne(x);
  }
} // namespace fa::x87::detail
