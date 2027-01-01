// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the operations on doubles the software x87 is built from
// (legacy/math/x87/common/HostFp.h) and the exact sum and product of its kernels
// (legacy/math/x87/fast) against exact integer arithmetic.

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/x87/common/HostFp.h"
#include "legacy/math/x87/common/IeeeBits.h"
#include "legacy/math/x87/common/WideInt.h"
#include "legacy/math/x87/fast/AtanKernel.h"
#include "legacy/math/x87/fast/Binary64.h"
#include "legacy/math/x87/fast/ErrorBound.h"
#include "legacy/math/x87/fast/ExpKernel.h"
#include "legacy/math/x87/fast/LogKernel.h"
#include "legacy/math/x87/fast/TrigKernel.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace
{
  using x87ref::Decode;
  using x87ref::Dyadic;
  using x87ref::Encode;
  using x87ref::kBinary64;
  using x87ref::RoundTo;
  using x87ref::SameValue;
  using x87ref::u128;
  using x87ref::u64;
  using x87ref::Wide;

  constexpr u64 kFractionMask = (u64{1} << 52) - 1;

  /**
   * Fractions at which sums and products carry through every bit, cancel or tie.
   */
  constexpr u64 kFractions[] =
    {0, 1, 2, 3, kFractionMask, kFractionMask - 1, u64{1} << 51, u64{1} << 26, 0x5555555555555, 0xAAAAAAAAAAAAA};

  /**
   * (-1)^negative * 2^exponent * 1.fraction.
   */
  [[nodiscard]] double Make(
    const int exponent,
    const u64 fraction,
    const bool negative = false
  ) noexcept
  {
    return std::bit_cast<double>(
      static_cast<u64>(negative) << 63 | static_cast<u64>(exponent + 1023) << 52 | (fraction & kFractionMask)
    );
  }

  [[nodiscard]] u64 Bits(
    const double value
  ) noexcept
  {
    return std::bit_cast<u64>(value);
  }

  /**
   * Whether the pair is the rounded `exact` and exactly what that rounding left.
   */
  template <int kWords>
  [[nodiscard]] bool IsExactPair(
    const fa::x87::fast::Pair& pair,
    const Dyadic<kWords>& exact
  ) noexcept
  {
    const auto hi = Decode<kWords>(pair.hi);
    return SameValue(hi, RoundTo(exact, 53, -1074)) && SameValue(hi + Decode<kWords>(pair.lo), exact);
  }
} // namespace

/**
 * Every exponent distance a residual can have, and beyond, in both orders and with both signs.
 */
