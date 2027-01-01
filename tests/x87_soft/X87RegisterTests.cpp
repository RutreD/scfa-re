// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87 register (legacy/math/x87/intel), its loads, stores,
// conversions and basic arithmetic, against exact integer arithmetic.

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/x87/intel/Arithmetic.h"
#include "legacy/math/x87/intel/Convert.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace
{
  using fa::x87::detail::Class;
  using fa::x87::detail::Ext;
  using fa::x87::detail::kIntegerBit;
  using fa::x87::detail::kMaxExp;
  using fa::x87::detail::kMinExp;
  using fa::x87::detail::kQuietBit;
  using x87ref::Decode;
  using x87ref::Dyadic;
  using x87ref::Encode;
  using x87ref::Format;
  using x87ref::kBinary32;
  using x87ref::kBinary64;
  using x87ref::RoundTo;
  using x87ref::SameValue;
  using x87ref::u128;
  using x87ref::u64;
  using x87ref::Wide;
  namespace detail = fa::x87::detail;

  [[nodiscard]] float FloatOf(
    const std::uint32_t bits
  ) noexcept
  {
    return std::bit_cast<float>(bits);
  }

  template <int kWords>
  [[nodiscard]] Dyadic<kWords> Value(
    const Ext& a
  ) noexcept
  {
    return {a.negative, a.exp - 63, Wide<kWords>(a.sig)};
  }

  /**
   * Whether the register is `expected` in its one form: normalized above the smallest exponent.
   */
  template <int kWords>
  [[nodiscard]] bool Holds(
    const Ext& actual,
    const Dyadic<kWords>& expected
  ) noexcept
  {
    if (expected.IsZero()) {
      return actual.cls == Class::Zero && actual.negative == expected.negative;
    }
    return actual.cls == Class::Finite && ((actual.sig & kIntegerBit) != 0 || actual.exp == kMinExp) &&
      SameValue(Value<kWords>(actual), expected);
  }

  /**
   * `exact` rounded to a register under precision control: `bits` wide, the extended exponent range.
   */
  template <int kWords>
  [[nodiscard]] bool HoldsRounded(
    const Ext& actual,
    const Dyadic<kWords>& exact,
    const int bits
  ) noexcept
  {
    const Dyadic<kWords> rounded = RoundTo(exact, bits, kMinExp - (bits - 1));
    if (!rounded.IsZero() && rounded.lsb + rounded.magnitude.Length() - 1 > kMaxExp) {
      return actual.cls == Class::Infinity && actual.negative == exact.negative;
    }
    return Holds(actual, rounded);
  }

  [[nodiscard]] bool SameRegister(
    const Ext& a,
    const Ext& b
  ) noexcept
  {
    return a.sig == b.sig && a.exp == b.exp && a.negative == b.negative && a.cls == b.cls;
  }

  /**
   * Register significands on both sides of, on and between the midpoints of a rounding to `bits` bits.
   */
  [[nodiscard]] std::vector<u64> SignificandsAround(
    const int bits
  )
  {
    std::vector<u64> all;
    const u64 unit = u64{1} << (64 - bits);
    const u64 half = unit >> 1;
    for (const u64 kept : {kIntegerBit, kIntegerBit | unit, ~(unit - 1), ~(2 * unit - 1), kIntegerBit | unit * 2}) {
      for (const u64 dropped : {u64{0}, u64{1}, half - 1, half, half | 1, unit - 1}) {
        all.push_back(kept | dropped);
      }
    }
    return all;
  }

  constexpr detail::Precision kPrecisions[] = {detail::P24, detail::P53, detail::P64};

  /**
   * Significands at which the register's operations carry, cancel and tie.
   */
  constexpr u64 kSignificands[] = {
    kIntegerBit,
    kIntegerBit | 1,
    kIntegerBit | 0x400,
    kIntegerBit | 0x8000000000,
    0xC000000000000000,
    0xAAAAAAAAAAAAAAAB,
    0xFFFFFF0000000000,
    0xFFFFFFFFFFFFF800,
    ~u64{0} - 1,
    ~u64{0},
  };
} // namespace

