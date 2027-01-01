// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the arctangent of a quotient in double, and as a pair of doubles.
// A changed digit of a constant changes the bound the rounding decision relies on: run
// tools/x87-oracle/X87FastProof.cpp over every routine.
#pragma once

#include "legacy/math/x87/fast/AtanTables.h"
#include "legacy/math/x87/fast/Binary64.h"
#include "platform/NanSign.h"

#include <bit>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * @brief (atan t - t) / t^3 and (asin t - t) / t^3 in t^2, lowest order first, for a result stored as a float.
   *
   * Each has the least largest error, relative to the angle, over the angles the turns leave
   * ([Remez exchange](https://en.wikipedia.org/wiki/Remez_algorithm) at 95 digits, each coefficient rounded to a
   * double before the next ones were fitted).
   */
  struct alignas(
    kTableAlignment
  ) AngleConstants
  {
    /**
     * What turns the angle of (|y|, |x|) into that of (y, x): by the signs of y (1) and x (2).
     */
    struct Side
    {
      double offset;
      double sign;
    } side[4];
    double atan3[3]; ///< Within 2^-41.4.
    double atan4[4]; ///< Within 2^-51.6, for an angle that a sum may cancel.
    double asin3[3]; ///< Within 2^-43.8.
    double limit;    ///< The largest t^2 the polynomials cover.
    double half;
  };
  inline constexpr AngleConstants kAngles = {
    {{0.0, 1.0}, {-0.0, -1.0}, {0x1.921fb54442d18p+1, -1.0}, {-0x1.921fb54442d18p+1, 1.0}},
    {-0x1.55555539dbaffp-2, 0x1.999869ca3b58cp-3, -0x1.22b46aceac03cp-3},
    {-0x1.555555554bf62p-2, 0x1.999998f3b7f1ep-3, -0x1.249080a6e7bc1p-3, 0x1.c33d4fa95b085p-4},
    {0x1.55555560d2009p-3, 0x1.3332a7e2f4aa7p-4, 0x1.6f96db020d132p-5},
    0x1.193bp-8,
    0.5
  };

  /**
   * (atan t - t) / t^3 for the arctangent rounded to a double.
   */
  constexpr Constants kAtan53P =
    {-0x1.5555555555555p-2, 0x1.999999999999ap-3, -0x1.2492492492492p-3, 0x1.c71c71c71c71cp-4};

  static_assert(
    sizeof(kAngles) == 2 * kTableAlignment && sizeof(kAtan53P) == kTableAlignment,
    "Each kernel's constants must fill cache lines of their own (docs/development/X87_MATH.md, Compiler settings)"
  );

  /**
   * Which of the tables' four offsets applies: the quotient inverted (|y| > |x|), and x negative.
   */
  [[nodiscard, gnu::always_inline]] inline int ArctangentCase(
    const bool inverted,
    const double x
  ) noexcept
  {
    return (x < 0 ? 2 : 0) + (inverted ? 1 : 0);
  }

  /**
   * Whether the case subtracts the reduced angle from its offset.
   */
  [[nodiscard, gnu::always_inline]] inline bool ArctangentSubtracts(
    const int which
  ) noexcept
  {
    return which == 1 || which == 2;
  }

  /**
   * The turn for a logarithm of the ratio in units of 2^-`kShift` quarter octaves.
   */
  template <int kShift>
  [[nodiscard, gnu::always_inline]] inline const Turn& TurnFor(
    const i64 logarithm
  ) noexcept
  {
    i64 index = logarithm >> kShift;
    index = index < kFirstTurn ? kFirstTurn : index;
    index = index > kLastTurn ? kLastTurn : index;
    return Loaded(kTurns)[index - kFirstTurn];
  }

  /**
   * How exactly Atan2() evaluates: enough for the angle's own store, or for a sum with it that may cancel.
   */
  enum class AngleFor
  {
    Store,
    Sum
  };

  /**
   * @brief fpatan(y, x) of two floats, within 2^-41.3 for a store and 2^-47 for a sum, relative.
   *
   * With g the nearest turn, t = (|y| cos g - |x| sin g) / (|x| cos g + |y| sin g) = tan(angle - g), so one division
   * serves every quotient, inverted or not.
   *
   * @return false for an infinite y, NaNs, two zeros, and a nonzero x below 2^-122 in size.
   */
  template <AngleFor kFor = AngleFor::Store>
  [[nodiscard, gnu::always_inline]] inline bool Atan2(
    const float y,
    const float x,
    double& out
  ) noexcept
  {
    const AngleConstants* const k = Loaded(&kAngles);
    const u64 yBits = std::bit_cast<std::uint32_t>(y);
    const u64 xBits = std::bit_cast<std::uint32_t>(x);
    const double ay = Abs(static_cast<double>(y));
    const double ax = Abs(static_cast<double>(x));
    const u64 xSize = xBits & 0x7FFFFFFF;
    const Turn& g = TurnFor<21>(static_cast<i64>(yBits & 0x7FFFFFFF) - static_cast<i64>(xSize));
    const double t = Fma(ay, g.cosine, -platform::Product(ax * g.sine)) / Fma(ax, g.cosine, ay * g.sine);
    const double z = t * t;
    double p;
    if constexpr (kFor == AngleFor::Store) {
      p = Fma(z * z, k->atan3[2], Fma(k->atan3[1], z, k->atan3[0]));
    } else {
      p = Fma(z * z, Fma(k->atan4[3], z, k->atan4[2]), Fma(k->atan4[1], z, k->atan4[0]));
    }
    const double angle = g.angle + Fma(t * z, p, t);
    const AngleConstants::Side& side = k->side[(yBits >> 31) | (xBits >> 31) << 1];
    out = Fma(angle, side.sign, side.offset);
    // A denormal y looks larger than it is, and a turn beyond a small angle leaves it with the error of the larger one.
    // From this x up such a y still gets the first turn, which is none.
    return z < k->limit && xSize - 1 >= 0x027FFFFF; // or a zero x
  }

  /**
   * @brief The angle of (b, a), neither negative, for a^2 + b^2 = 1 + e, |e| < 2^-21.6, within 2^-43.1, relative.
   *
   * What acos and asin give fpatan: one operand is a root rounded to 24 bits, so the angle differs from the true arc
   * function's by up to 2^-24 and the exact e has to enter. Both operands are scaled by 1 - e / 2, off by
   * 3/8 e^2 < 2^-44.6, and then sin(angle - g) = b cos g - a sin g needs no division.
   *
   * @param bb,aa The squares as floats, for the choice of g before the root is known.
   */
  [[nodiscard, gnu::always_inline]] inline double UnitAngle(
    const double b,
    const double a,
    const float bb,
    const float aa
  ) noexcept
  {
    const AngleConstants* const k = Loaded(&kAngles);
    const Turn& g = TurnFor<22>(
      static_cast<i64>(std::bit_cast<std::uint32_t>(bb)) - static_cast<i64>(std::bit_cast<std::uint32_t>(aa))
    );
    const double half = Fma(b, b, Fma(a, a, -1.0)) * k->half;
    const double t = Fma(Fma(-b, half, b), g.cosine, -platform::Product(Fma(-a, half, a) * g.sine));
    const double z = t * t;
    const double p = Fma(z * z, k->asin3[2], Fma(k->asin3[1], z, k->asin3[0]));
    return g.angle + Fma(t * z, p, t);
  }

  /**
   * @brief fpatan(y, x) as a pair within 2^-65, relative.
   *
   * t = (num - c den) / (den + c num) for the nearest c = j/64, the quotient in double-double
   * ([Dekker 1971](https://doi.org/10.1007/BF01397083)) and Taylor to the 9th power.
   *
   * @pre y and x finite, not both zero. A zero y gives 0 or pi without its sign.
   */
  [[nodiscard, gnu::always_inline]] inline Pair Atan2Pair(
    const double y,
    const double x
  ) noexcept
  {
    const double ay = Abs(y);
    const double ax = Abs(x);
    const bool inverted = ay > ax;
    const double num = inverted ? ax : ay;
    const double den = inverted ? ay : ax;
    const double j = RoundToInteger(num / den * 64.0);
    const double c = j * 0x1p-6;

    // ---- The reduced quotient ----
    const Pair cDen = ExactProduct(c, den);
    const Pair n = ExactSum(num - cDen.hi, -cDen.lo); // num - cDen.hi is exact: within a factor of 2, or c = 0
    const Pair cNum = ExactProduct(c, num);
    const Pair d = ExactSum(den, cNum.hi);
    const double dLo = d.lo + cNum.lo;
    const double t = n.hi / d.hi;
    const double tLo = (Fma(-t, d.hi, n.hi) + n.lo - t * dLo) / d.hi;

    // ---- atan(t + tLo) = t + low, then the offset ----
    const double u = t * t;
    const double p = Fma(u * u, Fma(kAtan53P[3], u, kAtan53P[2]), Fma(kAtan53P[1], u, kAtan53P[0]));
    const double low = Fma(t * u, p, Fma(-tLo, u, tLo));
    const int which = ArctangentCase(inverted, x);
    const bool subtract = ArctangentSubtracts(which);
    const double* const offset = kAtan64[which][static_cast<int>(j)];
    const Pair high = ExactSum(offset[0], subtract ? -t : t);
    const double rest = high.lo + (offset[1] + (subtract ? -low : low));
    const double hi = high.hi + rest;
    const double lo = rest - (hi - high.hi);
    return y < 0 ? Pair{-hi, -lo} : Pair{hi, lo};
  }
} // namespace fa::x87::fast
