// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): fyl2x on every register value, by Intel's procedure (MicroOps.h).
#pragma once

#include "legacy/math/x87/intel/MicroOps.h"

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  namespace microcode
  {
    constexpr Reg kLog2E = Rom(0x5, 0xc551d94ae0bf85de, 0);

    /**
     * The terms after v log2(e) of log2(m / c), v = 2 (m - c) / (m + c).
     */
    constexpr Reg kLogNear[3] =
      {Rom(0x7, 0xb1c2770e81287c11, -4), Rom(0x4, 0x9ddb14064a5d30bd, -6), Rom(0x6, 0x98879b87934f12e0, -9)};

    /**
     * The terms after z of log2(x), z = 2 log2(e) (x - 1) / (x + 1), relative to z: 7/8 < x < 9/8.
     */
    constexpr Reg kLogSeries[6] = {
      Rom(0x5, 0x1ff4ffeb20ed1749, -5),
      Rom(0x5, 0xe8cd07eb1827434a, -9),
      Rom(0x4, 0x0e54061b26dd6dc2, -12),
      Rom(0x6, 0x1008a69627c92fb9, -16),
      Rom(0x4, 0xc41e6ced287a2468, -19),
      Rom(0x7, 0xdadd4ea3c3fee620, -23)
    };

    /**
     * log2(c) for c = 65/64, 67/64, ..., 127/64: 40 bits, then what they leave.
     */
    constexpr Reg kLogLeading[32] = {
      Rom(0x5, 0xb9e5a170b8000000, -6), Rom(0x4, 0x3ace27e8a8000000, -4), Rom(0x6, 0xf210902b68000000, -4),
      Rom(0x4, 0xcaba789e28000000, -3), Rom(0x6, 0x130af40bc0000000, -3), Rom(0x7, 0x527b930c98000000, -3),
      Rom(0x4, 0x44c1f6b4c0000000, -2), Rom(0x4, 0xdc4933a930000000, -2), Rom(0x5, 0x70068e7ef8000000, -2),
      Rom(0x6, 0x002958c588000000, -2), Rom(0x6, 0x8cdd829fd8000000, -2), Rom(0x7, 0x164beb4a58000000, -2),
      Rom(0x7, 0x9c9aa879d8000000, -2), Rom(0x4, 0x0ff6a2e5e8000000, -1), Rom(0x4, 0x50327ea878000000, -1),
      Rom(0x4, 0x8f107509c8000000, -1), Rom(0x4, 0xcc9f1aad28000000, -1), Rom(0x5, 0x08ec1fa618000000, -1),
      Rom(0x5, 0x440461c228000000, -1), Rom(0x5, 0x7df3fd0780000000, -1), Rom(0x5, 0xb6c65a9d88000000, -1),
      Rom(0x5, 0xee863e4d40000000, -1), Rom(0x6, 0x253dd2c1b8000000, -1), Rom(0x6, 0x5af6b4ab30000000, -1),
      Rom(0x6, 0x8fb9fce388000000, -1), Rom(0x6, 0xc39049af30000000, -1), Rom(0x6, 0xf681c731a0000000, -1),
      Rom(0x7, 0x2896372a50000000, -1), Rom(0x7, 0x59d4f80cb8000000, -1), Rom(0x7, 0x8a450b8380000000, -1),
      Rom(0x7, 0xb9ed1c6ce8000000, -1), Rom(0x7, 0xe8d3845df0000000, -1)
    };
    constexpr Reg kLogTrailing[32] = {Rom(0x6, 0xeb3ac8ec0ef73f7b, -47, true), Rom(0x6, 0x54c308b454666de9, -50, true),
                                      Rom(0x5, 0xdd31d962d3728cbd, -45),       Rom(0x7, 0x0d0fa8f9603ad3a6, -44),
                                      Rom(0x7, 0x65fba4491dcec753, -46),       Rom(0x6, 0x90370b4a9afdc5fb, -45, true),
                                      Rom(0x5, 0xbae584b82d3cad27, -43),       Rom(0x6, 0xf66cc899b64b03f7, -43),
                                      Rom(0x4, 0xbc302ffa76fafcba, -43, true), Rom(0x7, 0x579aa293ec16410a, -45, true),
                                      Rom(0x5, 0x09d7c40d7979ec5b, -48),       Rom(0x4, 0xa981811ab5110ccf, -44, true),
                                      Rom(0x5, 0x96f9d730f685c776, -43, true), Rom(0x6, 0x80cc6bcb9bfa9853, -43, true),
                                      Rom(0x5, 0x439e15a52a31604a, -43),       Rom(0x7, 0xc8080ecc61a98814, -43),
                                      Rom(0x6, 0xb26f28dbf40b7bc0, -44, true), Rom(0x5, 0x54b383b0e8a55627, -42),
                                      Rom(0x4, 0x7c6ef4a49bc59135, -42),       Rom(0x4, 0xd75c658d602e66b0, -42),
                                      Rom(0x6, 0xb626820f81ca95da, -43, true), Rom(0x5, 0xc813d56efe4338fe, -44),
                                      Rom(0x7, 0xc5a0375163ec8d56, -42),       Rom(0x5, 0x050809db75675c90, -42, true),
                                      Rom(0x7, 0xe12f8672e55de96c, -43, true), Rom(0x4, 0x35ebd376a70d849b, -42),
                                      Rom(0x6, 0x492ba487dfb264b3, -45, true), Rom(0x6, 0x74e5008e379faa7c, -42, true),
                                      Rom(0x5, 0x077f1f5f0cc82aab, -42),       Rom(0x5, 0x007eeaa99f8ef14d, -45),
                                      Rom(0x4, 0xa83eb6e0f93f7a44, -42),       Rom(0x4, 0x66c525173dae9cf5, -44)};

    /**
     * log2(x) for finite positive x other than 1, truncated to 67 bits.
     */
    [[nodiscard]] inline Reg Log2(
      const Reg& x
    ) noexcept
    {
      constexpr Reg kSevenEighths = Rom(0x7, 0x0000000000000000, -1);
      constexpr Reg kNineEighths = Rom(0x4, 0x8000000000000000, 0);
      if ((x.e == -1 && x.m > kSevenEighths.m) || (x.e == 0 && x.m < kNineEighths.m)) {
        // z = 2 log2(e) (x - 1) / (x + 1), then z + z (c1 z^2 + ...).
        const Reg numerator = AddTruncate(x, Negated(kOne)); // exact
        const Reg z = Divide(Multiply(Scaled(kLog2E, 1), numerator), AddTruncate(x, kOne));
        const Reg q = Nearest(Product(z, Cut64(z)));
        const Reg series = Nearest(SplitSeries(kLogSeries, q, Multiply(q, q)));
        return Truncate(AddUnrounded(z, Product(series, z)));
      }
      // x = 2^E m: E + log2(c) + log2(m / c), c the middle of m's 1/32 interval. log2(c) is the sum of
      // a 40-bit leading part and a trailing one, so E joins it exactly.
      const Reg m = Scaled(x, -x.e);
      const auto index = static_cast<unsigned>(m.m >> 61) - 32;
      const Reg c = Truncate(false, -6, 65 + 2 * index);
      const Reg v = Nearest(Quotient(Scaled(AddTruncate(m, Negated(c)), 1), Nearest(Add(m, c))));
      const Reg q = Multiply(v, v);
      const Reg series = Nearest(Add(Multiply(v, kLog2E), Multiply(Multiply(Horner(kLogNear, q), q), v)));
      const Reg exponent = Truncate(x.e < 0, 0, static_cast<u128>(std::abs(x.e)));
      return AddTruncate(AddTruncate(exponent, kLogLeading[index]), AddTruncate(kLogTrailing[index], series));
    }

    /**
     * y * log2(x) for finite nonzero y and finite positive x other than 1.
     */
    [[nodiscard]] inline Ext TimesLog2(
      const Ext& y,
      const Ext& x
    ) noexcept
    {
      return Deliver(Product(Load(y), Log2(Load(x))), false);
    }
  } // namespace microcode

  /**
   * fyl2x: y * log2(x) as one operation, with Intel's values for the special operands.
   */
  [[nodiscard]] inline Ext Fyl2x(
    const Ext& y,
    const Ext& x
  ) noexcept
  {
    if (y.cls == Class::NaN || x.cls == Class::NaN) {
      return PropagateNaN(y, x);
    }
    if (x.negative && x.cls != Class::Zero) {
      return Indefinite();
    }
    if (x.cls == Class::Zero) { // log2(0) = -inf: 0 * inf is invalid
      return y.cls == Class::Zero ? Indefinite() : Infinity(!y.negative);
    }
    if (x.cls == Class::Infinity) {
      return y.cls == Class::Zero ? Indefinite() : Infinity(y.negative);
    }
    const bool isOne = x.exp == 0 && x.sig == kIntegerBit;
    const bool logNegative = x.exp < 0;
    if (y.cls == Class::Infinity) { // log2(1) = 0: 0 * inf is invalid
      return isOne ? Indefinite() : Infinity(y.negative != logNegative);
    }
    if (y.cls == Class::Zero || isOne) {
      return Zero(y.negative != logNegative);
    }
    return microcode::TimesLog2(y, x);
  }
} // namespace fa::x87::detail
