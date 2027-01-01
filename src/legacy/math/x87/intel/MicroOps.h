// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the 67-bit arithmetic Intel's procedures for the transcendental instructions are made of.
#pragma once

#include "legacy/math/x87/common/WideInt.h"
#include "legacy/math/x87/intel/Round.h"

#include <algorithm>
#include <cstdlib>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  /**
   * @brief The transcendental instructions on finite operands, by the procedures of Intel's microcode.
   *
   * Registers hold 67-bit significands. An operation truncates to 67 bits unless it is named
   * otherwise, and an instruction's result is rounded once, to 64.
   *
   * @warning GUARDED(sim-parity): each width, rounding, constant and order of operations below is
   * Intel's; a correctly rounded function is not a substitute.
   * - **Why:** the last bit of a result differs from retail's on Intel, and players' simulations
   *   diverge.
   * - **Evidence:** [the
   * procedures](https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#the-procedures),
   *   [#623](https://github.com/Draiget/scfa-re/issues/623).
   * - **Guard:**
   * [`InstructionsGiveIntelsRegisters`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87SoftTests.cpp)
   *   fails when an instruction rounds correctly instead.
   * - **To change it:** measure the instruction on an Intel x87 unit again, then update this block,
   *   its doc page and its guard together.
   * @note The steps of `fsin`, `fcos`, `fptan`, `f2xm1` and `fyl2x` and their constants follow
   * [softfpu](https://github.com/robertothais/softfpu/blob/ad4975304554a005e373601792739bed129bb78a/doc/transcendentals.md),
   * under the MIT License, Copyright (c) 2026 Roberto Thais. Its full text is in [the design
   * page](https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#sources).
   */
  namespace microcode
  {
    /**
     * sign * m * 2^(e - 66), m in [2^66, 2^67) or 0.
     */
    struct Reg
    {
      bool neg = false;
      int e = 0;
      u128 m = 0;
    };

    /**
     * A result before its rounding: sign * (w + s) * 2^lsb, w an integer, s in [0, 1) nonzero iff sticky.
     */
    struct Sum
    {
      bool neg = false;
      int lsb = 0;
      u128 w = 0;
      bool sticky = false;
    };

    /**
     * w * 2^lsb truncated toward zero to 67 bits; exact when w has no more.
     */
    [[nodiscard, gnu::always_inline]] constexpr Reg Truncate(
      const bool neg,
      const int lsb,
      const u128 w
    ) noexcept
    {
      if (w == 0) {
        return Reg{};
      }
      const int p = 127 - CountLeadingZeros(w);
      return Reg{neg, lsb + p, p >= 66 ? w >> (p - 66) : w << (66 - p)};
    }

    /**
     * @brief `v` truncated toward zero to 67 bits.
     * @pre With `v.sticky` set, `v.w` has at least 67 bits. Sums meet it: bits fall below the window
     * only when the operands' exponents differ by more than 60, and then nothing cancels.
     */
    [[nodiscard, gnu::always_inline]] constexpr Reg Truncate(
      const Sum& v
    ) noexcept
    {
      return Truncate(v.neg, v.lsb, v.w);
    }

    /**
     * sign * m * 2^(e - 127) rounded to nearest, ties to even, at 64 bits; m has its top bit set.
     */
    [[nodiscard, gnu::always_inline]] constexpr Reg NearestTop(
      const bool neg,
      const int e,
      const u128 m,
      const bool sticky
    ) noexcept
    {
      constexpr u64 kHalf = u64{1} << 63;
      const u64 top = static_cast<u64>(m >> 64);
      const u64 rest = static_cast<u64>(m);
      const u64 rounded = top + ((rest | (sticky ? 1 : 0) | (top & 1)) > kHalf ? 1 : 0);
      return rounded != 0 ? Reg{neg, e, static_cast<u128>(rounded) << 3} : Reg{neg, e + 1, u128{1} << 66};
    }

    /**
     * `v` rounded to nearest, ties to even, at 64 bits. The precondition of Truncate holds here too.
     */
    [[nodiscard, gnu::always_inline]] constexpr Reg Nearest(
      const Sum& v
    ) noexcept
    {
      if (v.w == 0) {
        return Reg{};
      }
      const int leading = CountLeadingZeros(v.w);
      return NearestTop(v.neg, v.lsb + 127 - leading, v.w << leading, v.sticky);
    }

    /**
     * `v` rounded once to the 64-bit register, the instruction's result; its sign flipped if `flip`.
     */
    [[nodiscard]] inline Ext Deliver(
      const Sum& v,
      const bool flip
    ) noexcept
    {
      return Round(v.neg != flip, v.lsb + 127, v.w, v.sticky, P64);
    }

    [[nodiscard]] constexpr Sum Exact(
      const Reg& r
    ) noexcept
    {
      return Sum{r.neg, r.e - 66, r.m, false};
    }

    /**
     * A finite nonzero register, extended denormals normalized.
     */
    [[nodiscard]] constexpr Reg Load(
      const Ext& v
    ) noexcept
    {
      return Truncate(v.negative, v.exp - 63, v.sig);
    }

    [[nodiscard]] constexpr Reg WithSign(
      Reg r,
      const bool neg
    ) noexcept
    {
      r.neg = neg;
      return r;
    }

    [[nodiscard]] constexpr Reg Negated(
      const Reg& r
    ) noexcept
    {
      return WithSign(r, !r.neg);
    }

    /**
     * r * 2^power.
     */
    [[nodiscard]] constexpr Reg Scaled(
      Reg r,
      const int power
    ) noexcept
    {
      r.e += power;
      return r;
    }

    /**
     * r cut to its top 64 bits.
     */
    [[nodiscard]] constexpr Reg Cut64(
      Reg r
    ) noexcept
    {
      r.m &= ~static_cast<u128>(7);
      return r;
    }

    /**
     * a + b exactly: a 128-bit window below the larger operand's top, the rest as sticky.
     */
    [[nodiscard, gnu::always_inline]] constexpr Sum Add(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      if (b.m == 0) {
        return Exact(a);
      }
      if (a.m == 0) {
        return Exact(b);
      }
      const bool aBig = a.e > b.e || (a.e == b.e && a.m >= b.m);
      const Reg& big = aBig ? a : b;
      const Reg& small = aBig ? b : a;
      const int d = big.e - small.e;
      const u128 bw = big.m << 60;
      if (d <= 60) [[likely]] { // nothing falls below the window
        const u128 aligned = small.m << (60 - d);
        return Sum{big.neg, big.e - 126, big.neg == small.neg ? bw + aligned : bw - aligned, false};
      }
      const u128 sw = small.m << 60;
      const u128 s = d >= 128 ? 0 : sw >> d;
      const bool rest = d >= 128 || (sw << (128 - d)) != 0;
      return Sum{big.neg, big.e - 126, big.neg == small.neg ? bw + s : bw - s - (rest ? 1 : 0), rest};
    }

    /**
     * a + b exactly, b an unrounded product below |a| / 4.
     */
    [[nodiscard]] constexpr Sum AddUnrounded(
      const Reg& a,
      const Sum& b
    ) noexcept
    {
      if (b.w == 0) {
        return Exact(a);
      }
      const u128 aw = a.m << 60;
      const int shift = a.e - 126 - b.lsb;
      const u128 s = shift >= 128 ? 0 : shift >= 0 ? b.w >> shift : b.w << -shift;
      const bool rest = b.sticky || shift >= 128 || (shift > 0 && (b.w << (128 - shift)) != 0);
      return Sum{a.neg, a.e - 126, a.neg == b.neg ? aw + s : aw - s - (rest ? 1 : 0), rest};
    }

    [[nodiscard, gnu::always_inline]] constexpr Reg AddTruncate(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      return Truncate(Add(a, b));
    }

    /**
     * a * b: its top 127 or 128 bits, the rest as sticky.
     */
    [[nodiscard, gnu::always_inline]] constexpr Sum Product(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      if (a.m == 0 || b.m == 0) {
        return Sum{};
      }
      const u64 a0 = static_cast<u64>(a.m);
      const u64 b0 = static_cast<u64>(b.m);
      const u64 a1 = static_cast<u64>(a.m >> 64); // < 8
      const u64 b1 = static_cast<u64>(b.m >> 64);
      const u128 lo = static_cast<u128>(a0) * b0;
      const u128 mid = static_cast<u128>(a1) * b0 + static_cast<u128>(a0) * b1; // < 2^68
      // The product, below 2^134, is hi * 2^128 + low.
      const u128 low = lo + (mid << 64);
      const u128 hi = static_cast<u128>(a1) * b1 + (mid >> 64) + (low < lo ? 1 : 0);
      return Sum{a.neg != b.neg, a.e + b.e - 126, (hi << 122) | (low >> 6), (low & 63) != 0};
    }

    /**
     * a * b truncated to 67 bits.
     */
    [[nodiscard, gnu::always_inline]] constexpr Reg Multiply(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      const Sum v = Product(a, b);
      if (v.w == 0) {
        return Reg{};
      }
      const int high = static_cast<int>(v.w >> 127);
      return Reg{v.neg, v.lsb + 126 + high, high != 0 ? v.w >> 61 : v.w >> 60};
    }

    /**
     * a / b: its top 126 to 128 bits, the rest as sticky (b != 0).
     */
    [[nodiscard]] constexpr Sum Quotient(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      const Division v = DivideFraction(a.m << 60, b.m << 61);
      return Sum{a.neg != b.neg, a.e - b.e - 127, v.quotient, v.remainder != 0};
    }

    /**
     * a / b truncated to 67 bits (b != 0).
     */
    [[nodiscard]] constexpr Reg Divide(
      const Reg& a,
      const Reg& b
    ) noexcept
    {
      return Truncate(Quotient(a, b));
    }

    /**
     * c[first] + c[first + step] q + c[first + 2 step] q^2 + ..., from the highest term: each product
     * truncated to 67 bits, each sum rounded at 64.
     */
    template <int N>
    [[nodiscard, gnu::always_inline]] constexpr Reg Horner(
      const Reg (&c)[N],
      const Reg& q,
      const int first = 0,
      const int step = 1
    ) noexcept
    {
      int i = first + (N - 1 - first) / step * step;
      Reg sum = c[i];
      while ((i -= step) >= first) {
        sum = Nearest(Add(Multiply(sum, q), c[i]));
      }
      return sum;
    }

    /**
     * c[0] q + c[1] q^2 + ... in two halves, q2 standing for q^2.
     */
    template <int N>
    [[nodiscard, gnu::always_inline]] constexpr Sum SplitSeries(
      const Reg (&c)[N],
      const Reg& q,
      const Reg& q2
    ) noexcept
    {
      return Add(Multiply(Horner(c, q2, 0, 2), q), Multiply(Horner(c, q2, 1, 2), q2));
    }

    /**
     * A ROM constant: its 67-bit significand, without the flag that the ROM stores above it.
     */
    [[nodiscard]] constexpr Reg Rom(
      const u64 hi,
      const u64 lo,
      const int e,
      const bool neg = false
    ) noexcept
    {
      return Reg{neg, e, (static_cast<u128>(hi) << 64) | lo};
    }

    constexpr Reg kOne = Rom(0x4, 0x0000000000000000, 0);
  } // namespace microcode
} // namespace fa::x87::detail
