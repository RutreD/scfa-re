// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the 67-bit arithmetic of Intel's microcode (legacy/math/x87/intel/MicroOps.h)
// against exact integer arithmetic.

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/x87/intel/Atan.h"
#include "legacy/math/x87/intel/Exp.h"
#include "legacy/math/x87/intel/Log.h"
#include "legacy/math/x87/intel/MicroOps.h"
#include "legacy/math/x87/intel/Trig.h"

#include <gtest/gtest.h>

#include <vector>

/**
 * @name What the checks compare
 *
 * An unrounded result is a window of bits and a sticky flag. The window is right when the exact result lies
 * in [w, w + 1) units of its last bit and the flag says whether it is above w: one window and one flag satisfy
 * that. A rounded result is compared with the exact one, rounded by the definition.
 */

namespace
{
  using fa::x87::detail::microcode::Reg;
  using fa::x87::detail::microcode::Sum;
  using x87ref::Dyadic;
  using x87ref::RoundTo;
  using x87ref::SameValue;
  using x87ref::TruncateTo;
  using x87ref::u128;
  using x87ref::u64;
  using x87ref::Wide;
  namespace microcode = fa::x87::detail::microcode;

  /**
   * Integers of 1024 bits: operands of 67 bits whose exponents differ by at most 900.
   */
  constexpr int kWords = 16;
  using Exact = Dyadic<kWords>;

  constexpr u128 kTop = u128{1} << 66;
  constexpr u128 kMask = (u128{1} << 67) - 1;

  /**
   * Significands of 67 bits: a power of two, one bit at either end, all ones, the rounding's midpoints.
   */
  constexpr u128 kSignificands[] = {
    kTop,
    kTop | 1,
    kTop | 3,
    kTop | 4,
    kTop | 0xC,
    kTop | (kTop >> 1),
    kMask,
    kMask - 1,
    kMask - 4,
    kMask - 7,
    kMask - 8,
    kMask / 3 | kTop,
    (kMask / 5) * 3 | kTop,
  };

  [[nodiscard]] Reg Make(
    const u128 pattern,
    const int exponent,
    const bool negative
  ) noexcept
  {
    return Reg{negative, exponent, (pattern & kMask) | kTop};
  }

  template <int kSize = kWords>
  [[nodiscard]] Dyadic<kSize> Value(
    const Reg& a
  ) noexcept
  {
    return {a.neg, a.e - 66, Wide<kSize>(a.m)};
  }

  template <int kSize>
  [[nodiscard]] bool IsWindowOf(
    const Sum& actual,
    const Dyadic<kSize>& exact
  ) noexcept
  {
    if (exact.IsZero() || (actual.w == 0 && !actual.sticky)) {
      return exact.IsZero() && actual.w == 0 && !actual.sticky;
    }
    const Dyadic<kSize> low{actual.neg, actual.lsb, Wide<kSize>(actual.w)};
    const Dyadic<kSize> high{actual.neg, actual.lsb, Wide<kSize>(actual.w) + Wide<kSize>(1)};
    const auto toLow = CompareMagnitudes(low, exact);
    return actual.neg == exact.negative && (actual.sticky ? toLow < 0 : toLow == 0) &&
      CompareMagnitudes(exact, high) < 0;
  }

  /**
   * A register holding `expected`: normalized, or the zero.
   */
  template <int kSize>
  [[nodiscard]] bool Holds(
    const Reg& actual,
    const Dyadic<kSize>& expected
  ) noexcept
  {
    return expected.IsZero() ? actual.m == 0 : (actual.m >> 66) == 1 && SameValue(Value<kSize>(actual), expected);
  }

  /**
   * The two roundings of an unrounded result, and its window itself.
   */
  template <int kSize>
  [[nodiscard]] bool RoundsLike(
    const Sum& actual,
    const Dyadic<kSize>& exact
  ) noexcept
  {
    return IsWindowOf(actual, exact) && Holds(microcode::Truncate(actual), TruncateTo(exact, 67)) &&
      Holds(microcode::Nearest(actual), RoundTo(exact, 64));
  }

