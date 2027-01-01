// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the sine, cosine and tangent in a few double operations.
// A changed digit of a constant changes the bound the rounding decision relies on: run
// tools/x87-oracle/X87FastProof.cpp over every routine.
#pragma once

#include "legacy/math/x87/common/IntelConstants.h"
#include "legacy/math/x87/fast/Binary64.h"
#include "legacy/math/x87/fast/Constants.h"

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * @brief What a sine or cosine takes from its quadrant: v = b + b z P(z), b = one + slope h, z = h^2.
   *
   * An even quadrant gives +-sin h (b = +-h) and an odd one +-cos h (b = +-1), so neither a selection nor a
   * change of sign follows the polynomial.
   *
   * P is the polynomial of degree 4 with the least largest error, relative to the result, for |h| <= 0.7861
   * ([Remez exchange](https://en.wikipedia.org/wiki/Remez_algorithm) at 60 digits, each coefficient rounded to a
   * double before the next ones were fitted): 2^-47.4 for the sine, 2^-43.6 for the cosine.
   */
  struct TrigRow
  {
    double one;
    double slope;
    double p[5]; ///< Lowest order first.
    double unused;
  };

  [[nodiscard]] consteval TrigRow SineRow(
    const double sign
  ) noexcept
  {
    return {
      0.0,
      sign,
      {-0x1.55555555521c3p-3,
       0x1.1111110c7ed35p-7,
       -0x1.a019f92dcf017p-13,
       0x1.71d766d762d4bp-19,
       -0x1.a95f5663e672ap-26},
      0.0
    };
  }

  [[nodiscard]] consteval TrigRow CosineRow(
    const double sign
  ) noexcept
  {
    return {
      sign,
      0.0,
      {-0x1.ffffffffe9562p-2,
       0x1.55555545a7ef4p-5,
       -0x1.6c16b334f56dbp-10,
       0x1.a00eaf34f2404p-16,
       -0x1.23c7985e6a970p-22},
      0.0
    };
  }

  /**
   * Two rows at once: the sine's in the first lane, the cosine's in the second.
   */
  struct TrigRow2
  {
    Double2 one;
    Double2 slope;
    Double2 p[5];
    Double2 unused;
  };

  [[nodiscard]] consteval TrigRow2 BothRows(
    const TrigRow& sine,
    const TrigRow& cosine
  ) noexcept
  {
    TrigRow2 rows{{sine.one, cosine.one}, {sine.slope, cosine.slope}, {}, {}};
    for (int i = 0; i < 5; ++i) {
      rows.p[i] = {sine.p[i], cosine.p[i]};
    }
    return rows;
  }

  /**
   * The constants of Reduce() and the rows by quadrant.
   */
  template <class Row>
  struct alignas(
    kTableAlignment
  ) TrigTable
  {
    double quadrants; ///< 2 / pi
    double integer;   ///< 1.5 * 2^52: a sum with it has the nearest integer in its lowest bits.
    double piHigh;    ///< Intel's 66-bit pi / 2 is the exact sum of its top 53 bits
    double piLow;     ///< and the last 13.
    double unused[4];
    alignas(sizeof(Row)) Row row[4];
  };

  template <class Row>
  [[nodiscard]] consteval TrigTable<Row> MakeTrigTable(
    const Row& first,
    const Row& second,
    const Row& third,
    const Row& fourth
  ) noexcept
  {
    return {
      0x1.45f306dc9c883p-1,
      0x1.8p52,
      static_cast<double>(static_cast<u64>(detail::kPi66 >> 13)) * 0x1p-52,
      static_cast<double>(static_cast<u64>(detail::kPi66 & 0x1FFF)) * 0x1p-65,
      {},
      {first, second, third, fourth}
    };
  }

  inline constexpr TrigTable<TrigRow> kTrig =
    MakeTrigTable(SineRow(1.0), CosineRow(1.0), SineRow(-1.0), CosineRow(-1.0));

  /**
   * cos x = sin(x + pi/2): the second lane is one quadrant on.
   */
  inline constexpr TrigTable<TrigRow2> kTrig2 = MakeTrigTable(
    BothRows(SineRow(1.0), CosineRow(1.0)),
    BothRows(CosineRow(1.0), SineRow(-1.0)),
    BothRows(SineRow(-1.0), CosineRow(-1.0)),
    BothRows(CosineRow(-1.0), SineRow(1.0))
  );

  static_assert(
    sizeof(TrigRow) == 64 && sizeof(TrigRow2) == kTableAlignment,
    "A row must fill cache lines of its own (docs/development/X87_MATH.md, Compiler settings)"
  );

  /**
   * The angles Reduce() takes. Beyond the upper end k * piLow needs more than 53 bits; below the lower one the sine
   * of x is x and the cosine 1, to more bits than a register has.
   */
  constexpr double kReduceLimit = 0x1p30;
  constexpr double kReduceLeast = 0x1p-60;

  /**
   * kReduceLeast <= |x| < kReduceLimit, by the exponent.
   */
  [[nodiscard, gnu::always_inline]] inline bool IsReducible(
    const double x
  ) noexcept
  {
    return ((Bits(x) >> 52) & 0x7FF) - (1023 - 60) < 90;
  }

  /**
   * x = quadrant * (pi66 / 2) + angle, the angle rounded once.
   */
  struct ReducedAngle
  {
    double angle;
    u64 quadrant; ///< Its two lowest bits are the quadrant.
  };

  /**
   * @brief Reduces x by Intel's 66-bit pi.
   * @pre IsReducible(x), with at most 24 significant bits.
   * @return |angle| <= 0.7855, and at least 2^-27.9 where a multiple of pi / 2 was taken off, the least over all such
   * x. So sines and tangents lie between 2^-60 and 2^28 in size and cosines are at least 2^-27.9. Near a tie the
   *   quadrant may be the farther one.
   */
  template <class Row>
  [[nodiscard, gnu::always_inline]] inline ReducedAngle Reduce(
    const double x,
    const TrigTable<Row>* const table
  ) noexcept
  {
    const double quadrant = Fma(x, table->quadrants, table->integer);
    const double k = quadrant - table->integer;
    const double rest = Fma(-k, table->piHigh, x);        // exact: a multiple of 2^-52 below 1, or x itself
    return {Fma(-k, table->piLow, rest), Bits(quadrant)}; // k * piLow is exact: 30 by 13 bits
  }

  /**
   * @brief Reduce() from kReduceLimit up, in integers.
   * @pre kReduceLimit <= |x| < 2^63, with at most 24 significant bits.
   * @return |angle| <= pi/4.
   */
  [[nodiscard, gnu::cold, gnu::noinline]] inline ReducedAngle ReduceLarge(
    const double x
  ) noexcept
  {
    // In units of 2^-65, where kPi66 is pi/2: at most 2^128.
    const u64 bits = Bits(Abs(x));
    const auto significand = static_cast<detail::u128>((bits >> 29 & 0x7FFFFF) | 0x800000);
    const detail::u128 units = significand << ((bits >> 52) - 1023 - 23 + 65);
    u64 quadrant = static_cast<u64>(units / detail::kPi66);
    detail::u128 rest = units % detail::kPi66;
    bool negative = x < 0;
    if (2 * rest > detail::kPi66) {
      rest = detail::kPi66 - rest;
      ++quadrant;
      negative = !negative;
    }
    if (x < 0) {
      quadrant = 0 - quadrant;
    }
    return {static_cast<double>(rest) * (negative ? -0x1p-65 : 0x1p-65), quadrant};
  }

  /**
   * The angles a kernel answers; it returns false for the others.
   */
  enum class Angles
  {
    Any,  ///< Below 2^63, from where fsin leaves its operand.
    Small ///< Below kReduceLimit, so that the kernel calls nothing and its caller keeps nothing across a call.
  };

  enum class Trig : u64
  {
    Sine = 0,
    Cosine = 1, ///< cos x = sin(x + pi/2): one quadrant on.
  };

  /**
   * The result from the reduced angle and the quadrant's row or rows.
   */
  template <class T, class Row>
  [[nodiscard, gnu::always_inline]] inline T EvaluateTrig(
    const T angle,
    const Row& row
  ) noexcept
  {
    const T z = angle * angle;
    const T z2 = z * z;
    const T high = Fma(z2, row.p[4], Fma(row.p[3], z, row.p[2]));
    const T p = Fma(z2, high, Fma(row.p[1], z, row.p[0]));
    const T b = Fma(row.slope, angle, row.one); // exact: one of the two is zero
    return Fma(b * z, p, b);
  }

  /**
   * fsin or fcos of a value with at most 24 bits; false outside kAngles.
   */
  template <Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SinOrCos(
    const double x,
    const Trig which,
    double& out
  ) noexcept
  {
    const TrigTable<TrigRow>* const table = Loaded(&kTrig);
    ReducedAngle r;
    if (IsReducible(x)) [[likely]] {
      r = Reduce(x, table);
    } else if (Abs(x) < kReduceLeast) {
      out = which == Trig::Sine ? x : 1.0;
      return true;
    } else if (kAngles == Angles::Any && Abs(x) < 0x1p63) {
      r = ReduceLarge(x);
    } else {
      return false;
    }
    out = EvaluateTrig(r.angle, table->row[(r.quadrant + static_cast<u64>(which)) & 3]);
    return true;
  }

  /**
   * fsin and fcos of a value with at most 24 bits, in this order; false outside kAngles.
   */
  template <Angles kAngles = Angles::Any>
  [[nodiscard, gnu::always_inline]] inline bool SinCos(
    const double x,
    Double2& out
  ) noexcept
  {
    const TrigTable<TrigRow2>* const table = Loaded(&kTrig2);
    ReducedAngle r;
    if (IsReducible(x)) [[likely]] {
      r = Reduce(x, table);
    } else if (Abs(x) < kReduceLeast) {
      out = {x, 1.0};
      return true;
    } else if (kAngles == Angles::Any && Abs(x) < 0x1p63) {
      r = ReduceLarge(x);
    } else {
      return false;
    }
    out = EvaluateTrig(Double2(r.angle), table->row[r.quadrant & 3]);
    return true;
  }
} // namespace fa::x87::fast