TEST(
  X87Double,
  ExactSumLosesNothing
)
{
  constexpr int kWords = 6;
  u64 wrong = 0;
  for (int distance = -120; distance <= 120; ++distance) {
    for (const u64 first : kFractions) {
      for (const u64 second : kFractions) {
        for (const bool negative : {false, true}) {
          const double a = Make(0, first);
          const double b = Make(distance, second, negative);
          wrong += !IsExactPair(fa::x87::fast::ExactSum(a, b), Decode<kWords>(a) + Decode<kWords>(b));
        }
      }
    }
  }
  x87ref::Sequence random(1);
  for (int i = 0; i < 200'000; ++i) {
    const u64 signs = random.Next();
    const double a = Make(random.Between(-60, 60), static_cast<u64>(random.Pattern()), (signs & 1) != 0);
    const double b = Make(random.Between(-60, 60), static_cast<u64>(random.Pattern()), (signs & 2) != 0);
    wrong += !IsExactPair(fa::x87::fast::ExactSum(a, b), Decode<kWords>(a) + Decode<kWords>(b));
  }
  // A sum is exact down to the smallest denormals.
  for (const double a : {0x1p-1022, 0x1.8p-1022, 0x1p-1074, 0x1.fffffffffffffp-1000}) {
    for (const double b : {0x1p-1074, -0x1p-1074, -0x1.8p-1022, 0x1.0000000000001p-1022}) {
      wrong += !IsExactPair(fa::x87::fast::ExactSum(a, b), Decode<kWords>(a) + Decode<kWords>(b));
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Double,
  ExactProductLosesNothing
)
{
  constexpr int kWords = 3;
  u64 wrong = 0;
  // The residual's last bit is 2^-104 of the product's leading one: a double down to 2^-969.
  for (const int exponent : {-969, -500, 0, 1021}) {
    for (const u64 first : kFractions) {
      for (const u64 second : kFractions) {
        for (const bool negative : {false, true}) {
          const double a = Make(exponent / 2, first);
          const double b = Make(exponent - exponent / 2, second, negative);
          wrong += !IsExactPair(fa::x87::fast::ExactProduct(a, b), Decode<kWords>(a) * Decode<kWords>(b));
        }
      }
    }
  }
  x87ref::Sequence random(2);
  for (int i = 0; i < 200'000; ++i) {
    const double a = Make(random.Between(-400, 400), static_cast<u64>(random.Pattern()), (random.Next() & 1) != 0);
    const double b = Make(random.Between(-400, 400), static_cast<u64>(random.Pattern()));
    wrong += !IsExactPair(fa::x87::fast::ExactProduct(a, b), Decode<kWords>(a) * Decode<kWords>(b));
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * One rounding: where rounding the product first would change the sum, and into the denormals.
 */
TEST(
  X87Double,
  FmaRoundsOnce
)
{
  if (!fa::x87::detail::kHardwareFma) {
    GTEST_SKIP() << "no instruction for it here, so no fast path runs; Android's library rounds small results twice";
  }
  constexpr int kWords = 8;
  u64 wrong = 0;
  const auto check = [&wrong](const double a, const double b, const double c) {
    const auto exact = Decode<kWords>(a) * Decode<kWords>(b) + Decode<kWords>(c);
    if (!exact.IsZero()) {
      wrong += Bits(fa::x87::detail::Fma(a, b, c)) != Encode(exact, kBinary64);
    }
  };
  for (const u64 first : kFractions) {
    for (const u64 second : kFractions) {
      const double a = Make(0, first);
      const double b = Make(0, second);
      const double product = a * b;
      for (const double c : {-product, product, 0.0, 0x1p-53, -0x1p-53, 0x1p-106, 0x1p53, -0x1p54, 0x1p100}) {
        check(a, b, c);
      }
      // The product's leading bit falls on either side of the smallest denormal.
      for (int exponent = -1080; exponent <= -1020; ++exponent) {
        check(Make(-500, first), Make(exponent + 500, second), 0.0);
        check(Make(-500, first), Make(exponent + 500, second), 0x1p-1070);
      }
    }
  }
  x87ref::Sequence random(3);
  for (int i = 0; i < 200'000; ++i) {
    const double a = Make(random.Between(-40, 40), static_cast<u64>(random.Pattern()));
    const double b = Make(random.Between(-40, 40), static_cast<u64>(random.Pattern()), (random.Next() & 1) != 0);
    check(a, b, Make(random.Between(-120, 120), static_cast<u64>(random.Pattern())));
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * r is the double nearest sqrt(n) exactly when n lies between the squares of r's two midpoints.
 */
TEST(
  X87Double,
  SqrtIsTheNearestDouble
)
{
  const auto isNearest = [](const u64 fraction, const int exponent) {
    const double a = Make(exponent, fraction);
    const double root = fa::x87::detail::Sqrt(a);
    // a = n * 4^k and root = r * 2^k, n of 105 or 106 bits, r of 53.
    const int shift = (exponent & 1) != 0 ? 53 : 52;
    const u128 n = static_cast<u128>(fraction | u64{1} << 52) << shift;
    const auto value = Decode<2>(root);
    const u128 twice = value.magnitude.Low() * 2;
    return 2 * value.lsb == exponent - 52 - shift && (twice - 1) * (twice - 1) < 4 * n &&
      4 * n < (twice + 1) * (twice + 1);
  };
  u64 wrong = 0;
  for (const u64 fraction : kFractions) {
    for (int exponent = -1022; exponent <= 1023; ++exponent) {
      wrong += !isNearest(fraction, exponent);
    }
  }
  x87ref::Sequence random(4);
  for (int i = 0; i < 200'000; ++i) {
    wrong += !isNearest(static_cast<u64>(random.Pattern()) & kFractionMask, random.Between(-1022, 1023));
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Double,
  BitOperations
)
{
  for (int n = -1022; n <= 1023; ++n) {
    EXPECT_EQ(Bits(fa::x87::detail::PowerOfTwo(n)), Encode(Dyadic<2>{false, n, Wide<2>(1)}, kBinary64)) << n;
  }
  for (const double value : {0.0, 0x1p-1074, 1.5, 0x1.fffffffffffffp1023, std::numeric_limits<double>::infinity()}) {
    for (const double a : {value, -value}) {
      EXPECT_EQ(fa::x87::detail::Bits(a), Bits(a));
      EXPECT_EQ(Bits(fa::x87::detail::FromBits(Bits(a))), Bits(a));
      EXPECT_EQ(Bits(fa::x87::detail::Abs(a)), Bits(a) & (~u64{0} >> 1));
    }
  }
}

/**
 * The kernels' conversion to an integer: ties to even at every binade below 2^51.
 */
TEST(
  X87Double,
  RoundToIntegerTakesTiesToEven
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const double value) {
    const auto expected = RoundTo(Decode<2>(value), 53, 0);
    wrong += !SameValue(Decode<2>(fa::x87::fast::RoundToInteger(value)), expected);
  };
  for (int exponent = -70; exponent < 51; ++exponent) {
    for (const u64 fraction : kFractions) {
      check(Make(exponent, fraction));
      check(Make(exponent, fraction, true));
    }
  }
  for (int twice = -4096; twice <= 4096; ++twice) {
    const double tie = twice * 0.5;
    check(tie);
    check(std::nextafter(tie, -1e9));
    check(std::nextafter(tie, 1e9));
  }
  EXPECT_EQ(wrong, 0u);
}
