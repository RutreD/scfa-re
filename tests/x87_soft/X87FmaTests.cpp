// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_FmaMath): the routines of legacy/math/X87Fma.h give the bits of the software
// x87's model and of an Intel x87 unit. The model runs on any processor, so these tests need the fused multiply-add
// and nothing else of the machine. Every case of every set: scfa_x87_fma_check
// (https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#checks).
#include "X87Cases.h"
#include "X87FmaTable.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace x87_reference;
namespace fma = fa::x87::fma;

namespace
{
  /**
   * tests/x87_reference/hard-cases.txt as a string literal: cmake/ScfaX87.cmake writes the header.
   */
  constexpr std::string_view kHardCases =
#include <x87-hard-cases.inc>
    ;

  [[nodiscard]] std::uint64_t Mix(
    std::uint64_t value
  ) noexcept
  {
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
  }

  /**
   * Every test needs the instruction: a processor without it takes the x87 unit (legacy/math/X87Math.cpp).
   */
  class X87Fma : public testing::Test
  {
  protected:
    void SetUp() override
    {
      if (!fma::Usable()) {
        GTEST_SKIP() << "this processor has no fused multiply-add";
      }
    }
  };

  TEST_F(
    X87Fma,
    HardCasesGiveIntelsBits
  )
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    ASSERT_TRUE(cases) << error;
    const Implementation fused = FmaImplementation();
    std::map<std::string_view, int> compared;
    for (const HardCase& hard : *cases) {
      const Routine& routine = *hard.routine;
      if (!IsFmaRoutine(routine)) {
        continue;
      }
      ASSERT_TRUE(hard.recorded) << routine.name;
      ++compared[routine.name];
      Outputs out{};
      routine.evaluate(fused, hard.in, out);
      EXPECT_TRUE(std::equal(out.begin(), out.begin() + routine.outputs.size(), hard.out.begin()))
        << routine.name << ' ' << Describe(routine, hard.in) << ": Intel " << Hex(routine.outputs, hard.out)
        << ", fused " << Hex(routine.outputs, out);
    }
    for (const Routine& routine : Routines()) {
      if (IsFmaRoutine(routine)) {
        EXPECT_GT(compared[routine.name], 0) << routine.name << " has no hard case";
      }
    }
  }

  /**
   * A sample of every set of the full check, also where a fast path declines and the routine falls back.
   */
  TEST_F(
    X87Fma,
    EverySetGivesTheModelsBits
  )
  {
    const Implementation fused = FmaImplementation();
    int sets = 0;
    for (const CaseSet& set : CaseSets()) {
      if (!IsFmaRoutine(*set.routine)) {
        continue;
      }
      ++sets;
      const Routine& routine = *set.routine;
      std::uint64_t compared = 0;
      int different = 0;
      const auto compare = [&](const Inputs& in) {
        Outputs model{};
        Outputs out{};
        routine.evaluate(kSoftware, in, model);
        routine.evaluate(fused, in, out);
        ++compared;
        if (model != out && ++different <= 3) {
          ADD_FAILURE() << set.name << ' ' << Describe(routine, in) << ": the model " << Hex(routine.outputs, model)
                        << ", fused " << Hex(routine.outputs, out);
        }
      };
      if (set.IsIndexed()) {
        const std::uint64_t all = set.blocks * set.casesPerBlock;
        Inputs in{};
        for (std::uint64_t i = 0; i < 20'000; ++i) {
          set.Form(Mix(i) % all, in);
          compare(in);
        }
      } else {
        // A set of pairs forms its cases a block at a time, and many blocks have none.
        for (std::uint32_t block = 0; block < set.blocks && compared < 5'000; block += 1 + set.blocks / 16) {
          ForEachCase(set, block, compare);
        }
      }
      EXPECT_GT(compared, 0u) << set.name;
      EXPECT_EQ(different, 0) << set.name;
    }
    EXPECT_GE(sets, 22);
  }

  /**
   * No set holds these three: each must equal the routines that the sets do hold.
   */
  TEST_F(
    X87Fma,
    PairsAndFloatArcsEqualTheirParts
  )
  {
    for (std::uint64_t bits = 0; bits <= 0xFFFFFFFFull; bits += 6007) {
      const float x = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
      const fma::SineCosine both = fma::SinCosf(x);
      ASSERT_EQ(std::bit_cast<std::uint32_t>(both.sine), std::bit_cast<std::uint32_t>(fma::Sinf(x))) << bits;
      ASSERT_EQ(std::bit_cast<std::uint32_t>(both.cosine), std::bit_cast<std::uint32_t>(fma::Cosf(x))) << bits;
      if (x >= -1.0f && x <= 1.0f) {
        const auto acos = static_cast<float>(fma::Acos(static_cast<double>(x)));
        const auto asin = static_cast<float>(fma::Asin(static_cast<double>(x)));
        ASSERT_EQ(std::bit_cast<std::uint32_t>(fma::Acosf(x)), std::bit_cast<std::uint32_t>(acos)) << bits;
        ASSERT_EQ(std::bit_cast<std::uint32_t>(fma::Asinf(x)), std::bit_cast<std::uint32_t>(asin)) << bits;
      }
    }
  }

  /**
   * What a game sends most is decided before the kernels (X87SoftFma.cpp): a zero y ahead, a vector without a
   * direction, equal operands. Each with the model, on every combination of the values where a rule changes, and on
   * random operands with those among them.
   */
  TEST_F(
    X87Fma,
    OperandsOfAGameGiveTheModelsBits
  )
  {
    namespace exact = fa::x87::testing;
    constexpr float kMagnitudes[] = {
      0.0f,
      0x1p-149f,
      0x1.fffffcp-127f,
      0x1p-126f,
      0x1p-122f,
      0x1p-60f,
      0.5f,
      1.0f,
      0x1.921fb6p+0f,
      0x1.921fb6p+1f,
      6.0f,
      1000.0f,
      0x1p100f,
      0x1.fffffep+127f,
      std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::quiet_NaN()
    };
    std::vector<float> values;
    for (const float magnitude : kMagnitudes) {
      values.push_back(magnitude);
      values.push_back(-magnitude);
    }
    const auto bits = [](const float value) noexcept {
      return std::bit_cast<std::uint32_t>(value);
    };
    std::uint64_t compared = 0;
    const auto plus = [&](const float y, const float x, const float addend) {
      ++compared;
      ASSERT_EQ(bits(fma::Atan2Plus(y, x, addend)), bits(exact::Atan2PlusExact(y, x, addend)))
        << std::hexfloat << "Atan2Plus " << y << ", " << x << ", " << addend;
    };
    const auto difference = [&](const float firstY, const float firstX, const float secondY, const float secondX) {
      ++compared;
      ASSERT_EQ(
        bits(fma::Atan2Difference(firstY, firstX, secondY, secondX)),
        bits(exact::Atan2DifferenceExact(firstY, firstX, secondY, secondX))
      ) << std::hexfloat
        << "Atan2Difference " << firstY << ", " << firstX << ", " << secondY << ", " << secondX;
    };
    const auto logarithm = [&](const float numerator, const float denominator, const float scale) {
      ++compared;
      ASSERT_EQ(
        bits(fma::ScaledLnQuotient(numerator, denominator, scale)),
        bits(exact::ScaledLnQuotientExact(numerator, denominator, scale))
      ) << std::hexfloat
        << "ScaledLnQuotient " << numerator << ", " << denominator << ", " << scale;
    };
    for (const float a : values) {
      for (const float b : values) {
        for (const float c : values) {
          plus(a, b, c);
          logarithm(a, b, c);
          for (const float d : values) {
            difference(a, b, c, d);
          }
          if (HasFailure()) {
            return;
          }
        }
      }
    }
    // Random operands: any pattern, a usual size, or a zero, each kind in every place.
    std::uint64_t state = 0x243F6A8885A308D3ull;
    const auto operand = [&](const unsigned kind) noexcept {
      state = Mix(state + 0x9E3779B97F4A7C15ull);
      const auto random = static_cast<std::uint32_t>(state >> 32);
      switch (kind % 4) {
      case 0:
        return std::bit_cast<float>(random);
      case 1:
        return (static_cast<float>(random & 0xFFFFFFu) * 0x1p-23f - 1.0f) * 100.0f;
      case 2:
        return (random & 1u) != 0u ? 0.0f : -0.0f;
      default:
        return static_cast<float>(random & 0xFFFFFFu) * 0x1p-23f - 1.0f;
      }
    };
    for (unsigned i = 0; i < 500'000 && !HasFailure(); ++i) {
      const float a = operand(i);
      const float b = operand(i >> 2);
      const float c = operand(i >> 4);
      const float d = operand(i >> 6);
      plus(a, b, c);
      difference(a, b, c, d);
      logarithm(a, b, c);
      logarithm(a, a, c);   // the quotient is one
      plus(d * 0.0f, b, c); // straight ahead or behind
      plus(d * 0.0f, b, c * 0.0f);
      difference(a, b, d * 0.0f, c * 0.0f); // no second direction
      difference(a, b, d * 0.0f, c);
      difference(d * 0.0f, c * 0.0f, a, b); // no first direction
      difference(d * 0.0f, c * 0.0f, b * 0.0f, a * 0.0f);
    }
    EXPECT_GT(compared, 6'000'000u);
  }

  /**
   * fmod is exact by the C standard, so the fused remainder has one right answer: the C library's.
   */
  TEST_F(
    X87Fma,
    SmallRemaindersAreExact
  )
  {
    const auto expectSame = [](const double x, const double y) {
      double remainder = 0.0;
      if (fma::SmallRemainder(x, y, remainder)) {
        EXPECT_EQ(std::bit_cast<std::uint64_t>(remainder), std::bit_cast<std::uint64_t>(std::fmod(x, y)))
          << std::hexfloat << x << ", " << y;
        return true;
      }
      return false;
    };
    constexpr double kInfinity = std::numeric_limits<double>::infinity();
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    for (const double x : {1.5, -1.5, 0x1p-1074, -0x1.fffffffffffffp1023}) {
      EXPECT_TRUE(expectSame(x, kInfinity));
      EXPECT_TRUE(expectSame(x, -kInfinity));
      EXPECT_TRUE(expectSame(x, x)); // no remainder, with x's sign
      EXPECT_FALSE(expectSame(x, 0.0));
      EXPECT_FALSE(expectSame(x, kNaN));
      EXPECT_FALSE(expectSame(kNaN, x));
      EXPECT_FALSE(expectSame(kInfinity, x));
      EXPECT_FALSE(expectSame(0.0, x));
    }
    EXPECT_TRUE(expectSame(1.5, 0.1)); // 15 by the rounded quotient, 14 and a remainder in truth
    EXPECT_TRUE(expectSame(0x1p-1022 + 0x1p-1074, 0x1p-1022)); // a denormal remainder
    EXPECT_TRUE(expectSame(0x1p53 - 1.0, 1.0));
    EXPECT_FALSE(expectSame(0x1p53, 1.0));
    std::uint64_t roundedUp = 0;
    for (std::uint64_t i = 0; i < 2'000'000 && !HasFailure(); ++i) {
      const std::uint64_t random = Mix(i + 1);
      const std::uint64_t other = Mix(random);
      const double y =
        std::ldexp(1.0 + std::ldexp(static_cast<double>(random >> 12), -52), static_cast<int>(random % 2044) - 1022);
      const double multiple = y * static_cast<double>(1 + (other >> (12 + other % 52)));
      const double below = std::nextafter(multiple, 0.0);
      if (std::isfinite(multiple)) {
        roundedUp += std::trunc(below / y) * y > below;
        expectSame(below, y);
        expectSame(-below, y);
        expectSame(multiple, -y);
      }
      expectSame(std::bit_cast<double>(random), std::bit_cast<double>(other));
      expectSame(
        static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(random))),
        std::bit_cast<float>(static_cast<std::uint32_t>(other))
      );
    }
    EXPECT_GT(roundedUp, 1000u) << "the quotients that round up are not reached";
  }
} // namespace
