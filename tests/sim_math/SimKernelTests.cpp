// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_SseIntRounding): the SSE conversions against the x87 ones they replace,
// bit for bit, on every 251st float bit pattern and on edge values. SCFA_SSEINT_STRIDE=1 walks all 2^32 patterns,
// and SCFA_SSEINT_PART=<k>/<n> the k-th of n equal parts of them, for n runs side by side.
// And sim_FmaMath: the functions it turns give the same bits with it on and off, on an Intel processor.
// And sim_SseBoxRadius: four axes at once against one axis in each call of the x87 unit.

#include "legacy/math/X87Math.h"

#include <gtest/gtest.h>

#if SCFA_ARCH_X87 && SCFA_PLATFORM_WINDOWS
#include <intrin.h>
#elif SCFA_ARCH_X87
#include <cpuid.h>
#endif

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace
{
  struct ScopedSwitch
  {
    bool& mFlag;
    bool mSaved;
    ScopedSwitch(
      bool& flag,
      const bool value
    )
      : mFlag(flag)
      , mSaved(flag)
    {
      mFlag = value;
    }
    ~ScopedSwitch()
    {
      mFlag = mSaved;
    }
  };

  /**
   * Whether the x87 unit is Intel's: the reference of the simulation's math, which AMD's differs from in last bits.
   */
  [[nodiscard]] bool IsIntelProcessor()
  {
    char vendor[13] = {};
#if SCFA_ARCH_X87 && SCFA_PLATFORM_WINDOWS
    int regs[4] = {};
    __cpuid(regs, 0);
    std::memcpy(vendor, &regs[1], 4);
    std::memcpy(vendor + 4, &regs[3], 4);
    std::memcpy(vendor + 8, &regs[2], 4);
#elif SCFA_ARCH_X87
    unsigned regs[4] = {};
    (void)__get_cpuid(0, &regs[0], &regs[1], &regs[2], &regs[3]);
    std::memcpy(vendor, &regs[1], 4);
    std::memcpy(vendor + 4, &regs[3], 4);
    std::memcpy(vendor + 8, &regs[2], 4);
#endif
    return std::strcmp(vendor, "GenuineIntel") == 0;
  }

  /**
   * Every function that sim_FmaMath turns, at one float and with the operands the game gives the others.
   */
  struct MathResults
  {
    float floats[24];
    double doubles[8];
  };

  MathResults Compute(
    const float x,
    const bool fused
  )
  {
    const ScopedSwitch scoped(fa::gFmaMath.wanted, fused);
    const ScopedSwitch known(fa::gKnownMathAnswers, fused); // the unit by itself is the reference
    const fa::SineCosine both = fa::SinCosX87(x);
    const auto wide = static_cast<double>(x);
    float blend[4] = {};
    const float from[4] = {0.5f, 0.5f, -0.5f, 0.5f};
    const float to[4] = {0.1f, 0.7f, 0.7f, -0.1f};
    fa::SlerpSphericalBlend(blend, from, to, x, 0.25f, 0.75f);
    return {
      .floats =
        {fa::sinf(x),
         fa::cosf(x),
         both.sine,
         both.cosine,
         fa::tanf(x),
         fa::atanf(x),
         fa::atan2f(x, 0.37f),
         fa::atan2f(-2.5f, x),
         fa::acosf(x),
         fa::AsinfX87(x),
         fa::Atan2Difference(x, 1.0f, 2.0f, 3.0f),
         fa::Atan2Plus(x, 1.5f, 0.3f),
         fa::SinTimesCos(x, 0.4f),
         fa::CosTimesCos(x, x * 0.5f),
         fa::SinOfProductTimes(x, 0.5f, 2.0f),
         fa::IntrinsicExp(x),
         fa::IntrinsicLn(x),
         fa::IntrinsicLog10(x),
         fa::IntrinsicLnQuotient(x, 10.0),
         fa::ScaledLnQuotient(x, 3.0f, 2.0f),
         blend[0],
         blend[1],
         blend[2],
         blend[3]},
      .doubles = {
        fa::acos(wide),
        fa::asin(wide),
        fa::pow(wide, 2.0),
        fa::pow(wide, 0.5),
        fa::pow(2.0, wide),
        fa::pow(wide, wide),
        fa::fmod(wide, 3.7),
        fa::fmod(1000.3, wide)
      }
    };
  }

  struct IntResults
  {
    std::int32_t round;
    std::int32_t floor;
    std::int32_t ceil;
    std::int32_t truncated;
  };

  IntResults Convert(
    const float value,
    const bool sse
  )
  {
    const ScopedSwitch scoped(fa::gSseIntRounding, sse);
    return {fa::RoundToInt(value), fa::FloorToIntX87(value), fa::CeilToIntX87(value), fa::TruncateToInt(value)};
  }

  void ExpectSameConversion(
    const std::uint32_t bits
  )
  {
    const float value = std::bit_cast<float>(bits);
    const IntResults x87 = Convert(value, false);
    const IntResults sse = Convert(value, true);
    ASSERT_EQ(x87.round, sse.round) << "RoundToInt of 0x" << std::hex << bits;
    ASSERT_EQ(x87.floor, sse.floor) << "FloorToIntX87 of 0x" << std::hex << bits;
    ASSERT_EQ(x87.ceil, sse.ceil) << "CeilToIntX87 of 0x" << std::hex << bits;
    ASSERT_EQ(x87.truncated, sse.truncated) << "TruncateToInt of 0x" << std::hex << bits;
    // The cast, from integer arithmetic on the bits: no conversion instruction takes part.
    const std::uint32_t magnitude = bits & 0x7FFFFFFFu;
    const int exponent = static_cast<int>(magnitude >> 23) - 127;
    std::int64_t expected = std::numeric_limits<std::int32_t>::min();
    if (exponent < 0) {
      expected = 0;
    } else if (exponent < 31) {
      const std::int64_t mantissa = (magnitude & 0x7FFFFFu) | 0x800000u;
      const std::int64_t whole = exponent >= 23 ? mantissa << (exponent - 23) : mantissa >> (23 - exponent);
      expected = (bits >> 31) != 0u ? -whole : whole;
    }
    ASSERT_EQ(sse.truncated, expected) << "TruncateToInt of 0x" << std::hex << bits;
  }
} // namespace