  [[nodiscard]] Exact Unrounded(
    const Sum& a
  ) noexcept
  {
    // The sticky part is any number in (0, 1): a quarter here.
    return {a.neg, a.lsb - 2, Wide<kWords>(a.w) * Wide<kWords>(4) + Wide<kWords>(a.sticky ? 1 : 0)};
  }
} // namespace

/**
 * Every position of the leading bit, with what lies below the window next to nothing and next to one unit.
 */
TEST(
  X87MicroOps,
  RoundingsOfEveryLength
)
{
  u64 wrong = 0;
  x87ref::Sequence random(1);
  const auto check = [&wrong](const u128 w) {
    for (const bool negative : {false, true}) {
      const Exact whole{negative, -40, Wide<kWords>(w)};
      const Sum exact{negative, -40, w, false};
      wrong += !Holds(microcode::Truncate(exact), TruncateTo(whole, 67));
      wrong += !Holds(microcode::Nearest(exact), RoundTo(whole, 64));
      if ((w >> 66) == 0) {
        continue; // the precondition of a sticky sum
      }
      const Sum sticky{negative, -40, w, true};
      for (const u64 part : {1, 255}) {
        const Exact above{negative, -48, Wide<kWords>(w) * Wide<kWords>(256) + Wide<kWords>(part)};
        wrong += !Holds(microcode::Truncate(sticky), TruncateTo(above, 67));
        wrong += !Holds(microcode::Nearest(sticky), RoundTo(above, 64));
      }
    }
  };
  check(0);
  for (int length = 1; length <= 128; ++length) {
    const u128 top = u128{1} << (length - 1);
    const u128 ones = top | (top - 1);
    check(top);
    check(ones);
    check(top | 1);
    if (length > 64) {
      // The bits around the last one kept at 64, and at 67: below, on and above each midpoint, both parities.
      for (const int dropped : {length - 64, length - 67}) {
        if (dropped < 1) {
          continue;
        }
        const u128 half = u128{1} << (dropped - 1);
        for (const u128 kept : {u128{0}, half << 1}) {
          for (const u128 rest : {half - 1, half, half | 1, (half << 1) - 1}) {
            check(top | kept | (rest & ((half << 1) - 1)));
            check((ones & ~((half << 2) - 1)) | kept | (rest & ((half << 1) - 1)));
          }
        }
      }
    }
    for (int i = 0; i < 200; ++i) {
      check(top | (random.Pattern() & (top - 1)));
    }
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * Every exponent distance at which the window, the sticky bit or the shift changes its branch.
 */
TEST(
  X87MicroOps,
  AddIsExact
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Reg& a, const Reg& b) {
    const Exact exact = Value(a) + Value(b);
    wrong += !RoundsLike(microcode::Add(a, b), exact);
    wrong += !Holds(microcode::AddTruncate(a, b), TruncateTo(exact, 67));
  };
  std::vector<int> distances;
  for (int distance = 0; distance <= 133; ++distance) {
    distances.push_back(distance);
  }
  distances.insert(distances.end(), {191, 192, 193, 255, 256, 800});
  for (const int distance : distances) {
    for (const u128 first : kSignificands) {
      for (const u128 second : kSignificands) {
        for (const int signs : {0, 1, 2, 3}) {
          const Reg a = Make(first, 5, (signs & 1) != 0);
          const Reg b = Make(second, 5 - distance, (signs & 2) != 0);
          check(a, b);
          check(b, a);
        }
      }
    }
  }
  x87ref::Sequence random(2);
  for (int i = 0; i < 200'000; ++i) {
    const u64 signs = random.Next();
    const u128 first = random.Pattern();
    // A quarter of the pairs cancel all but a few low bits.
    const u128 second = (signs & 12) == 0 ? first ^ (random.Pattern() & random.Next() & 0xFFFFF) : random.Pattern();
    const int distance = (signs & 12) == 0 ? random.Between(-1, 1) : random.Between(-140, 140);
    check(Make(first, 0, (signs & 1) != 0), Make(second, distance, (signs & 2) != 0));
  }
  EXPECT_EQ(wrong, 0u);
}

/**
 * The registers' whole exponent range, in integers of 35000 bits.
 */
TEST(
  X87MicroOps,
  AddAtTheRangesEnds
)
{
  constexpr int kLong = 548;
  for (const int distance : {16383, 32768, 33000}) {
    for (const bool negative : {false, true}) {
      for (const u128 significand : {kTop, kMask}) {
        const Reg a = Make(significand, 16383, false);
        const Reg b = Make(kTop | 1, 16383 - distance, negative);
        EXPECT_TRUE(RoundsLike(microcode::Add(a, b), Value<kLong>(a) + Value<kLong>(b))) << distance;
      }
    }
  }
}

TEST(
  X87MicroOps,
  AddTakesZeros
)
{
  for (const bool negative : {false, true}) {
    const Reg a = Make(kMask, -7, negative);
    EXPECT_TRUE(RoundsLike(microcode::Add(a, Reg{}), Value(a)));
    EXPECT_TRUE(RoundsLike(microcode::Add(Reg{}, a), Value(a)));
    EXPECT_TRUE(RoundsLike(microcode::AddUnrounded(a, Sum{}), Value(a)));
    EXPECT_TRUE(RoundsLike(microcode::Exact(a), Value(a)));
  }
  EXPECT_TRUE(RoundsLike(microcode::Add(Reg{}, Reg{}), Exact{}));
}

/**
 * The second operand is an unrounded product, or a short window whose last bit lies above the result's.
 */
TEST(
  X87MicroOps,
  AddUnroundedIsExact
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Reg& a, const Sum& b, const Exact& exact) {
    wrong += !RoundsLike(microcode::AddUnrounded(a, b), Value(a) + exact);
  };
  x87ref::Sequence random(3);
  for (int distance = 4; distance <= 270; ++distance) {
    for (int i = 0; i < 400; ++i) {
      const u64 signs = random.Next();
      const Reg x = Make(random.Pattern(), random.Between(-9, 9), (signs & 1) != 0);
      const Reg y = Make(random.Pattern(), -distance - x.e, (signs & 2) != 0);
      const Reg a = Make((signs & 48) == 0 ? kTop : random.Pattern(), 0, (signs & 4) != 0);
      check(a, microcode::Product(x, y), Value(x) * Value(y));
    }
  }
  // Windows of every length just below a quarter of |a|: shifts from the largest to the left through 0.
  for (int length = 1; length <= 128; ++length) {
    for (int gap = 0; gap <= 200; ++gap) {
      const u128 top = u128{1} << (length - 1);
      for (const u128 w : {top, top | (top - 1), top | (random.Pattern() & (top - 1))}) {
        for (const int signs : {0, 1, 2, 3}) {
          const Reg a = Make(random.Pattern(), 0, (signs & 1) != 0);
          Sum b{(signs & 2) != 0, -2 - length - gap, w, false};
          check(a, b, Unrounded(b));
          if (b.lsb <= a.e - 126) { // below the result's last bit, as a product's always is
            b.sticky = true;
            check(a, b, Unrounded(b));
          }
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87MicroOps,
  ProductIsExact
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Reg& a, const Reg& b) {
    const Exact exact = Value(a) * Value(b);
    const Sum product = microcode::Product(a, b);
    wrong += !RoundsLike(product, exact) || (product.w >> 126) == 0;
    wrong += !Holds(microcode::Multiply(a, b), TruncateTo(exact, 67));
  };
  for (const u128 first : kSignificands) {
    for (const u128 second : kSignificands) {
      for (const int signs : {0, 1, 2, 3}) {
        check(Make(first, -3, (signs & 1) != 0), Make(second, 70, (signs & 2) != 0));
      }
    }
    // One bit against each: every column of the partial products and every carry into the next word.
    for (int bit = 0; bit < 66; ++bit) {
      check(Make(first, 0, false), Make(u128{1} << bit, 0, false));
      check(Make(first, 0, false), Make(~(u128{1} << bit), 0, false));
      check(Make(u128{1} << bit, 0, false), Make(first, 0, false));
    }
  }
  x87ref::Sequence random(4);
  for (int i = 0; i < 300'000; ++i) {
    const u64 signs = random.Next();
    check(
      Make(random.Pattern(), random.Between(-99, 99), (signs & 1) != 0),
      Make(random.Pattern(), random.Between(-99, 99), (signs & 2) != 0)
    );
  }
  EXPECT_EQ(wrong, 0u);

  const Reg a = Make(kMask, 3, true);
  EXPECT_TRUE(IsWindowOf(microcode::Product(a, Reg{}), Exact{}));
  EXPECT_TRUE(IsWindowOf(microcode::Product(Reg{}, a), Exact{}));
  EXPECT_EQ(microcode::Multiply(a, Reg{}).m, 0u);
  EXPECT_EQ(microcode::Multiply(Reg{}, a).m, 0u);
}

/**
 * The quotient by the long division of the reference; its last bits by the sticky one.
 */
TEST(
  X87MicroOps,
  QuotientIsExact
)
{
  u64 wrong = 0;
  const auto check = [&wrong](const Reg& a, const Reg& b) {
    const Sum quotient = microcode::Quotient(a, b);
    // Twice as many bits as the window's: inexact ones cannot look exact.
    const Dyadic<8> exact = QuotientWithSticky(Value<8>(a), Value<8>(b), 260);
    wrong += !RoundsLike(quotient, exact) || (quotient.w >> 125) == 0;
    wrong += !Holds(microcode::Divide(a, b), TruncateTo(exact, 67));
  };
  for (const u128 first : kSignificands) {
    for (const u128 second : kSignificands) {
      for (const int signs : {0, 1, 2, 3}) {
        check(Make(first, 9, (signs & 1) != 0), Make(second, -20, (signs & 2) != 0));
      }
    }
  }
  x87ref::Sequence random(5);
  for (int i = 0; i < 20'000; ++i) {
    check(
      Make(random.Pattern(), random.Between(-99, 99), false), Make(random.Pattern(), random.Between(-99, 99), true)
    );
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87MicroOps,
  ExactRegisterOperations
)
{
  using fa::x87::detail::Finite;
  const Reg a = Make(kMask, 3, false);
  EXPECT_TRUE(Holds(microcode::Negated(a), x87ref::Negated(Value(a))));
  EXPECT_TRUE(Holds(microcode::WithSign(microcode::Negated(a), false), Value(a)));
  EXPECT_TRUE(Holds(microcode::Scaled(a, -9), Exact{false, a.e - 9 - 66, Wide<kWords>(a.m)}));
  EXPECT_TRUE(Holds(microcode::Cut64(a), TruncateTo(Value(a), 64)));
  // An extended denormal gains exponent as it is normalized.
  for (int bit = 0; bit < 64; ++bit) {
    for (const u64 significand : {u64{1} << bit, u64{1} << bit | 1, ~u64{0} >> bit}) {
      const Reg loaded = microcode::Load(Finite(true, -16382, significand));
      EXPECT_TRUE(Holds(loaded, Exact{true, -16382 - 63, Wide<kWords>(significand)})) << bit;
    }
  }
}

/**
 * The instruction's one rounding to the register's 64 bits.
 */
TEST(
  X87MicroOps,
  DeliverRoundsOnce
)
{
  u64 wrong = 0;
  x87ref::Sequence random(6);
  for (int i = 0; i < 100'000; ++i) {
    const u64 choice = random.Next();
    const Reg a = Make(random.Pattern(), random.Between(-60, 60), (choice & 1) != 0);
    const Reg b = Make(random.Pattern(), random.Between(-60, 60), (choice & 2) != 0);
    const bool flip = (choice & 4) != 0;
    Exact exact = RoundTo((choice & 8) != 0 ? Value(a) * Value(b) : Value(a) + Value(b), 64);
    const auto delivered =
      microcode::Deliver((choice & 8) != 0 ? microcode::Product(a, b) : microcode::Add(a, b), flip);
    if (exact.IsZero()) {
      wrong += delivered.cls != fa::x87::detail::Class::Zero;
      continue;
    }
    exact.negative ^= flip;
    wrong += delivered.cls != fa::x87::detail::Class::Finite || delivered.sig >> 63 != 1 ||
      !SameValue(Exact{delivered.negative, delivered.exp - 63, Wide<kWords>(delivered.sig)}, exact);
  }
  EXPECT_EQ(wrong, 0u);
}