// ---- Loads ------------------------------------------------------------------------------------------

/**
 * Every exponent field with the fractions at a denormal's and a normal's edges.
 */
TEST(
  X87Register,
  LoadsAreExact
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const u64 bits, const Format format) {
    const auto expected = Decode<2>(bits, format);
    const bool single = format.fractionBits == 23;
    wrong += !Holds(
      single ? detail::Load(FloatOf(static_cast<std::uint32_t>(bits))) : detail::Load(std::bit_cast<double>(bits)),
      expected
    );
    wrong += single && !Holds(detail::Operand(FloatOf(static_cast<std::uint32_t>(bits))), expected);
  };
  for (const Format format : {kBinary32, kBinary64}) {
    const u64 top = u64{1} << (format.fractionBits - 1);
    for (u64 biased = 0; biased < (u64{1} << format.exponentBits) - 1; ++biased) {
      for (const u64 fraction : {u64{0}, u64{1}, u64{2}, top - 1, top, top | 1, 2 * top - 1}) {
        const u64 bits = biased << format.fractionBits | fraction;
        check(bits, format);
        check(bits | format.Sign(), format);
      }
    }
    for (int bit = 0; bit < format.fractionBits; ++bit) { // every denormal binade, at both ends
      check(u64{1} << bit, format);
      check((u64{2} << bit) - 1, format);
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Register,
  InfinitiesAndNaNsKeepSignAndPayload
)
{
  struct Case
  {
    std::uint32_t loaded;
    std::uint32_t stored; ///< Quieted, all else kept.
    bool signaling;
  };
  constexpr Case kCases[] = {
    {0x7F800000, 0x7F800000, false},
    {0xFF800000, 0xFF800000, false},
    {0x7FC00000, 0x7FC00000, false},
    {0xFFC00000, 0xFFC00000, false},
    {0x7F800001, 0x7FC00001, true},
    {0xFFBFFFFF, 0xFFFFFFFF, true},
    {0x7FD55555, 0x7FD55555, false},
    {0x7FAAAAAA, 0x7FEAAAAA, true},
  };
  for (const Case& value : kCases) {
    const Ext loaded = detail::Load(FloatOf(value.loaded));
    const Ext operand = detail::Operand(FloatOf(value.loaded));
    const bool isNaN = (value.loaded & 0x7FFFFF) != 0;
    EXPECT_EQ(loaded.cls, isNaN ? Class::NaN : Class::Infinity);
    EXPECT_FALSE(detail::IsSignaling(loaded)) << std::hex << value.loaded;
    EXPECT_EQ(detail::IsSignaling(operand), value.signaling) << std::hex << value.loaded;
    EXPECT_EQ(std::bit_cast<std::uint32_t>(detail::StoreFloat(loaded)), value.stored);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(detail::StoreFloat(operand)), value.stored);
    // A float's payload is the upper bits of a double's.
    const u64 sign = static_cast<u64>(value.stored >> 31) << 63;
    const u64 widened = sign | 0x7FF0000000000000 | static_cast<u64>(value.stored & 0x7FFFFF) << 29;
    EXPECT_EQ(std::bit_cast<u64>(detail::StoreDouble(loaded)), widened) << std::hex << value.loaded;
    EXPECT_TRUE(SameRegister(detail::Load(std::bit_cast<double>(widened)), loaded)) << std::hex << value.loaded;
  }
  // A double's payload below a float's is cut, never rounded: this one must not become an infinity.
  const Ext low = detail::Load(std::bit_cast<double>(0x7FF000001FFFFFFFull));
  EXPECT_EQ(std::bit_cast<std::uint32_t>(detail::StoreFloat(low)), 0x7FC00000u);
  EXPECT_EQ(std::bit_cast<u64>(detail::StoreDouble(low)), 0x7FF800001FFFFFFFull);
  EXPECT_EQ(std::bit_cast<std::uint32_t>(detail::StoreFloat(detail::Indefinite())), 0xFFC00000u);
  EXPECT_EQ(std::bit_cast<u64>(detail::StoreDouble(detail::Indefinite())), 0xFFF8000000000000ull);
}

