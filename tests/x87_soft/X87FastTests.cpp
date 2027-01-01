// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): guards of the software x87's fast paths (legacy/math/x87/fast). They keep
// the exact model's bits on the inputs hardest to round, and they decide nearly every call. The proof
// over every float is tools/x87-oracle/X87FastProof.cpp; these take seconds.

#include "X87CountedEntries.h"
#include "X87Engine.h"
#include "X87FastRoutines.h"

#include "legacy/math/X87Float.h"
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/fast/ArithmeticAttempt.h"
#include "legacy/math/x87/fast/ExpKernel.h"
#include "legacy/math/x87/fast/LogKernel.h"
#include "legacy/math/x87/model/Arithmetic.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <string_view>

namespace
{
  using namespace x87check;

  struct HardCases
  {
    std::string_view routine;
    bool wrongWithoutMargin; ///< False where the search found no such operands: the call must still be declined.
    std::initializer_list<Operands> cases;
  };

  /**
   * Operands whose approximation lies so close to a rounding midpoint that only the exact model settles
   * them, found by a search of two billion operands per routine or by `scfa_x87_fast_proof --hard-cases`.
   */
  const HardCases kHardCases[] = {
#include "X87FastHardCases.inc"
  };

  /**
   * The counting twin of the routine's entry, or null.
   */
  [[nodiscard]] Routine::Exact CountedEntry(
    const std::string_view name
  ) noexcept
  {
#define SCFA_X87_COUNTED(NAME)                                                                                         \
  if (name == #NAME) {                                                                                                 \
    return &decltype(SignatureOf(&fa::x87::testing::NAME##Exact))::template Exact<&fa::counted::NAME>;                 \
  }
    SCFA_X87_COUNTED(Sinf)
    SCFA_X87_COUNTED(Cosf)
    SCFA_X87_COUNTED(Tanf)
    SCFA_X87_COUNTED(IntrinsicExp)
    SCFA_X87_COUNTED(IntrinsicLn)
    SCFA_X87_COUNTED(IntrinsicLog10)
    SCFA_X87_COUNTED(Acos)
    SCFA_X87_COUNTED(Asin)
    SCFA_X87_COUNTED(Acosf)
    SCFA_X87_COUNTED(Asinf)
    SCFA_X87_COUNTED(Atan2f)
    SCFA_X87_COUNTED(Pow)
    SCFA_X87_COUNTED(IntrinsicLnQuotient)
    SCFA_X87_COUNTED(ScaledLnQuotient)
    SCFA_X87_COUNTED(SinTimesCos)
    SCFA_X87_COUNTED(CosTimesCos)
    SCFA_X87_COUNTED(SinOfProductTimes)
    SCFA_X87_COUNTED(Atan2Plus)
    SCFA_X87_COUNTED(Atan2Difference)
#undef SCFA_X87_COUNTED
    if (name == "SlerpSphericalBlend") {
      return [](const Operands& in, Results& out) noexcept {
        (void)RunSlerp(in, out, [](auto... args) {
          fa::counted::SlerpSphericalBlend(args...);
          return true;
        });
      };
    }
    return nullptr;
  }

  [[nodiscard]] const Routine& Find(
    const std::string_view name
  )
  {
    for (const Routine& routine : kRoutines) {
      if (name == routine.name) {
        return routine;
      }
    }
    ADD_FAILURE() << "no routine " << name;
    return kRoutines[0];
  }

  [[nodiscard]] Results Exact(
    const Routine& routine,
    const Operands& in
  )
  {
    Results out{};
    routine.exact(in, out);
    return out;
  }

  /**
   * Operand `slot` of case `index` for the routines in float arithmetic: sizes around those where a product, a
   * quotient or a sum of squares leaves the float's range or stops absorbing one that did, with mantissas that
   * round up to a power of two or lie at a tie, and zeros, infinities and NaNs among them.
   */
  [[nodiscard]] float RangeEdge(
    const Word index,
    const Word slot
  ) noexcept
  {
    constexpr int kExponents[] = {
      0, 1, 7, -20, -24, -25, -35, -37, -50, -51, -63, -64, -70, -75, -76, -100, -101, -126
    };
    const Word random = Mix((index * 32 + slot + 1) * 0x9E3779B97F4A7C15ull);
    // One case in four mixes in special values; the others stay finite, or few results would be.
    if (index % 4 == 0 && random % 8 == 0) {
      constexpr float kSpecial[] = {0x1p-149f, 0x1.fffffcp-127f, 0x1p127f, 0x1p64f, INFINITY, -INFINITY, NAN, -0.0f};
      return kSpecial[(random >> 8) % std::size(kSpecial)];
    }
    if ((random >> 4) % 8 == 0) {
      return 0.0f;
    }
    constexpr std::uint32_t kMantissas[] = {0, 1, 0x7FFFFF, 0x7FFFFE, 0x400000, 0x3504F3, 0x3504F4};
    const std::uint32_t mantissa =
      (random >> 11) % 2 == 0 ? kMantissas[(random >> 12) % std::size(kMantissas)] : (random >> 40) & 0x7FFFFF;
    const int exponent = kExponents[(random >> 16) % std::size(kExponents)] + static_cast<int>((random >> 24) % 3) - 1;
    const float size = std::ldexp(std::bit_cast<float>(0x3F800000u | mantissa), exponent);
    return (random >> 32) % 2 == 0 ? size : -size;
  }

  /**
   * Zero, or a random mantissa with an exponent within two of the given one.
   */
  [[nodiscard]] float SmallFactor(
    const Word index,
    const Word slot,
    const int exponent
  ) noexcept
  {
    const Word random = Mix((index * 32 + slot + 1) * 0x9E3779B97F4A7C15ull);
    if (random % 2 == 0) {
      return 0.0f;
    }
    const auto mantissa = static_cast<std::uint32_t>(random >> 40) & 0x7FFFFF;
    return std::ldexp(std::bit_cast<float>(0x3F800000u | mantissa), exponent + static_cast<int>((random >> 8) % 5) - 2);
  }

  [[nodiscard]] std::uint32_t FloatBits(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }
} // namespace

// Operands of any size and kind: denormals, whose products only a register holds, huge ones, infinities, NaNs.
// Operands of any size and kind: denormals, whose products only a register holds, huge ones, infinities, NaNs.
TEST(
  X87Fast,
  OperandsOfAnySizeKeepTheExactBits
)
{
  for (const Routine& routine : kRoutines) {
    for (Word i = 0; i < 300'000; ++i) {
      Operands in = GameCase(routine, i);
      const Word random = Mix(i + 1);
      for (Word replaced = 0; replaced <= random % 3; ++replaced) {
        const std::size_t slot = (random >> (8 + 8 * replaced)) % routine.operands;
        const Word bits = Mix(random + replaced);
        if ((routine.doubles >> slot & 1) == 0) {
          in[slot] = bits & 0xFFFFFFFF;
        } else {
          in[slot] = bits;
          if ((random >> 40) % 2 == 0) { // a double of a float's size
            in[slot] = ToWord(static_cast<double>(FromWord<float>(bits & 0xFFFFFFFF)));
          }
        }
      }
      Results got{};
      routine.engine(in, got);
      ASSERT_EQ(got, Exact(routine, in)) << routine.name << " case " << i;
    }
  }
}

/**
 * A margin only holds with an error below it, and a wrong bit needs an operand near a midpoint besides: of 20 million
 * pairs of denormals none showed a kernel that was off by twice its margin. So the kernels' own errors are measured,
 * here on operands of every size, against the C library's functions, which are within 2 ulps.
 */
TEST(
  X87Fast,
  KernelsStayWithinTheirMargins
)
{
  namespace fast = fa::x87::fast;
  const auto distance = [](const double got, const double want) {
    const auto difference = std::bit_cast<std::int64_t>(got) - std::bit_cast<std::int64_t>(want);
    return static_cast<std::uint64_t>(difference < 0 ? -difference : difference);
  };
  constexpr std::uint64_t kLibrary = 2;
  constexpr auto kPowerLogError = static_cast<std::uint64_t>(fast::kLnPowerError.Sum()) + 1;
  for (Word i = 0; i < 2'000'000; ++i) {
    const Word random = Mix(i + 1);
    // Every fourth pair is denormal in both, every fourth in one of them.
    const std::uint32_t mask = i % 4 == 0 ? 0x807FFFFF : 0xFFFFFFFF;
    const auto y = std::bit_cast<float>(static_cast<std::uint32_t>(random) & (i % 4 == 1 ? 0x807FFFFF : mask));
    const auto x = std::bit_cast<float>(static_cast<std::uint32_t>(random >> 32) & (i % 4 == 2 ? 0x807FFFFF : mask));
    double angle = 0.0;
    if (fast::Atan2<fast::AngleFor::Store>(y, x, angle)) {
      ASSERT_LE(distance(angle, std::atan2(double{y}, double{x})), fast::kArctangentMargin - kLibrary)
        << y << ", " << x;
    }
    if (fast::Atan2<fast::AngleFor::Sum>(y, x, angle)) {
      const double want = std::atan2(double{y}, double{x});
      ASSERT_LE(std::abs(angle - want), std::abs(want) * (fast::kArctangentRelative - kLibrary * 0x1p-52))
        << y << ", " << x;
    }
    const float unit = std::ldexp(
      std::bit_cast<float>(0x3F800000u | (static_cast<std::uint32_t>(random) & 0x7FFFFF)),
      -1 - static_cast<int>(random >> 60) * 9
    );
    const float square = fast::AcosAsinSquaref(unit);
    const double other = std::sqrt(square);
    ASSERT_LE(
      distance(fast::UnitAngle(other, unit, square, unit * unit), std::atan2(other, double{unit})),
      fast::kUnitAngleMargin - kLibrary
    ) << unit;
    ASSERT_LE(
      distance(fast::UnitAngle(unit, other, unit * unit, square), std::atan2(double{unit}, other)),
      fast::kUnitAngleMargin - kLibrary
    ) << unit;
    if (std::isnormal(x) && x > 0.0f) {
      ASSERT_LE(distance(fast::Ln(x), std::log(double{x})), fast::kLogMargin - kLibrary) << x;
    }
    // Every other double lies near 1, where a logarithm is small beside the table's.
    const double wide = std::abs(std::bit_cast<double>(random));
    const double base = i % 2 == 0
      ? wide
      : 1.0 + std::ldexp(static_cast<double>(random >> 32) - 0x1p31, -32 - static_cast<int>(random % 20));
    if (std::isnormal(base) && base < 0x1p1023) {
      ASSERT_LE(distance(fast::Ln(base), std::log(base)), fast::kLogMargin - kLibrary) << base;
      ASSERT_LE(distance(fast::Ln<fast::LogFor::Power>(base), std::log(base)), kPowerLogError + kLibrary) << base;
    }
    const double exponent = std::ldexp(static_cast<double>(random >> 11), -53) * 252.0 - 126.0;
    const double steps = std::nearbyint(exponent * 128.0);
    const auto whole = static_cast<fa::x87::detail::u64>(static_cast<std::int64_t>(steps));
    ASSERT_LE(distance(fast::Exp2(whole, exponent - steps / 128.0), std::exp2(exponent)), fast::kPowerMargin - kLibrary)
      << exponent;
  }
}

/**
 * The largest denormal y looks larger than it is by more than any other.
 */
TEST(
  X87Fast,
  ArctangentTurnsNoDenormalBeyondItsAngle
)
{
  namespace fast = fa::x87::fast;
  const float largest = std::bit_cast<float>(0x007FFFFFu);
  double angle = 0.0;
  EXPECT_FALSE(fast::Atan2<fast::AngleFor::Store>(largest, std::bit_cast<float>(0x027FFFFFu), angle));
  EXPECT_FALSE(fast::Atan2<fast::AngleFor::Sum>(largest, std::bit_cast<float>(0x027FFFFFu), angle));
  for (const float x : {0x1p-122f, -0x1p-122f}) {
    const double want = std::atan2(double{largest}, double{x});
    ASSERT_TRUE(fast::Atan2<fast::AngleFor::Store>(largest, x, angle));
    EXPECT_NEAR(angle, want, std::abs(want) * 0x1p-40);
    ASSERT_TRUE(fast::Atan2<fast::AngleFor::Sum>(largest, x, angle));
    EXPECT_NEAR(angle, want, std::abs(want) * 0x1p-47);
  }
}

/**
 * fmod is exact by the C standard. Its quotient may round up to the next whole number, just below a multiple of y, and
 * an infinite y must leave x.
 */
TEST(
  X87Fast,
  SmallRemaindersAreExact
)
{
  const auto expectSame = [](const double x, const double y) {
    double remainder = 0.0;
    if (fa::x87::SmallRemainder(x, y, remainder)) {
      EXPECT_EQ(std::bit_cast<Word>(remainder), std::bit_cast<Word>(std::fmod(x, y)))
        << std::hexfloat << x << ", " << y;
      return true;
    }
    return false;
  };
  if constexpr (!fa::x87::detail::kHardwareFma) {
    EXPECT_FALSE(expectSame(1.5, 1.0)) << "without a fused operation every call belongs to the CRT's loop";
    return;
  }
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
  EXPECT_TRUE(expectSame(1.5, 0.1));                         // 15 by the rounded quotient, 14 and a remainder in truth
  EXPECT_TRUE(expectSame(0x1p-1022 + 0x1p-1074, 0x1p-1022)); // a denormal remainder
  EXPECT_TRUE(expectSame(0x1p53 - 1.0, 1.0));
  EXPECT_FALSE(expectSame(0x1p53, 1.0));
  Word roundedUp = 0;
  for (Word i = 0; i < 2'000'000 && !HasFailure(); ++i) {
    const Word random = Mix(i + 1);
    const Word other = Mix(random);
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

/**
 * The register's own NaNs and denormals, which a product in the host's arithmetic doesn't give.
 */
TEST(
  X87Fast,
  ProductsKeepTheExactBits
)
{
  const float kEdges[] = {
    0.0f,
    1.0f,
    std::bit_cast<float>(0x00000001u),
    std::bit_cast<float>(0x007FFFFFu),
    std::numeric_limits<float>::min(),
    std::numeric_limits<float>::max(),
    std::numeric_limits<float>::infinity(),
    std::bit_cast<float>(0x7F800001u), // signaling
    std::bit_cast<float>(0x7FC00000u),
    std::bit_cast<float>(0x7FE12345u)
  };
  const auto expectSame = [](const float a, const float b) {
    EXPECT_EQ(FloatBits(x87_tests::AsUnit<&fa::x87::Multiply>(a, b)), FloatBits(fa::x87::exact::Multiply(a, b)))
      << std::hex << FloatBits(a) << " * " << FloatBits(b);
  };
  // Rounded once, below the least normal float; by the register and then the store, that float.
  expectSame(std::bit_cast<float>(0x3F800801u), std::bit_cast<float>(0x007FF7FFu));
  for (const float a : kEdges) {
    for (const float b : kEdges) {
      expectSame(a, b);
      expectSame(-a, b);
      expectSame(a, -b);
    }
  }
  for (Word i = 0; i < 2'000'000 && !HasFailure(); ++i) {
    const Word random = Mix(i + 1);
    expectSame(
      std::bit_cast<float>(static_cast<std::uint32_t>(random)),
      std::bit_cast<float>(static_cast<std::uint32_t>(random >> 32))
    );
  }
}

/**
 * The spherical blend stores a lane before it loads the next, so buffers that overlap by part of their length
 * feed a result back in: an overflow becomes an infinite operand, and the x87's NaN isn't every CPU's.
 */
TEST(
  X87Fast,
  OverlappingBuffersKeepTheExactBits
)
{
  constexpr int kFirst = 3; // where the output lies: three floats of room before and after it
  const auto check = [](const auto& run, const auto& exact, const char* const routine) {
    for (int first = 0; first <= 2 * kFirst; ++first) {
      for (int second = 0; second <= 2 * kFirst; ++second) {
        for (Word i = 0; i < 2'000; ++i) {
          float got[kFirst * 2 + 4];
          for (Word slot = 0; slot < std::size(got); ++slot) {
            const Word random = Mix(i * 16 + slot + 1);
            constexpr float kSizes[] = {0.0f, -0.0f, 0x1.fffffep127f, -0x1.fffffep127f, 0x1p-149f, 1.0f, NAN};
            got[slot] = random % 2 == 0 ? kSizes[(random >> 8) % std::size(kSizes)] : RangeEdge(i, slot);
          }
          float expected[std::size(got)];
          std::copy(std::begin(got), std::end(got), expected);
          x87_tests::TurnAll(got);
          run(got + kFirst, got + first, got + second);
          x87_tests::TurnAll(got);
          exact(expected + kFirst, expected + first, expected + second);
          for (std::size_t slot = 0; slot < std::size(got); ++slot) {
            ASSERT_EQ(FloatBits(got[slot]), FloatBits(expected[slot]))
              << routine << " from " << first << " and " << second << " case " << i << " slot " << slot;
          }
        }
      }
    }
  };
  namespace exact = fa::x87::testing;
  for (const float t : {0.5f, 0.25f, 0x1p-149f}) {
    check([t](float* const out, const float* const a, const float* const b) {
      fa::x87::SlerpSphericalBlend(out, a, b, 3.0f, 1.0f - t, t);
    }, [t](float* const out, const float* const a, const float* const b) {
      exact::SlerpSphericalBlendExact(out, a, b, 3.0f, 1.0f - t, t);
    }, "SlerpSphericalBlend");
  }
  for (const float scale : {0x1p20f, 0x1.5p-30f}) {
    check([scale](float* const out, const float* const a, const float* const b) {
      fa::x87::ScaleVector(out, a, scale);
      fa::x87::ScaleVectorToLength(out, b, 3.0f, scale);
      fa::x87::ScaleVectorToLengthOf(out, a, b, scale);
    }, [scale](float* const out, const float* const a, const float* const b) {
      exact::ScaleVectorExact(out, a, scale);
      exact::ScaleVectorToLengthExact(out, b, 3.0f, scale);
      exact::ScaleVectorToLengthOfExact(out, a, b, scale);
    }, "the vector scalings");
  }

  // Each stored lane is the next one's operand.
  float lanes[] = {1.0f, 3.0f, 5.0f, 0.0f};
  fa::x87::ScaleVector(lanes + 1, lanes, 2.0f);
  EXPECT_EQ(lanes[1], 2.0f);
  EXPECT_EQ(lanes[2], 4.0f);
  EXPECT_EQ(lanes[3], 8.0f);
}

/**
 * The compiler evaluates a call with constant operands itself, and a repeated one once. No fast path may
 * therefore learn of a lost result from the CPU's exception flags, which such a call never raises.
 */
TEST(
  X87Fast,
  ConstantOperandsKeepTheExactBits
)
{
  using namespace fa::x87;
  const auto length = [](const float (&v)[3]) __attribute__((always_inline)) {
    float out = 0.0f;
    return fast::VectorLengthZYX(v, out) ? out : fa::x87::testing::VectorLengthZYXExact(v);
  };
  EXPECT_EQ(FloatBits(length({0x1p65f, 0.0f, 0.0f})), 0x60000000u);
  EXPECT_EQ(FloatBits(length({0x1p-80f, 0.0f, 0.0f})), 0x17800000u);
  for (const float other : {0.0f, 1.0f, 2.0f}) {
    EXPECT_EQ(FloatBits(length({0x1p65f, other, other})), 0x60000000u);
  }

  float scaled[3];
  EXPECT_FALSE(fast::ScaleVector(scaled, std::initializer_list<float>{0x1p100f, 1.0f, 1.0f}.begin(), 0x1p100f));
  EXPECT_FALSE(fast::ScaleVector(scaled, std::initializer_list<float>{0x1.8p-100f, 1.0f, 1.0f}.begin(), 0x1p-49f));
  EXPECT_FALSE(
    fast::ScaleVectorToLength(scaled, std::initializer_list<float>{1.0f, 1.0f, 1.0f}.begin(), 0x1p100f, 0x1p-100f)
  );
  float out;
  EXPECT_FALSE(fast::TwisterWordInRange(0.0f, 0x1.8p-126f, 1u, out));
  EXPECT_FALSE(fast::BilinearHeight(-0x1p127f, 0x1p127f, 0.0f, 0.0f, 0.5f, 0.5f, out));
  constexpr float kHugeBox[15] = {0, 0, 0, 0x1p100f, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 1};
  FloatLanes radii;
  const auto inside = fast::BoxRadiiOnAxes<fast::BoxCheck::Operands>(
    kHugeBox, FloatLanes(0x1p100f), FloatLanes(0.0f), FloatLanes(0.0f), radii
  );
  EXPECT_FALSE(__builtin_reduce_or(inside));
}

/**
 * Every operand of X87Float has 24 bits, and an invalid operation leaves the x87's NaN on every CPU.
 */
TEST(
  X87Fast,
  HelperTypeKeepsTheRegistersNaNs
)
{
  using fa::X87Float;
  const auto bits = [](const X87Float value) {
    return FloatBits(platform::NanToPc(static_cast<float>(value)));
  };
  const X87Float zero = 0.0f;
  const X87Float infinity = INFINITY;
  const X87Float small = platform::NanFromPc(std::bit_cast<float>(0x7FC00001u));
  const X87Float large = platform::NanFromPc(std::bit_cast<float>(0x7FC00003u));
  const X87Float negative = platform::NanFromPc(std::bit_cast<float>(0xFFC00001u));
  EXPECT_EQ(bits(zero / zero), 0xFFC00000u);
  EXPECT_EQ(bits(infinity - infinity), 0xFFC00000u);
  EXPECT_EQ(bits(zero * infinity), 0xFFC00000u);
  EXPECT_EQ(bits(small + large), 0x7FC00003u);
  EXPECT_EQ(bits(large - small), 0x7FC00003u);
  EXPECT_EQ(bits(negative * small), 0x7FC00001u);
  EXPECT_EQ(bits(small * negative), 0x7FC00001u);
  EXPECT_EQ(bits(X87Float(1.0f) - negative), 0xFFC00001u);
  EXPECT_EQ(bits(-zero * X87Float(2.0f)), 0x80000000u);
}

/**
 * A sum that is stored at once is a float operation where the result is finite, and the register's elsewhere.
 */
TEST(
  X87Fast,
  StoredSumsKeepTheRegistersBits
)
{
  using fa::X87Float;
  EXPECT_EQ(FloatBits(platform::NanToPc(fa::SubtractStored(INFINITY, INFINITY))), 0xFFC00000u);
  EXPECT_EQ(FloatBits(platform::NanToPc(fa::AddStored(INFINITY, -INFINITY))), 0xFFC00000u);
  constexpr std::uint32_t kEdges[] = {
    0x00000000u,
    0x00000001u,
    0x007FFFFFu,
    0x00800000u,
    0x33800000u,
    0x3F7FFFFFu,
    0x3F800000u,
    0x3F800001u,
    0x4B7FFFFFu,
    0x4B800000u,
    0x7F000000u,
    0x7F7FFFFFu,
    0x7F800000u,
    0x7F800001u,
    0x7FC00000u,
    0x7FC00001u,
    0x7FC00003u,
  };
  for (const std::uint32_t first : kEdges) {
    for (const std::uint32_t second : kEdges) {
      for (const std::uint32_t signs : {0u, 1u, 2u, 3u}) {
        const float a = std::bit_cast<float>(first | (signs & 1u) << 31);
        const float b = std::bit_cast<float>(second | (signs >> 1) << 31);
        EXPECT_EQ(FloatBits(fa::AddStored(a, b)), FloatBits(static_cast<float>(X87Float(a) + X87Float(b))))
          << std::hex << FloatBits(a) << " + " << FloatBits(b);
        EXPECT_EQ(FloatBits(fa::SubtractStored(a, b)), FloatBits(static_cast<float>(X87Float(a) - X87Float(b))))
          << std::hex << FloatBits(a) << " - " << FloatBits(b);
      }
    }
  }
}

/**
 * The routines in float arithmetic answer only where no result left the float's range: at the edges of that
 * range their checks must see every loss.
 */
TEST(
  X87Fast,
  FloatArithmeticKeepsTheExactBits
)
{
  using namespace fa::x87;
  namespace exact = fa::x87::testing;
  for (Word i = 0; i < 1'000'000; ++i) {
    float v[18];
    for (Word slot = 0; slot < std::size(v); ++slot) {
      v[slot] = RangeEdge(i, slot);
    }
    const float x = v[0];
    const float y = v[1];
    const float z = v[2];
    ASSERT_EQ(FloatBits(x87_tests::AsUnit<&fa::x87::VectorLengthZYX>(v)), FloatBits(exact::VectorLengthZYXExact(v)))
      << "case " << i;
    ASSERT_EQ(
      FloatBits(x87_tests::AsUnit<&fa::x87::BilinearHeight>(x, y, z, v[3], v[4], v[5])),
      FloatBits(exact::BilinearHeightExact(x, y, z, v[3], v[4], v[5]))
    ) << "case "
      << i;
    ASSERT_EQ(
      FloatBits(x87_tests::AsUnit<&fa::x87::SubtractBilinearHeight>(v[6], x, y, z, v[3], v[4], v[5])),
      FloatBits(exact::SubtractBilinearHeightExact(v[6], x, y, z, v[3], v[4], v[5]))
    ) << "case "
      << i;
    const auto word = static_cast<std::uint32_t>(Mix(i) >> (i % 33));
    ASSERT_EQ(
      FloatBits(x87_tests::AsUnit<&fa::x87::TwisterWordInRange>(x, y, word)),
      FloatBits(exact::TwisterWordInRangeExact(x, y, word))
    ) << "case "
      << i;

    const auto same = [&](const float (&got)[3], const float (&expected)[3], const char* const routine) {
      for (int lane = 0; lane < 3; ++lane) {
        EXPECT_EQ(FloatBits(got[lane]), FloatBits(expected[lane])) << routine << " case " << i << " lane " << lane;
      }
    };
    float got[3];
    float expected[3];
    x87_tests::AsUnitInto<&fa::x87::ScaleVector>(got, v, v[3]);
    exact::ScaleVectorExact(expected, v, v[3]);
    same(got, expected, "ScaleVector");
    x87_tests::AsUnitInto<&fa::x87::ScaleVectorToLength>(got, v, std::fabs(v[3]), v[4]);
    exact::ScaleVectorToLengthExact(expected, v, std::fabs(v[3]), v[4]);
    same(got, expected, "ScaleVectorToLength");
    const float target[3] = {v[3], v[4], v[5]};
    x87_tests::AsUnitInto<&fa::x87::ScaleVectorToLengthOf>(got, v, target, v[6]);
    exact::ScaleVectorToLengthOfExact(expected, v, v + 3, v[6]);
    same(got, expected, "ScaleVectorToLengthOf");
    float inPlace[3] = {x, y, z};
    float exactInPlace[3] = {x, y, z};
    x87_tests::TurnAll(inPlace);
    ScaleVectorMaxLength(&inPlace[0], &inPlace[1], &inPlace[2], platform::NanFromPc(v[4]), platform::NanFromPc(v[3]));
    x87_tests::TurnAll(inPlace);
    exact::ScaleVectorMaxLengthExact(&exactInPlace[0], &exactInPlace[1], &exactInPlace[2], v[4], v[3]);
    same(inPlace, exactInPlace, "ScaleVectorMaxLength");

    FloatLanes axes[3];
    for (Word lane = 0; lane < 4; ++lane) {
      for (Word component = 0; component < 3; ++component) {
        axes[component][lane] = RangeEdge(i, 18 + lane * 3 + component);
      }
    }
    // Two products next to each other below 2^-126 cancel to zero in floats and not on the x87. The extents
    // bring the difference into range.
    if (i % 4 == 2) {
      std::fill(&v[3], &v[12], 0.0f);
      const Word boxAxis = 3 + i / 4 % 3 * 3;
      v[boxAxis] = SmallFactor(i, 3, -51);
      v[boxAxis + 1] = std::nextafter(v[boxAxis], 1.0f);
      for (Word slot = 12; slot < 15; ++slot) {
        v[slot] = SmallFactor(i, slot, 60);
      }
      for (int lane = 0; lane < 4; ++lane) {
        axes[0][lane] = SmallFactor(i, 18 + lane, -75);
        axes[1][lane] = -axes[0][lane];
        axes[2][lane] = 0.0f;
      }
    }
    const FloatLanes radii = BoxRadiiOnAxes(
      x87_tests::Turned(v), x87_tests::Turned(axes[0]), x87_tests::Turned(axes[1]), x87_tests::Turned(axes[2])
    );
    for (Word lane = 0; lane < 4; ++lane) {
      const float axis[3] = {axes[0][lane], axes[1][lane], axes[2][lane]};
      EXPECT_EQ(FloatBits(platform::NanToPc(radii[lane])), FloatBits(exact::BoxRadiusOnAxisExact(v, axis)))
        << "BoxRadiiOnAxes case " << i << " lane " << lane;
    }
    if (HasFailure()) {
      return;
    }
  }
}

/**
 * A word below 2^31 keeps its 31 bits, so its product with the range can lie next to a 24-bit midpoint and
 * round onto it in double. Rounded once more from there it would go to the even neighbour, half of the time
 * the wrong one.
 */
TEST(
  X87Fast,
  TwisterWordRoundsItsProductOnce
)
{
  constexpr std::uint32_t kMask = (1u << 31) - 1;
  for (Word i = 0; i < 100'000; ++i) {
    const std::uint32_t range = 0xC00001u | (static_cast<std::uint32_t>(Mix(i + 1)) & 0x3FFFFEu); // 24 bits, odd
    std::uint32_t inverse = range; // modulo 2^32, by Newton's iteration
    for (int step = 0; step < 4; ++step) {
      inverse *= 2 - range * inverse;
    }
    for (const std::uint32_t offset : {(1u << 30) - 1, (1u << 30) + 1}) {
      const std::uint32_t word = offset * inverse & kMask;
      const float upper = static_cast<float>(range);
      ASSERT_EQ(
        FloatBits(x87_tests::AsUnit<&fa::x87::TwisterWordInRange>(0.0f, upper, word)),
        FloatBits(fa::x87::testing::TwisterWordInRangeExact(0.0f, upper, word))
      ) << std::hex
        << range << " " << word;
    }
  }
}

/**
 * What the engine calls gives the exact model's bits on the hard cases. The fast path must decline each of
 * them; without its margin it would answer, and store something else where the table says so.
 */
TEST(
  X87Fast,
  HardCasesKeepTheExactBits
)
{
  for (const Routine& routine : kRoutines) {
    EXPECT_TRUE(
      std::ranges::any_of(
        kHardCases,
        [&](const HardCases& hard) {
      return hard.routine == routine.name;
    }
      )
    ) << routine.name
      << " has no hard cases";
  }
  for (const HardCases& hard : kHardCases) {
    ASSERT_NE(hard.cases.size(), 0u) << hard.routine;
    const Routine& routine = Find(hard.routine);
    for (const Operands& in : hard.cases) {
      const Results expected = Exact(routine, in);
      Results got{};
      routine.engine(in, got);
      EXPECT_EQ(got, expected) << routine.name << std::hex << " 0x" << in[0] << " 0x" << in[1];
      if constexpr (fa::x87::detail::kHardwareFma) {
        Results undecided{};
        EXPECT_FALSE(routine.fast(in, undecided)) << routine.name << std::hex << " 0x" << in[0] << " 0x" << in[1];
        Results wrong{};
        EXPECT_TRUE(routine.withoutMargin(in, wrong)) << routine.name;
        EXPECT_EQ(wrong != expected, hard.wrongWithoutMargin)
          << routine.name << std::hex << " 0x" << in[0] << " 0x" << in[1];
      }
    }
  }
}

/**
 * One reduction gives both results, so each is checked on every quadrant and on operands of any size.
 */
TEST(
  X87Fast,
  SineCosinePairKeepsTheExactBits
)
{
  for (Word i = 0; i < 1'000'000; ++i) {
    const auto bits = static_cast<std::uint32_t>(Mix(i));
    const float x =
      i % 4 == 0 ? std::bit_cast<float>(bits) : static_cast<float>(static_cast<std::int32_t>(bits)) * 0x1p-26f;
    const fa::x87::SineCosine pair = fa::x87::SinCosf(x);
    ASSERT_EQ(FloatBits(pair.sine), FloatBits(fa::x87::testing::SinfExact(x))) << std::hex << FloatBits(x);
    ASSERT_EQ(FloatBits(pair.cosine), FloatBits(fa::x87::testing::CosfExact(x))) << std::hex << FloatBits(x);
  }
}

/**
 * Headings that agree or lie along an axis: the difference cancels, or an operand is zero.
 */
TEST(
  X87Fast,
  AgreeingHeadingsKeepTheExactBits
)
{
  namespace fast = fa::x87::fast;
  unsigned undecided = 0;
  constexpr Word kCases = 400'000;
  for (Word i = 0; i < kCases; ++i) {
    const auto coordinate = [i](const Word lane) {
      return static_cast<float>(static_cast<std::int32_t>(Mix(i * 8 + lane))) * 0x1p-21f;
    };
    const float y = i % 8 == 1 ? 0.0f : i % 8 == 3 ? -0.0f : coordinate(0);
    const float x = i % 8 == 5 ? 0.0f : coordinate(1);
    const float scale = i % 2 == 0 ? 1.0f : 0.25f;
    const float otherY = i % 8 == 7 ? coordinate(2) : y * scale;
    const float otherX = i % 8 == 7 ? 0.0f : std::nextafter(x * scale, i % 4 < 2 ? x * scale : INFINITY);
    const float got = x87_tests::AsUnit<&fa::x87::Atan2Difference>(y, x, otherY, otherX);
    const float want = fa::x87::testing::Atan2DifferenceExact(y, x, otherY, otherX);
    ASSERT_EQ(FloatBits(got), FloatBits(want)) << y << ' ' << x << ' ' << otherY << ' ' << otherX;
    float ignored = 0.0f;
    undecided +=
      fast::Atan2Difference(y, x, otherY, otherX, ignored) || fast::RetryAtan2Difference(y, x, otherY, otherX, ignored)
      ? 0
      : 1;
  }
  RecordProperty("undecided", static_cast<int>(undecided));
  EXPECT_LE(undecided, kCases / 4) << "only a difference of exactly zero may need the exact model";
}

/**
 * Operands at which a routine is exact: no rounding decision accepts them, so each has its own branch.
 */
TEST(
  X87Fast,
  ExactCasesKeepTheExactBits
)
{
  for (int exponent = -1022; exponent <= 1022; ++exponent) {
    const double base = std::ldexp(1.0, exponent);
    const int limit = std::min(4200, 2100 / std::max(1, std::abs(exponent)) + 2);
    for (int halves = -limit; halves <= limit; ++halves) {
      const double power = halves * 0.5;
      ASSERT_EQ(
        std::bit_cast<Word>(x87_tests::AsUnit<&fa::x87::Pow>(base, power)),
        std::bit_cast<Word>(fa::x87::testing::PowExact(base, power))
      ) << base
        << ' ' << power;
    }
  }
  double one = 0.0;
  EXPECT_TRUE(fa::x87::fast::PowOfPowerOfTwo(1.0, 0.3, one));
  EXPECT_EQ(one, 1.0);

  constexpr float kEnds[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f};
  for (Word i = 0; i < 200'000; ++i) {
    const auto lane = [i](const Word at) {
      return static_cast<float>(static_cast<std::int32_t>(Mix(i * 16 + at))) * 0x1p-31f;
    };
    const float a = kEnds[i % 5];
    const float b = i % 3 == 0 ? kEnds[i / 5 % 5] : lane(0) * 3.0f;
    const float c = i % 7 == 0 ? kEnds[i / 25 % 5] : lane(1) * 9.0f;
    ASSERT_EQ(
      FloatBits(x87_tests::AsUnit<&fa::x87::SinTimesCos>(a, b)), FloatBits(fa::x87::testing::SinTimesCosExact(a, b))
    );
    ASSERT_EQ(
      FloatBits(x87_tests::AsUnit<&fa::x87::SinOfProductTimes>(a, b, c)),
      FloatBits(fa::x87::testing::SinOfProductTimesExact(a, b, c))
    );
    const float from[4] = {lane(2), lane(3), i % 3 == 0 ? 0.0f : lane(4), i % 5 == 0 ? -0.0f : lane(5)};
    const float to[4] = {lane(6), i % 3 == 1 ? -0.0f : lane(7), lane(8), lane(9)};
    const float angle = lane(10) * 3.0f;
    float got[4];
    float want[4];
    fa::x87::SlerpSphericalBlend(got, from, to, angle, 1.0f - a, a);
    fa::x87::testing::SlerpSphericalBlendExact(want, from, to, angle, 1.0f - a, a);
    for (int at = 0; at < 4; ++at) {
      ASSERT_EQ(FloatBits(got[at]), FloatBits(want[at])) << angle << ' ' << a;
    }
  }
}

/**
 * Around every midpoint, where a margin too small shows first.
 */
TEST(
  X87Fast,
  NearMidpointsKeepTheExactBits
)
{
  for (const Routine& routine : kRoutines) {
    for (Word i = 0; i < 1'000'000; ++i) {
      const Operands in = GameCase(routine, i);
      Results ignored{};
      if (fa::x87::detail::kHardwareFma && routine.decidesFarFromMidpoints(in, ignored)) {
        continue;
      }
      if (!fa::x87::detail::kHardwareFma && i % 64 != 0) {
        continue;
      }
      Results got{};
      routine.engine(in, got);
      ASSERT_EQ(got, Exact(routine, in)) << routine.name << " case " << i;
    }
  }
}

/**
 * The exact model costs up to a hundred times a fast path, so the share of calls it takes is the speed.
 */
TEST(
  X87Fast,
  UndecidedCallsStayWithinBudget
)
{
  if constexpr (!fa::x87::detail::kHardwareFma) {
#if SCFA_ARCH_ARM64
    FAIL() << "ARM64 always has a fused multiply-add: the fast paths are switched off "
              "(docs/development/X87_MATH.md, Compiler settings)";
#endif
    GTEST_SKIP() << "the fast paths need a fused multiply-add instruction";
  }
  for (const Routine& routine : kRoutines) {
    const Routine::Exact entry = CountedEntry(routine.name);
    ASSERT_NE(entry, nullptr) << routine.name;
    fa::counted::modelCalls = 0;
    for (Word i = 0; i < 1'000'000; ++i) {
      Results ignored{};
      entry(GameCase(routine, i), ignored);
    }
    EXPECT_LE(fa::counted::modelCalls, routine.undecidedPerMillion) << routine.name;
    RecordProperty(routine.name, static_cast<int>(fa::counted::modelCalls));
  }
}

/**
 * A length of zero and headings along +z are answered without the procedures: the zeros keep their signs, and an
 * operand that makes a NaN still gets the exact routine's.
 */
TEST(
  X87Fast,
  ZeroLengthsAndHeadingsKeepTheirSigns
)
{
  namespace exact = fa::x87::testing;
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
  constexpr float kZeros[] = {0.0f, -0.0f};
  constexpr float kOperands[] = {0.0f, -0.0f, 1.0f, -1.0f, 1e-45f, 0x1p-126f, 3.0e38f, kInfinity, -kInfinity, kNaN};
  for (const float first : kZeros) {
    for (const float second : kZeros) {
      for (const float a : kOperands) {
        for (const float b : kOperands) {
          EXPECT_EQ(
            FloatBits(x87_tests::AsUnit<&fa::x87::Atan2Difference>(first, a, second, b)),
            FloatBits(exact::Atan2DifferenceExact(first, a, second, b))
          ) << first
            << ' ' << a << ' ' << second << ' ' << b;
          const float source[3] = {a, -2.0f, second};
          const float target[3] = {first, second, first};
          float got[3];
          float expected[3];
          x87_tests::AsUnitInto<&fa::x87::ScaleVectorToLength>(got, source, b, first);
          exact::ScaleVectorToLengthExact(expected, source, b, first);
          float gotOf[3];
          float expectedOf[3];
          x87_tests::AsUnitInto<&fa::x87::ScaleVectorToLengthOf>(gotOf, source, target, b);
          exact::ScaleVectorToLengthOfExact(expectedOf, source, target, b);
          for (int lane = 0; lane < 3; ++lane) {
            EXPECT_EQ(FloatBits(got[lane]), FloatBits(expected[lane])) << a << ' ' << b << " lane " << lane;
            EXPECT_EQ(FloatBits(gotOf[lane]), FloatBits(expectedOf[lane])) << a << ' ' << b << " lane " << lane;
          }
        }
      }
    }
  }
}

/**
 * Operands a game repeats and random ones never meet: each leaves the first rounding decision at a tie, a
 * cancelled difference or a zero.
 */
TEST(
  X87Fast,
  StructuredOperandsStayWithinBudget
)
{
  if constexpr (!fa::x87::detail::kHardwareFma) {
    GTEST_SKIP() << "the fast paths need a fused multiply-add instruction";
  }
  const auto modelCallsPerMillion = [](const auto& call) {
    fa::counted::modelCalls = 0;
    for (Word i = 0; i < 1'000'000; ++i) {
      const auto random = [&](const Word slot, const double low, const double high) {
        return static_cast<float>(low + (high - low) * (static_cast<double>(Mix(i * 8 + slot + 1) >> 11) * 0x1p-53));
      };
      call(random);
    }
    return fa::counted::modelCalls;
  };
  namespace entries = fa::counted;
  volatile double sink = 0.0;
  const auto equalHeadings = modelCallsPerMillion([&](const auto& random) {
    const float y = random(0, -1000.0, 1000.0);
    const float x = random(1, -1000.0, 1000.0);
    sink = entries::Atan2Difference(y, x, y, x);
  });
  EXPECT_LE(equalHeadings, 2'000);
  const auto headingsAlongAnAxis = modelCallsPerMillion([&](const auto& random) {
    sink = entries::Atan2Difference(random(0, -1000.0, 1000.0), random(1, -1000.0, 1000.0), 0.0f, 5.0f);
  });
  EXPECT_EQ(headingsAlongAnAxis, 0);
  const auto headingsBothAlongZ = modelCallsPerMillion([&](const auto& random) {
    sink = entries::Atan2Difference(0.0f, random(0, 0.1, 1000.0), -0.0f, random(1, 0.1, 1000.0));
  });
  EXPECT_EQ(headingsBothAlongZ, 0);
  const auto lengthsOfZero = modelCallsPerMillion([&](const auto& random) {
    const float source[3] = {random(0, -100.0, 100.0), random(1, -100.0, 100.0), random(2, -100.0, 100.0)};
    const float zeros[3] = {0.0f, -0.0f, 0.0f};
    float scaled[3];
    entries::ScaleVectorToLength(scaled, source, random(3, 0.1, 1000.0), 0.0f);
    sink = scaled[0];
    entries::ScaleVectorToLengthOf(scaled, source, zeros, random(3, 0.1, 1000.0));
    sink = scaled[0];
  });
  EXPECT_EQ(lengthsOfZero, 0);
  const auto productsWithAZeroAngle = modelCallsPerMillion([&](const auto& random) {
    sink = entries::SinTimesCos(0.0f, random(0, -1.5, 1.5));
    sink = entries::SinOfProductTimes(random(0, -1.5, 1.5), 0.0f, random(1, -1000.0, 1000.0));
  });
  EXPECT_EQ(productsWithAZeroAngle, 0);
  const auto powersOfPowersOfTwo = modelCallsPerMillion([&](const auto& random) {
    const double halves = std::floor(random(0, -20.0, 20.0));
    sink = entries::Pow(2.0, halves);
    sink = entries::Pow(4.0, halves / 2.0);
  });
  EXPECT_EQ(powersOfPowersOfTwo, 0);
  // Beyond the angles the reduction in doubles covers.
  const auto largeAngles = modelCallsPerMillion([&](const auto& random) {
    const float angle = std::ldexp(random(0, 1.0, 2.0), static_cast<int>(random(1, 30.0, 63.0)));
    sink = entries::Sinf(angle);
    sink = entries::Cosf(-angle);
    sink = entries::Tanf(angle);
    sink = entries::SinCosf(-angle).sine;
  });
  EXPECT_LE(largeAngles, 40);
}