TEST(
  SimKernels,
  SseIntRoundingMatchesX87
)
{
  const float edges[] = {
    0.0f,
    -0.0f,
    0.5f,
    -0.5f,
    1.5f,
    -1.5f,
    2.5f,
    -2.5f,
    0.49999997f,
    -0.49999997f,
    8388607.5f,
    -8388607.5f,
    16777216.0f,
    2147483520.0f,
    -2147483520.0f,
    2147483648.0f,
    -2147483648.0f,
    4294967296.0f,
    -4294967296.0f,
    std::numeric_limits<float>::infinity(),
    -std::numeric_limits<float>::infinity(),
    std::numeric_limits<float>::quiet_NaN(),
    -std::numeric_limits<float>::quiet_NaN(),
    std::numeric_limits<float>::denorm_min(),
    -std::numeric_limits<float>::denorm_min(),
    std::numeric_limits<float>::max(),
    -std::numeric_limits<float>::max()
  };
  for (const float edge : edges) {
    ExpectSameConversion(std::bit_cast<std::uint32_t>(edge));
  }
  std::uint64_t stride = 251u;
  if (const char* const env = std::getenv("SCFA_SSEINT_STRIDE"); env != nullptr && std::atoi(env) > 0) {
    stride = static_cast<std::uint64_t>(std::atoi(env));
  }
  std::uint64_t first = 0u;
  std::uint64_t end = 0x100000000ull;
  if (const char* const env = std::getenv("SCFA_SSEINT_PART"); env != nullptr) {
    char* rest = nullptr;
    const std::uint64_t part = std::strtoul(env, &rest, 10);
    const std::uint64_t parts = *rest == '/' ? std::strtoul(rest + 1, nullptr, 10) : 0u;
    ASSERT_TRUE(part >= 1u && part <= parts) << env;
    first = end / parts * (part - 1u);
    end = part == parts ? end : end / parts * part;
  }
  for (std::uint64_t bits = first; bits < end; bits += stride) {
    ExpectSameConversion(static_cast<std::uint32_t>(bits));
  }
}