TEST(
  X87Register,
  IntegersLoadExactly
)
{
  const auto check = [](const std::int64_t value) {
    const Dyadic<2> expected{value < 0, 0, Wide<2>(static_cast<u64>(value < 0 ? -value : value))};
    EXPECT_TRUE(Holds(detail::LoadInteger(static_cast<std::int32_t>(value)), expected)) << value;
  };
  check(0);
  check(INT_MIN);
  for (int bit = 0; bit < 31; ++bit) {
    for (const std::int64_t value : {std::int64_t{1} << bit, (std::int64_t{2} << bit) - 1}) {
      check(value);
      check(-value);
    }
  }
}

// ---- Stores -----------------------------------------------------------------------------------------

/**
 * Every exponent the format holds and those around it, at the midpoints: one rounding, the denormals' included.
 */
TEST(
  X87Register,
  StoresRoundOnce
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Ext& a) {
    const auto exact = Value<2>(a);
    wrong += std::bit_cast<std::uint32_t>(detail::StoreFloat(a)) != Encode(exact, kBinary32);
    wrong += std::bit_cast<u64>(detail::StoreDouble(a)) != Encode(exact, kBinary64);
  };
  for (const Format format : {kBinary32, kBinary64}) {
    const std::vector<u64> normal = SignificandsAround(format.fractionBits + 1);
    for (int exp = format.LowestBit() - 4; exp <= format.Bias() + 2; ++exp) {
      for (const bool negative : {false, true}) {
        for (const u64 significand : normal) {
          check(detail::Finite(negative, exp, significand));
        }
      }
    }
    // A denormal keeps fewer bits: the midpoints of every width.
    for (int bits = 1; bits <= format.fractionBits; ++bits) {
      for (const u64 significand : SignificandsAround(bits)) {
        check(detail::Finite(false, format.LowestBit() + bits - 1, significand));
        check(detail::Finite(true, format.LowestBit() + bits - 1, significand));
      }
    }
    check(detail::Finite(false, format.LowestBit() - 1, kIntegerBit));     // half the smallest denormal: to zero
    check(detail::Finite(false, format.LowestBit() - 1, kIntegerBit | 1)); // just above it: to the denormal
  }
  for (const int exp : {kMinExp, kMaxExp}) {
    check(detail::Finite(true, exp, ~u64{0}));
  }
  check(detail::Finite(true, kMinExp, 1)); // an extended denormal
  EXPECT_EQ(wrong, 0u);
  for (const bool negative : {false, true}) {
    const u64 sign = negative ? 1 : 0;
    EXPECT_EQ(std::bit_cast<std::uint32_t>(detail::StoreFloat(detail::Zero(negative))), sign << 31);
    EXPECT_EQ(std::bit_cast<u64>(detail::StoreDouble(detail::Zero(negative))), sign << 63);
    EXPECT_EQ(std::bit_cast<u64>(detail::StoreDouble(detail::Infinity(negative))), sign << 63 | kBinary64.Infinity());
  }
}

/**
 * `frndint`: every binade with a fraction, at its ties.
 */
