// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the rounding to 24 bits and the decisions whether an approximation settles one
// (legacy/math/x87/fast/Decide.h, legacy/math/X87Float.h) against exact integer arithmetic.

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/X87Float.h"
#include "legacy/math/x87/fast/Decide.h"
#include "platform/NanSign.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <vector>

/**
 * @name Why a few dropped-bit patterns prove all 2^29
 *
 * A double's low 29 bits are dropped. At fixed upper bits each rounding here adds a constant and clears those
 * bits, so its result never decreases as they grow. A nondecreasing function that has the right value at both
 * ends of an interval over which the right value is constant has it in between, so 0, the midpoint's two
 * neighbours, the midpoint and the largest pattern stand for all. The same holds for a decision, a comparison of
 * the distance from the midpoint with the margin: the distances around the margin stand for all.
 * `scfa_x87_helper_sweep` runs all 2^29 patterns, without this argument.
 */

namespace
{
  using x87ref::Decode;
  using x87ref::Dyadic;
  using x87ref::Encode;
  using x87ref::kBinary32;
  using x87ref::kBinary64;
  using x87ref::RoundTo;
  using x87ref::SameValue;
  using x87ref::u64;
  using x87ref::Wide;

  constexpr u64 kPatterns = u64{1} << 29;
  constexpr u64 kTie = kPatterns / 2;
  constexpr u64 kSign = u64{1} << 63;

  /**
   * Kept fractions: a power of two (denser below it), odd and even last bits, a carry through every bit.
   */
  constexpr u64 kHeads[] = {0, 1, 2, 0x2AAAAA, 0x555555, 0x7FFFFE, 0x7FFFFF};

  /**
   * Every interval of patterns over which a rounding is constant, by its ends, and patterns inside.
   */
  constexpr u64 kDroppedClasses[] = {0, 1, kTie / 2, kTie - 1, kTie, kTie + 1, kTie + kTie / 2, kPatterns - 1};

  [[nodiscard]] constexpr u64 MakeBits(
    const u64 biased,
    const u64 head,
    const u64 dropped
  ) noexcept
  {
    return biased << 52 | head << 29 | dropped;
  }

  [[nodiscard]] double FromBits(
    const u64 bits
  ) noexcept
  {
    return std::bit_cast<double>(bits);
  }

  /**
   * `value` to 24 bits in a double, by the definition.
   */
  template <int kWords>
  [[nodiscard]] u64 ExpectedRound24(
    const Dyadic<kWords>& value
  ) noexcept
  {
    return Encode(RoundTo(value, 24), kBinary64);
  }

  /**
   * @brief The bits every number near `value` rounds to, or nothing when two of them round differently.
   *
   * The numbers are those within `margin`, its ends counted only if `closed`. A rounding never decreases, so
   * the two outermost decide; an open end is stood for by a number closer to it than any midpoint.
   */
  template <int kWords, class Rounding>
  [[nodiscard]] std::optional<u64> SettledWithin(
    const Dyadic<kWords>& value,
    const Dyadic<kWords>& margin,
    const bool closed,
    const Rounding& round
  )
  {
    Dyadic<kWords> reach = margin;
    if (!closed && !margin.IsZero()) {
      const Dyadic<kWords> sliver{true, x87ref::CommonLsb(value, margin) - 3, Wide<kWords>(1)};
      reach = margin + sliver;
    }
    const u64 above = round(value + reach);
    const u64 below = round(value + x87ref::Negated(reach));
    return above == below ? std::optional(above) : std::nullopt;
  }

  /**
   * `margin` units in v's last place.
   */
  template <int kWords>
  [[nodiscard]] Dyadic<kWords> InUlps(
    const Dyadic<kWords>& v,
    const u64 margin
  )
  {
    return {false, v.lsb, Wide<kWords>(margin)};
  }