/**
 * sim_FmaMath: the fast paths give an Intel x87 unit's bits, so on an Intel processor the switch changes no result of
 * the functions it turns. Every case of every routine: scfa_x87_fma_check. On another processor the unit itself rounds
 * some last bits in another way, and scfa_x87_fma_tests compares the fast paths with the model there.
 */
TEST(
  SimKernels,
  FmaMathMatchesAnIntelX87Unit
)
{
  if (!fa::gFmaMath.usable) {
    GTEST_SKIP() << "this build has no fast paths, or this processor no fused multiply-add";
  }
  if (!IsIntelProcessor()) {
    GTEST_SKIP() << "the x87 unit of this processor is not the reference";
  }
  ASSERT_TRUE(fa::gFmaMath.wanted) << "sim_FmaMath is on by default";
  for (std::uint64_t bits = 0u; bits <= 0xFFFFFFFFull; bits += 4099u) {
    const float value = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
    const MathResults unit = Compute(value, false);
    const MathResults fused = Compute(value, true);
    for (std::size_t i = 0; i < std::size(unit.floats); ++i) {
      ASSERT_EQ(std::bit_cast<std::uint32_t>(unit.floats[i]), std::bit_cast<std::uint32_t>(fused.floats[i]))
        << "float function " << i << " of 0x" << std::hex << bits;
    }
    for (std::size_t i = 0; i < std::size(unit.doubles); ++i) {
      ASSERT_EQ(std::bit_cast<std::uint64_t>(unit.doubles[i]), std::bit_cast<std::uint64_t>(fused.doubles[i]))
        << "double function " << i << " of 0x" << std::hex << bits;
    }
  }
  // Four of them decide what a game sends most before their kernels: a zero ahead, a vector without a direction,
  // equal operands, an angle in range. Every combination of the values where such a rule changes, with the unit.
  constexpr float kMagnitudes[] = {
    0.0f,
    0x1p-149f,
    0x1p-126f,
    0x1p-60f,
    0.5f,
    1.0f,
    0x1.921fb6p+0f,
    0x1.921fb6p+1f,
    6.0f,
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
  const auto bitsOf = [](const float value) noexcept {
    return std::bit_cast<std::uint32_t>(value);
  };
  const auto both = [](const auto& call) {
    const ScopedSwitch off(fa::gFmaMath.wanted, false);
    const ScopedSwitch pure(fa::gKnownMathAnswers, false); // the unit by itself is the reference
    const auto unit = call();
    fa::gFmaMath.wanted = true;
    fa::gKnownMathAnswers = true;
    return std::pair{unit, call()};
  };
  for (const float a : values) {
    for (const float b : values) {
      const auto remainder = both([&] {
        return fa::fmod(a, b);
      });
      ASSERT_EQ(std::bit_cast<std::uint64_t>(remainder.first), std::bit_cast<std::uint64_t>(remainder.second))
        << std::hexfloat << "fmod " << a << ", " << b;
      for (const float c : values) {
        const auto plus = both([&] {
          return fa::Atan2Plus(a, b, c);
        });
        ASSERT_EQ(bitsOf(plus.first), bitsOf(plus.second))
          << std::hexfloat << "Atan2Plus " << a << ", " << b << ", " << c;
        const auto logarithm = both([&] {
          return fa::ScaledLnQuotient(a, b, c);
        });
        ASSERT_EQ(bitsOf(logarithm.first), bitsOf(logarithm.second))
          << std::hexfloat << "ScaledLnQuotient " << a << ", " << b << ", " << c;
        for (const float d : values) {
          const auto difference = both([&] {
            return fa::Atan2Difference(a, b, c, d);
          });
          ASSERT_EQ(bitsOf(difference.first), bitsOf(difference.second))
            << std::hexfloat << "Atan2Difference " << a << ", " << b << ", " << c << ", " << d;
        }
      }
    }
  }
}

#if SCFA_X87_KERNELS // sim_SseBoxRadius
namespace
{
  /**
   * A float of the given kind from the next random bits: usual sizes, the ends of the range, and what is no number.
   */
  [[nodiscard]] float BoxOperand(
    std::uint64_t& state,
    const unsigned kind
  ) noexcept
  {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    const auto bits = static_cast<std::uint32_t>(state >> 32);
    const float unit = static_cast<float>(bits & 0xFFFFFFu) * 0x1p-23f - 1.0f; // [-1, 1)
    switch (kind) {
    case 0:
      return unit;
    case 1:
      return unit * 64.0f;
    case 2:
      return std::bit_cast<float>(bits); // any pattern: NaNs, infinities, denormals
    case 3:
      return unit * 0x1p-70f;
    case 4:
      return unit * 0x1p-120f;
    case 5:
      return unit * 0x1p100f;
    case 6:
      return (bits & 1u) != 0u ? 0.0f : -0.0f;
    default:
      return std::bit_cast<float>((bits & 0x807FFFFFu) | ((bits >> 8 & 1u) != 0u ? 0x00800000u : 0u));
    }
  }
} // namespace

TEST(
  SimKernels,
  SseBoxRadiusMatchesX87
)
{
  ASSERT_TRUE(fa::gSseBoxRadius) << "sim_SseBoxRadius is on by default";
  std::uint64_t state = 0x9E3779B97F4A7C15ull;
  std::uint64_t unusual = 0u;
  for (int i = 0; i < 1'000'000; ++i) {
    // Three boxes of four are of usual size throughout. The fourth has a kind of its own for each of its lanes:
    // any of them, or in every second such box the small ones alone, whose products leave the float range unseen.
    const bool mixed = i % 4 == 3;
    const bool smallAlone = i % 8 == 7;
    const auto kind = [&]() noexcept {
      if (!mixed) {
        return static_cast<unsigned>(i % 2);
      }
      state = state * 6364136223846793005ull + 1442695040888963407ull;
      constexpr unsigned kSmall[8] = {0u, 3u, 4u, 6u, 7u, 3u, 4u, 0u};
      const auto any = static_cast<unsigned>(state >> 61);
      return smallAlone ? kSmall[any] : any;
    };
    float box[15];
    for (float& lane : box) {
      lane = BoxOperand(state, kind());
    }
    float axes[3][4];
    for (auto& component : axes) {
      for (float& lane : component) {
        lane = BoxOperand(state, kind());
      }
    }
    const fa::AxisLanes x = {axes[0][0], axes[0][1], axes[0][2], axes[0][3]};
    const fa::AxisLanes y = {axes[1][0], axes[1][1], axes[1][2], axes[1][3]};
    const fa::AxisLanes z = {axes[2][0], axes[2][1], axes[2][2], axes[2][3]};
    fa::AxisLanes unit;
    {
      const ScopedSwitch off(fa::gSseBoxRadius, false);
      unit = fa::BoxRadiiOnAxesX87(box, x, y, z);
    }
    const fa::AxisLanes sse = fa::BoxRadiiOnAxesX87(box, x, y, z);
    for (int lane = 0; lane < 4; ++lane) {
      const float unitLane = unit[lane];
      const float sseLane = sse[lane];
      ASSERT_EQ(std::bit_cast<std::uint32_t>(unitLane), std::bit_cast<std::uint32_t>(sseLane))
        << "box " << i << " lane " << lane;
      unusual += !(std::fabs(unitLane) >= 0x1p-100f && std::fabs(unitLane) <= 0x1p100f) ? 1u : 0u;
    }
  }
  // The walk reaches zeros, denormal results, infinities and NaNs, not the usual sizes alone.
  EXPECT_GT(unusual, 100'000u);
}
#endif