TEST(
  X87Register,
  RoundToIntegerTakesTiesToEven
)
{
  u64 wrong = 0;
  for (int exp = -4; exp <= 66; ++exp) {
    // Of 64 bits, exp + 1 are above the point.
    for (const u64 significand : SignificandsAround(std::clamp(exp + 1, 1, 63))) {
      for (const bool negative : {false, true}) {
        const Ext a = detail::Finite(negative, exp, significand);
        wrong += !Holds(detail::RoundToInteger(a), RoundTo(Value<3>(a), 64, 0));
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
  EXPECT_TRUE(SameRegister(detail::RoundToInteger(detail::Zero(true)), detail::Zero(true)));
  EXPECT_TRUE(SameRegister(detail::RoundToInteger(detail::Infinity(true)), detail::Infinity(true)));
  const Ext signaling = detail::Operand(FloatOf(0x7F800001));
  EXPECT_TRUE(SameRegister(detail::RoundToInteger(signaling), detail::Quiet(signaling)));
}

// ---- Rounding under precision control ---------------------------------------------------------------

/**
 * The three widths, a sticky remainder, and both ends of the exponent range.
 */
TEST(
  X87Register,
  RoundIsOneRounding
)
{
  u64 wrong = 0;
  for (const int bits : kPrecisions) {
    for (const u64 significand : SignificandsAround(std::min(bits, 63))) {
      for (const u64 low : {u64{0}, u64{1}, kIntegerBit - 1, kIntegerBit, kIntegerBit | 1, ~u64{0}}) {
        const u128 full = static_cast<u128>(significand) << 64 | low;
        for (const int leading : {0, 1, 63}) {
          for (const bool sticky : {false, true}) {
            if (sticky && leading > 60) {
              continue; // the remainder must lie below the last bit kept
            }
            const u128 m = full >> leading;
            const Wide<4> fine = Wide<4>(m) * Wide<4>(4) + Wide<4>(sticky ? 1 : 0);
            for (const int exp :
                 {kMinExp - 70, kMinExp - 65, kMinExp - 24, kMinExp - 1, kMinExp, 0, kMaxExp, kMaxExp + 1}) {
              const Dyadic<4> exact{true, exp - 127 - 2, fine};
              wrong += !HoldsRounded(detail::Round(true, exp, m, sticky, bits), exact, bits);
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Register,
  ArithmeticRoundsTheExactResultOnce
)
{
  constexpr int kWords = 8;
  u64 wrong = 0;
  const auto check = [&wrong](const Ext& a, const Ext& b) {
    const auto x = Value<kWords>(a);
    const auto y = Value<kWords>(b);
    auto sum = x + y;
    auto difference = x + x87ref::Negated(y);
    sum.negative = !sum.IsZero() && sum.negative; // an exact zero is positive under round-to-nearest
    difference.negative = !difference.IsZero() && difference.negative;
    const auto quotient = QuotientWithSticky(x, y, 70);
    for (const int bits : kPrecisions) {
      wrong += !HoldsRounded(detail::Add(a, b, bits), sum, bits);
      wrong += !HoldsRounded(detail::Sub(a, b, bits), difference, bits);
      wrong += !HoldsRounded(detail::Mul(a, b, bits), x * y, bits);
      wrong += !HoldsRounded(detail::Div(a, b, bits), quotient, bits);
    }
  };
  for (const u64 first : kSignificands) {
    for (const u64 second : kSignificands) {
      for (const int distance : {0, 1, 2, 23, 24, 25, 53, 54, 62, 63, 64, 65, 66, 126, 127, 128, 129, 200}) {
        const Ext a = detail::Finite(false, 7, first);
        for (const bool negative : {false, true}) {
          const Ext b = detail::Finite(negative, 7 - distance, second);
          check(a, b);
          check(b, a);
        }
      }
    }
  }
  x87ref::Sequence random(1);
  for (int i = 0; i < 40'000; ++i) {
    const u64 signs = random.Next();
    const auto make = [&random](const bool negative) {
      const int exp = random.Between(-70, 70);
      return detail::Finite(negative, exp, static_cast<u64>(random.Pattern()) | kIntegerBit);
    };
    check(make((signs & 1) != 0), make((signs & 2) != 0));
  }
  // Products one bit above a midpoint of the 64-bit rounding: b = (2^63 + 1) / a modulo 2^64.
  int found = 0;
  while (found < 1000) {
    const u64 a = random.Next() | kIntegerBit | 1;
    u64 inverse = a; // right to 3 bits; each step doubles them
    for (int step = 0; step < 5; ++step) {
      inverse *= 2 - a * inverse;
    }
    const u64 b = inverse * (kIntegerBit | 1);
    if ((b & kIntegerBit) != 0 && (static_cast<u128>(a) * b) >> 127 != 0) {
      ++found;
      check(detail::Finite(false, 0, a), detail::Finite(false, 0, b));
    }
  }
  // Results at and beyond both ends of the exponent range, extended denormals among them.
  for (const u64 first : kSignificands) {
    for (const u64 second : kSignificands) {
      for (const int exp : {kMinExp, kMinExp + 1, kMinExp + 30}) {
        check(detail::Finite(false, exp, first), detail::Finite(true, exp, second));
      }
      check(detail::Finite(false, kMaxExp, first), detail::Finite(false, kMaxExp, second));
      check(detail::Finite(false, kMinExp / 2 - 20, first), detail::Finite(false, kMinExp / 2 - 13, second));
    }
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * The root r of a is right when a lies between the squares of r's two midpoints.
 */
TEST(
  X87Register,
  SqrtIsRoundedOnce
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Ext& a) {
    const auto exact = Value<8>(a);
    for (const int bits : kPrecisions) {
      const Ext root = detail::Sqrt(a, bits);
      const int below = 64 - bits;
      if (root.cls != Class::Finite || root.negative || (root.sig & ((u64{1} << below) - 1)) != 0) {
        ++wrong;
        continue;
      }
      // r in units of half its last bit; a power of two's lower midpoint is nearer, which only tightens it.
      const Wide<8> twice = Wide<8>(root.sig >> below) << 1;
      const Dyadic<8> low{false, root.exp - bits, twice - Wide<8>(1)};
      const Dyadic<8> high{false, root.exp - bits, twice + Wide<8>(1)};
      const auto aboveLow = CompareMagnitudes(exact, low * low);
      const auto belowHigh = CompareMagnitudes(high * high, exact);
      const bool even = (root.sig >> below & 1) == 0; // a midpoint itself, the root of a 25-bit square, goes there
      wrong += !((aboveLow > 0 || (even && aboveLow == 0)) && (belowHigh > 0 || (even && belowHigh == 0)));
    }
  };
  for (const u64 significand : kSignificands) {
    for (const int exp : {kMinExp, -3, -2, -1, 0, 1, 2, 3, kMaxExp - 1, kMaxExp}) {
      check(detail::Finite(false, exp, significand));
    }
  }
  check(detail::Finite(false, kMinExp, 1));
  check(detail::Finite(false, kMinExp, 0x7FFFFFFFFFFFFFFF));
  x87ref::Sequence random(2);
  for (int i = 0; i < 40'000; ++i) {
    check(detail::Finite(false, random.Between(-70, 70), static_cast<u64>(random.Pattern()) | kIntegerBit));
  }
  // Exact squares and their neighbours, where the remainder decides: of 25 bits, ties at 24, and of 32.
  for (int i = 0; i < 20'000; ++i) {
    const int bits = i % 2 != 0 ? 25 : 32;
    const u64 root = random.Next() >> (64 - bits) | u64{1} << (bits - 1) | 1;
    for (const u64 square : {root * root, root * root - 1, root * root + 1}) {
      const int leading = std::countl_zero(square);
      check(detail::Finite(false, 63 - leading, square << leading));
    }
  }
  EXPECT_EQ(wrong, 0u);
  EXPECT_TRUE(SameRegister(detail::Sqrt(detail::kFld1, detail::P24), detail::kFld1));
}

/**
 * `fscale` moves the exponent by the integer part of its second operand, and rounds only out of range.
 */
TEST(
  X87Register,
  ScaleAddsTheIntegerPart
)
{
  const Ext a = detail::Finite(true, 3, 0xAAAAAAAAAAAAAAAB);
  struct Case
  {
    double power;
    int moved;
  };
  for (const Case& value :
       {Case{0.0, 0}, {0.75, 0}, {-0.75, 0}, {1.0, 1}, {-1.99, -1}, {1000.5, 1000}, {-1000.5, -1000}}) {
    const Ext scaled = detail::Scale(a, detail::Load(value.power));
    EXPECT_TRUE(SameRegister(scaled, detail::Finite(true, 3 + value.moved, a.sig))) << value.power;
  }
  EXPECT_EQ(detail::Scale(a, detail::Load(16381.0)).cls, Class::Infinity);
  EXPECT_EQ(detail::Scale(a, detail::Load(1e300)).cls, Class::Infinity);
  EXPECT_EQ(detail::Scale(a, detail::Load(-1e300)).cls, Class::Zero);
  for (const int n : {-16385, -16386, -16440, -16448, -16449, -16450}) { // into the extended denormals
    auto exact = Value<2>(a);
    exact.lsb += n;
    EXPECT_TRUE(HoldsRounded(detail::Scale(a, detail::Load(static_cast<double>(n))), exact, 64)) << n;
  }
}

/**
 * The masked responses to zeros, infinities and NaNs ([Intel SDM](
 * https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html), volume 1, 4.8.3 (part 5)
 * and 8.5.1).
 */
TEST(
  X87Register,
  SpecialOperandsGiveTheMaskedResponses
)
{
  const Ext one = detail::kFld1;
  const Ext minusOne = detail::Negate(one);
  const Ext zero = detail::Zero(false);
  const Ext minusZero = detail::Zero(true);
  const Ext infinity = detail::Infinity(false);
  const Ext minusInfinity = detail::Infinity(true);
  const Ext invalid = detail::Indefinite();
  constexpr int kBits = detail::P24;

  EXPECT_TRUE(SameRegister(detail::Add(one, minusOne, kBits), zero));
  EXPECT_TRUE(SameRegister(detail::Add(zero, minusZero, kBits), zero));
  EXPECT_TRUE(SameRegister(detail::Add(minusZero, minusZero, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Sub(minusZero, zero, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Add(one, minusInfinity, kBits), minusInfinity));
  EXPECT_TRUE(SameRegister(detail::Add(infinity, infinity, kBits), infinity));
  EXPECT_TRUE(SameRegister(detail::Add(infinity, minusInfinity, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Sub(infinity, infinity, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Mul(minusOne, zero, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Mul(minusOne, infinity, kBits), minusInfinity));
  EXPECT_TRUE(SameRegister(detail::Mul(zero, infinity, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Div(minusOne, zero, kBits), minusInfinity));
  EXPECT_TRUE(SameRegister(detail::Div(zero, minusOne, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Div(one, minusInfinity, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Div(zero, zero, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Div(infinity, infinity, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Sqrt(minusZero, kBits), minusZero));
  EXPECT_TRUE(SameRegister(detail::Sqrt(minusOne, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Sqrt(minusInfinity, kBits), invalid));
  EXPECT_TRUE(SameRegister(detail::Sqrt(infinity, kBits), infinity));
  EXPECT_TRUE(SameRegister(detail::Scale(zero, infinity), invalid));
  EXPECT_TRUE(SameRegister(detail::Scale(infinity, minusInfinity), invalid));
  EXPECT_TRUE(SameRegister(detail::Scale(one, minusInfinity), zero));
  EXPECT_TRUE(SameRegister(detail::Scale(minusOne, infinity), minusInfinity));

  // Of two NaNs a quiet one before a signalling one, then the larger significand, then the positive one.
  const Ext quiet = detail::Operand(FloatOf(0x7FC00001));
  const Ext larger = detail::Operand(FloatOf(0x7FC00002));
  const Ext negativeQuiet = detail::Operand(FloatOf(0xFFC00001));
  const Ext signaling = detail::Operand(FloatOf(0x7FA00000));
  const auto expectBoth = [](const Ext& a, const Ext& b, const Ext& expected) {
    for (const auto operation : {detail::Add, detail::Sub, detail::Mul, detail::Div}) {
      EXPECT_TRUE(SameRegister(operation(a, b, kBits), expected));
      EXPECT_TRUE(SameRegister(operation(b, a, kBits), expected));
    }
    EXPECT_TRUE(SameRegister(detail::Scale(a, b), expected));
  };
  expectBoth(quiet, one, quiet);
  expectBoth(signaling, one, detail::Quiet(signaling));
  expectBoth(quiet, signaling, quiet);
  expectBoth(quiet, larger, larger);
  expectBoth(quiet, negativeQuiet, quiet);
  expectBoth(signaling, detail::Operand(FloatOf(0x7F800001)), detail::Quiet(signaling));
}