  /**
   * The margins the fast routines use, and the ends of the range a margin may have.
   */
  constexpr u64 kMargins[] = {1, 2, 4, 40, 300, 1024, 2048, 8192, u64{1} << 20, (u64{1} << 27) - 1};

  /**
   * The dropped patterns on both sides of a margin's edge, on both sides of the midpoint, and far away.
   */
  [[nodiscard]] std::vector<u64> PatternsAroundMargin(
    const u64 margin
  )
  {
    std::vector<u64> patterns = {0, 1, kTie, kPatterns - 1};
    for (const u64 distance : {margin - 1, margin, margin + 1, 2 * margin, 2 * margin + 1}) {
      patterns.push_back(kTie - distance);
      patterns.push_back(kTie + distance);
    }
    return patterns;
  }

  [[nodiscard]] constexpr u64 DistanceFromTie(
    const u64 bits
  ) noexcept
  {
    const u64 dropped = bits & (kPatterns - 1);
    return dropped > kTie ? dropped - kTie : kTie - dropped;
  }
} // namespace

// ---- The rounding ----------------------------------------------------------------------------------

TEST(
  X87Rounding,
  Round24EvenRoundsEveryClassAtEveryExponent
)
{
  u64 wrong = 0;
  for (u64 biased = 1; biased < 2047; ++biased) {
    for (const u64 head : kHeads) {
      for (const u64 dropped : kDroppedClasses) {
        for (const u64 sign : {u64{0}, kSign}) {
          const u64 bits = sign | MakeBits(biased, head, dropped);
          const u64 expected = ExpectedRound24(Decode<2>(bits, kBinary64));
          wrong += std::bit_cast<u64>(fa::x87::fast::Round24Even(FromBits(bits))) != expected;
          if (dropped != kTie) {
            wrong += std::bit_cast<u64>(fa::x87::fast::Round24Decided(FromBits(bits))) != expected;
          }
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
  EXPECT_EQ(std::bit_cast<u64>(fa::x87::fast::Round24Even(0.0)), 0u);
  EXPECT_EQ(std::bit_cast<u64>(fa::x87::fast::Round24Even(-0.0)), kSign);
}

/**
 * The residual moves a tie and nothing else.
 */
TEST(
  X87Rounding,
  Round24SumRoundsTheUnroundedSum
)
{
  // Its exponent reaches a denormal residual's: 1100 bits.
  constexpr int kWords = 20;
  u64 wrong = 0;
  for (const u64 biased : {u64{60}, u64{1022}, u64{1023}, u64{1024}, u64{2046}}) {
    const double halfUlp = FromBits((biased - 53) << 52);
    const double residuals[] = {0.0, std::min(halfUlp, 0x1p-1074), halfUlp * 0x1p-52, halfUlp / 2, halfUlp};
    for (const u64 head : kHeads) {
      for (const u64 dropped : kDroppedClasses) {
        for (const u64 sign : {u64{0}, kSign}) {
          const u64 bits = sign | MakeBits(biased, head, dropped);
          for (const double magnitude : residuals) {
            for (const double lo : {magnitude, -magnitude}) {
              if (biased > 1100 && magnitude == 0x1p-1074) {
                continue; // beyond the reference's integers
              }
              const auto sum = Decode<kWords>(bits, kBinary64) + Decode<kWords>(lo);
              wrong += std::bit_cast<u64>(fa::x87::fast::Round24Sum(FromBits(bits), lo)) != ExpectedRound24(sum);
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

// ---- The ranges ------------------------------------------------------------------------------------

TEST(
  X87Rounding,
  RangeChecksHoldForEveryExponentField
)
{
  for (u64 biased = 0; biased < 2048; ++biased) {
    const bool normalFloat = biased >= 1023 - 126 && biased < 1023 + 127;
    EXPECT_EQ(fa::x87::fast::IsNormalFloat(biased), normalFloat) << biased;
  }
}

// ---- The decisions ---------------------------------------------------------------------------------

/**
 * A decision never settles a rounding the error could change, and settles every one of a normal float that is farther
 * than the margin.
 */
TEST(
  X87Rounding,
  MarginInUlpsIsKeptToItsEdge
)
{
  u64 unsound = 0;
  u64 wrong = 0;
  u64 undecided = 0;
  const auto toFloat = [](const auto& value) {
    return Encode(value, kBinary32);
  };
  const auto to24 = [](const auto& value) {
    return ExpectedRound24(value);
  };
  for (const u64 margin : kMargins) {
    for (const u64 dropped : PatternsAroundMargin(margin)) {
      for (const u64 head : kHeads) {
        // Both ends of the float range, one exponent outside each, and the middle.
        for (const u64 biased : {896, 897, 898, 1022, 1023, 1148, 1149, 1150}) {
          for (const u64 sign : {u64{0}, kSign}) {
            const u64 bits = sign | MakeBits(biased, head, dropped);
            const double v = FromBits(bits);
            const Dyadic<3> value = Decode<3>(bits, kBinary64);
            const bool far = DistanceFromTie(bits) > margin;

            float single = 0.0f;
            if (fa::x87::fast::DecideFloat(v, margin, single)) {
              const auto settled = SettledWithin(value, InUlps(value, margin), false, toFloat);
              unsound += !settled;
              wrong += settled && std::bit_cast<std::uint32_t>(single) != *settled;
            } else {
              undecided += far && biased >= 897 && biased <= 1149;
            }
            double wide = 0.0;
            if (fa::x87::fast::Decide24(v, margin, wide)) {
              const auto settled = SettledWithin(value, InUlps(value, margin), false, to24);
              unsound += !settled;
              wrong += settled && std::bit_cast<u64>(wide) != *settled;
            } else {
              undecided += far && biased >= 897 && biased <= 1149;
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(unsound, 0u) << "decided, though a number within the margin rounds differently";
  EXPECT_EQ(wrong, 0u);
  EXPECT_EQ(undecided, 0u) << "declined farther than the margin from the midpoint";
}

TEST(
  X87Rounding,
  AbsoluteMarginIsKeptToItsEdge
)
{
  u64 unsound = 0;
  u64 wrong = 0;
  u64 undecided = 0;
  const auto toFloat = [](const auto& value) {
    return Encode(value, kBinary32);
  };
  const auto to24 = [](const auto& value) {
    return ExpectedRound24(value);
  };
  for (const u64 distance : {u64{0}, u64{1}, u64{17}, (u64{1} << 27) - 1, u64{1} << 27, kTie - 1, kTie}) {
    for (const u64 dropped : {kTie - distance, kTie + distance}) {
      for (const u64 head : kHeads) {
        for (const u64 biased : {896, 897, 1023, 1149, 1150}) {
          const double ulp = std::ldexp(1.0, static_cast<int>(biased) - 1023 - 52);
          const double edge = static_cast<double>(distance) * ulp;
          for (const double margin : {
                 0.0,
                 ulp * 0x1p-40,
                 edge / 2,
                 std::nextafter(edge, 0.0),
                 edge,
                 std::nextafter(edge, 1e300),
                 std::nextafter(ulp * 0x1p27, 0.0),
                 ulp * 0x1p27,
                 ulp * 0x1p28,
               }) {
            for (const u64 sign : {u64{0}, kSign}) {
              const u64 bits = sign | (MakeBits(biased, head, 0) + dropped);
              const double v = FromBits(bits);
              const u64 field = bits >> 52 & 0x7FF; // the pattern 2^29 carries
              const auto value = Decode<6>(bits, kBinary64);
              // A margin holds the rounding of v - margin and v + margin too, at most an ulp of v. What is left of it
              // is the error whose every number has to round alike. Zero, the checks' own, decides every v.
              if (margin != 0.0 && margin < ulp) {
                continue;
              }
              const double error = margin == 0.0 ? 0.0 : margin - ulp;
              const bool far = field == biased && edge > margin + ulp && margin < ulp * 0x1p27;

              float single = 0.0f;
              if (fa::x87::fast::DecideFloatWithin(v, margin, single)) {
                const auto settled = SettledWithin(value, Decode<6>(error), false, toFloat);
                unsound += !settled;
                wrong += settled && std::bit_cast<std::uint32_t>(single) != *settled;
              } else {
                undecided += far && biased >= 897 && biased <= 1149 && std::fabs(static_cast<float>(v)) > 0x1p-126f;
              }
              double wide = 0.0;
              if (fa::x87::fast::Decide24Within(v, margin, wide)) {
                const auto settled = SettledWithin(value, Decode<6>(error), false, to24);
                unsound += !settled;
                wrong += settled && std::bit_cast<u64>(wide) != *settled;
              } else {
                undecided += far && biased >= 897 && biased <= 1149 && std::fabs(static_cast<float>(v)) > 0x1p-126f;
              }
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(unsound, 0u) << "decided, though a number within the margin rounds differently";
  EXPECT_EQ(wrong, 0u);
  EXPECT_EQ(undecided, 0u) << "declined farther than the margin from the midpoint";

  // An error that is not known decides nothing.
  float single = 0.0f;
  double wide = 0.0;
  for (const double margin : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
    EXPECT_FALSE(fa::x87::fast::DecideFloatWithin(1.0, margin, single));
    EXPECT_FALSE(fa::x87::fast::Decide24Within(1.0, margin, wide));
  }
}

/**
 * Zeros, denormals, infinities and NaNs belong to the exact model.
 */
TEST(
  X87Rounding,
  DecisionsDeclineWhatHasNoMargin
)
{
  for (const double v : {
         0.0,
         0x1p-1074,
         0x1.8p-1023,
         0x1p-1000,
         0x1p1010,
         std::numeric_limits<double>::infinity(),
         std::numeric_limits<double>::quiet_NaN(),
       }) {
    for (const double signedV : {v, -v}) {
      float single = 0.0f;
      double wide = 0.0;
      EXPECT_FALSE(fa::x87::fast::DecideFloat(signedV, 1, single)) << v;
      EXPECT_FALSE(fa::x87::fast::DecideFloatWithin(signedV, 0.0, single)) << v;
      EXPECT_FALSE(fa::x87::fast::Decide24(signedV, 1, wide)) << v;
      EXPECT_FALSE(fa::x87::fast::Decide24Within(signedV, 0.0, wide)) << v;
      EXPECT_FALSE(fa::x87::fast::DecideDouble(signedV, 0.0, 0x1p-60, wide)) << v;
    }
  }
  // The least normal float: a number just below it is a denormal one, which is rounded twice.
  for (const double v : {0x1p-126, -0x1p-126}) {
    float single = 0.0f;
    double wide = 0.0;
    EXPECT_FALSE(fa::x87::fast::DecideFloatWithin(v, 0.0, single));
    EXPECT_FALSE(fa::x87::fast::Decide24Within(v, 0.0, wide));
  }
}

/**
 * The store as a double: a residual and a closed relative margin beside the nearest double.
 *
 * The margins are below 2^-54, half a unit in the last place under a power of two; the code's only one is
 * 2^-61.75. The residuals end just inside, on and just outside the midpoint the margin leaves.
 */
TEST(
  X87Rounding,
  DecideDoubleIsKeptToItsEdge
)
{
  constexpr int kWords = 6;
  u64 unsound = 0;
  u64 wrong = 0;
  u64 undecided = 0;
  constexpr u64 kFractions[] = {0, 1, 2, (u64{1} << 52) - 1, (u64{1} << 52) - 2, 0x5555555555555, 0x8000000000000};
  for (const double margin : {0x1p-55, 0x1p-60, 0x1.3p-62, 0x1p-80}) {
    for (const u64 fraction : kFractions) {
      for (const u64 biased : {u64{1023 - 1000}, u64{53}, u64{54}, u64{1022}, u64{1023}, u64{1023 + 999}}) {
        const double hi = FromBits(biased << 52 | fraction);
        const double halfUlp = std::ldexp(1.0, static_cast<int>(biased) - 1023 - 53);
        const double most = halfUlp - hi * margin;
        // Under a power of two hi is the nearest double only for half as much.
        const double below = fraction == 0 ? halfUlp / 2 : halfUlp;
        for (const double size : {
               0.0,
               halfUlp / 4,
               below - hi * margin,
               std::nextafter(below, 0.0),
               std::nextafter(most, 0.0),
               most,
               std::nextafter(most, 1.0),
               std::nextafter(halfUlp, 0.0),
               halfUlp,
             }) {
          for (const double lo : {size, -size}) {
            if (size < 0.0 || (lo < 0.0 && size > below)) {
              continue; // hi would not be the nearest double
            }
            for (const double sign : {1.0, -1.0}) {
              const auto sum = Decode<kWords>(sign * hi) + Decode<kWords>(sign * lo);
              const auto reach = Decode<kWords>(hi) * Decode<kWords>(margin);
              double out = 0.0;
              if (fa::x87::fast::DecideDouble(sign * hi, sign * lo, margin, out)) {
                const auto settled = SettledWithin(sum, reach, true, [](const auto& value) {
                  return Encode(value, kBinary64);
                });
                unsound += !settled;
                wrong += settled && std::bit_cast<u64>(out) != *settled;
              } else {
                // It may decline within rounding of the edge, and declines every sum under a power of two and
                // every value whose half unit in the last place is no normal double.
                undecided += biased > 53 && size < most * (1 - 0x1p-50) && !(fraction == 0 && lo < 0.0);
              }
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(unsound, 0u) << "decided, though a number within the margin rounds differently";
  EXPECT_EQ(wrong, 0u);
  EXPECT_EQ(undecided, 0u) << "declined farther than the margin from the midpoint";
}

// ---- X87Float: one rounding per operation -----------------------------------------------------------

namespace
{
  using fa::X87Float;

  /**
   * The register's value: the class holds one double and nothing else.
   */
  [[nodiscard]] u64 Held(
    const X87Float value
  ) noexcept
  {
    return std::bit_cast<u64>(value);
  }

  [[nodiscard]] X87Float Holding(
    const u64 bits
  ) noexcept
  {
    return std::bit_cast<X87Float>(bits);
  }

  /**
   * `value` to 24 bits with a register's exponents, then as a double holds it. Zero keeps its own rules.
   */
  template <int kWords>
  [[nodiscard]] bool IsRounded(
    const X87Float actual,
    const Dyadic<kWords>& value
  ) noexcept
  {
    return SameValue(Decode<kWords>(Held(actual), kBinary64), RoundTo(value, 24));
  }

  /**
   * Significands of 24 bits whose sums and products carry, cancel and tie.
   */
  constexpr std::uint32_t kSignificands[] =
    {0x800000, 0x800001, 0x800002, 0x800003, 0xC00000, 0xAAAAAA, 0xAAAAAB, 0xD55555, 0xFFFFFE, 0xFFFFFF};
} // namespace

TEST(
  X87Rounding,
  X87FloatRoundsEveryClassAtEveryExponent
)
{
  const X87Float zero(0.0f);
  u64 wrong = 0;
  for (u64 biased = 0; biased < 2047; ++biased) {
    for (const u64 head : kHeads) {
      for (const u64 dropped : kDroppedClasses) {
        const u64 bits = MakeBits(biased, head, dropped);
        const u64 expected = ExpectedRound24(Decode<2>(bits, kBinary64));
        wrong += Held(Holding(bits) + zero) != expected;
        wrong += bits != 0 && Held(Holding(bits | kSign) + zero) != (expected | kSign);
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Rounding,
  X87FloatOperationsRoundTheExactResultOnce
)
{
  constexpr int kWords = 6;
  u64 wrong = 0;
  for (const std::uint32_t first : kSignificands) {
    for (const std::uint32_t second : kSignificands) {
      for (int distance = -60; distance <= 60; ++distance) {
        const float x = std::ldexp(static_cast<float>(first), -23);
        const float y = std::ldexp(static_cast<float>(second), distance - 23);
        const auto a = Decode<kWords>(x);
        for (const float signedY : {y, -y}) {
          const auto b = Decode<kWords>(signedY);
          wrong += !IsRounded(X87Float(x) + X87Float(signedY), a + b);
          wrong += !IsRounded(X87Float(x) - X87Float(signedY), a + x87ref::Negated(b));
          wrong += !IsRounded(X87Float(x) * X87Float(signedY), a * b);
          wrong += !IsRounded(X87Float(x) / X87Float(signedY), QuotientWithSticky(a, b, 60));
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * Six float lanes multiply and divide without leaving the register, and only the store rounds into the float range.
 */
TEST(
  X87Rounding,
  X87FloatKeepsTheExponentUntilTheStore
)
{
  constexpr int kWords = 10;
  constexpr float kLanes[] = {
    0x1p-149f, 0x1.fffffcp-127f, 0x1p-126f, 0x1.000002p-126f, 0x1.fffffep-1f, 1.0f, 0x1.555556p0f, 0x1.fffffep127f
  };
  u64 wrong = 0;
  for (const float first : kLanes) {
    for (const float second : kLanes) {
      X87Float product(first);
      X87Float quotient(first);
      auto expected = Decode<kWords>(first);
      auto expectedQuotient = expected;
      for (int lane = 1; lane < 6; ++lane) {
        const float factor = lane % 2 != 0 ? second : -first;
        product = product * X87Float(factor);
        expected = RoundTo(expected * Decode<kWords>(factor), 24);
        wrong += Held(product) != Encode(expected, kBinary64);
        wrong += std::bit_cast<std::uint32_t>(static_cast<float>(product)) != Encode(expected, kBinary32);
        quotient = quotient / X87Float(factor);
        expectedQuotient = RoundTo(QuotientWithSticky(expectedQuotient, Decode<kWords>(factor), 60), 24);
        wrong += Held(quotient) != Encode(expectedQuotient, kBinary64);
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Rounding,
  X87FloatExactOperationsAndComparisons
)
{
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinity = std::numeric_limits<float>::infinity();
  // Up to the largest operand it accepts: a Debug build stops at a longer one.
  for (const std::int32_t value : {0, 1, -1, 0xFFFFFF, -0xFFFFFF, 0x1000000, -0x1000000}) {
    EXPECT_EQ(Held(X87Float::FromInt(value)), std::bit_cast<u64>(static_cast<double>(value))) << value;
  }
  const float values[] = {-infinity, -1.0f, -0x1p-149f, -0.0f, 0.0f, 0x1p-149f, 1.0f, 0x1.000002p0f, infinity, nan};
  // On ARM64 the engine holds a NaN with the other sign: these compare what a PC sees (platform/NanSign.h).
  const auto heldOnPc = [](const X87Float value) {
    return std::bit_cast<u64>(platform::NanToPc(std::bit_cast<double>(Held(value))));
  };
  for (const float a : values) {
    const float onPc = platform::NanToPc(a);
    EXPECT_EQ(Held(-X87Float(a)), std::bit_cast<u64>(static_cast<double>(a)) ^ kSign) << a;
    EXPECT_EQ(heldOnPc(Abs(X87Float(a))), std::bit_cast<u64>(static_cast<double>(onPc)) & ~kSign) << a;
    EXPECT_EQ(
      std::bit_cast<std::uint32_t>(platform::NanToPc(fa::FAbsX87(a))), std::bit_cast<std::uint32_t>(onPc) & 0x7FFFFFFF
    ) << a;
    EXPECT_EQ(std::bit_cast<std::uint32_t>(static_cast<float>(X87Float(a))), std::bit_cast<std::uint32_t>(a)) << a;
    for (const float b : values) {
      EXPECT_EQ(X87Float(a) < X87Float(b), a < b) << a << ' ' << b;
      EXPECT_EQ(X87Float(a) > X87Float(b), a > b) << a << ' ' << b;
      EXPECT_EQ(X87Float(a) <= X87Float(b), a <= b) << a << ' ' << b;
      EXPECT_EQ(X87Float(a) >= X87Float(b), a >= b) << a << ' ' << b;
      EXPECT_EQ(X87Float(a) == X87Float(b), a == b) << a << ' ' << b;
      EXPECT_EQ(X87Float(a) != X87Float(b), a != b) << a << ' ' << b;
    }
  }
  // Values outside the normal range leave the rounding as they are.
  EXPECT_EQ(Held(X87Float(infinity) + X87Float(1.0f)), kBinary64.Infinity());
  EXPECT_EQ(Held(X87Float(-0.0f) + X87Float(-0.0f)), kSign);
  EXPECT_EQ(Held(X87Float(1.0f) - X87Float(1.0f)), 0u);
  EXPECT_NE(Held(X87Float(infinity) - X87Float(infinity)) & ((u64{1} << 52) - 1), 0u);
}

// ---- Stored products and sums: float arithmetic first, the register's as the rest --------------------

namespace
{
  [[nodiscard]] std::uint32_t StoredBits(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  /**
   * Finite lanes whose products and sums reach every edge: zeros, denormals, the smallest normal floats, pairs
   * whose product lies on either side of the smallest normal float, and pairs whose product leaves the range.
   */
  constexpr float kStoredMagnitudes[] = {
    0.0f,
    0x1p-149f,
    0x1.fffffcp-127f,
    0x1p-126f,
    0x1.000002p-126f,
    0x1.fffffep-64f,
    0x1p-63f,
    0x1.6a09e6p-63f,
    0x1.fffffep-1f,
    0x1.555556p0f,
    0x1.fffffep63f,
    0x1p64f,
    0x1.fffffep127f
  };
} // namespace

/**
 * Each product and each sum rounded to 24 bits, the last one into a float, by exact arithmetic. With the register's
 * own steps, NaNs and infinities too, StoredSteps.AreTheRegisters compares them (tests/sim_math).
 */
TEST(
  X87Rounding,
  StoredProductsAndSumsRoundEachStepOnce
)
{
  constexpr int kWords = 10;
  std::vector<float> lanes;
  for (const float magnitude : kStoredMagnitudes) {
    lanes.push_back(magnitude);
    lanes.push_back(-magnitude);
  }
  const auto product = [](const float a, const float b) {
    return RoundTo(Decode<kWords>(a) * Decode<kWords>(b), 24);
  };
  // A sum that cancels is a zero of the arithmetic's own sign, which the other test compares.
  const auto isStored = [](const float actual, const Dyadic<kWords>& unrounded) {
    return unrounded.IsZero() || StoredBits(actual) == Encode(RoundTo(unrounded, 24), kBinary32);
  };
  u64 wrong = 0;
  for (const float a : lanes) {
    for (const float b : lanes) {
      const auto ab = product(a, b);
      wrong += StoredBits(fa::MultiplyStored(a, b)) != Encode(ab, kBinary32);
      for (const float c : lanes) {
        wrong += !isStored(fa::MultiplyAddStored(a, b, c), ab + Decode<kWords>(c));
        for (const float d : lanes) {
          const auto sum = RoundTo(ab + product(c, d), 24);
          wrong += !isStored(fa::DotStored(a, c, b, d), ab + product(c, d));
          // A third product, of the two that the first lanes leave: the second sum's cases.
          wrong += !isStored(fa::DotStored(a, c, d, b, d, a), sum + product(d, a));
          wrong += !isStored(fa::DotStored(a, c, b, b, d, c), sum + product(b, c));
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}
