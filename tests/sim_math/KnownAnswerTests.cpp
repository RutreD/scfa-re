// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_KnownMathAnswers): Atan2Plus, Atan2Difference, ScaledLnQuotient and fmod
// answer some operands by the rule of their instructions, without the instructions. These compare the answers with
// the x87 unit's, or with its software's where a build computes on that, and with the C library's remainder.
// SCFA_KNOWN_PART=<k>/<n> walks the k-th of n equal parts of all floats in each place that a rule reads, for n runs
// side by side; without it every 4,099th float is taken, and every 65,537th where the other side is the software.
#include "legacy/math/X87Math.h"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

  [[nodiscard]] std::uint64_t Mix(
    std::uint64_t value
  ) noexcept
  {
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
  }

  [[nodiscard]] std::uint64_t Bits(
    const double value
  ) noexcept
  {
    return std::bit_cast<std::uint64_t>(value);
  }

  [[nodiscard]] std::uint32_t Bits(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  /**
   * A call with the switch off, which is the instruction or its software, and on. False, with the operands told,
   * when they differ.
   */
  template <class Call>
  [[nodiscard]] bool SameWithAndWithout(
    const Call& call,
    const char* const name,
    const double a,
    const double b,
    const double c = 0.0,
    const double d = 0.0
  )
  {
    fa::gKnownMathAnswers = false;
    const auto unit = call();
    fa::gKnownMathAnswers = true;
    const auto known = call();
    if (Bits(unit) == Bits(known)) [[likely]] {
      return true;
    }
    ADD_FAILURE() << std::hexfloat << name << "(" << a << ", " << b << ", " << c << ", " << d << "): the unit gives "
                  << unit << " (0x" << std::hex << Bits(unit) << "), the rule " << std::hexfloat << known << " (0x"
                  << std::hex << Bits(known) << ")";
    return false;
  }

  [[nodiscard]] bool SamePlus(
    const float y,
    const float x,
    const float addend
  )
  {
    return SameWithAndWithout([&] {
      return fa::Atan2Plus(y, x, addend);
    }, "Atan2Plus", y, x, addend);
  }

  [[nodiscard]] bool SameDifference(
    const float firstY,
    const float firstX,
    const float secondY,
    const float secondX
  )
  {
    return SameWithAndWithout([&] {
      return fa::Atan2Difference(firstY, firstX, secondY, secondX);
    }, "Atan2Difference", firstY, firstX, secondY, secondX);
  }

  [[nodiscard]] bool SameLogarithm(
    const float numerator,
    const float denominator,
    const float scale
  )
  {
    return SameWithAndWithout([&] {
      return fa::ScaledLnQuotient(numerator, denominator, scale);
    }, "ScaledLnQuotient", numerator, denominator, scale);
  }

  [[nodiscard]] bool SameRemainder(
    const double x,
    const double y
  )
  {
    return SameWithAndWithout([&] {
      return fa::fmod(x, y);
    }, "fmod", x, y);
  }

  /**
   * The values where a rule begins or ends, with both signs.
   */
  [[nodiscard]] std::vector<float> Edges()
  {
    constexpr float kMagnitudes[] = {
      0.0f,
      0x1p-149f,
      0x1.fffffcp-127f,
      0x1p-126f,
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
      std::numeric_limits<float>::quiet_NaN(),
      std::numeric_limits<float>::signaling_NaN()
    };
    std::vector<float> values;
    for (const float magnitude : kMagnitudes) {
      values.push_back(magnitude);
      values.push_back(-magnitude);
    }
    return values;
  }
} // namespace

// On the x87 unit of this processor, whichever it is, a rule of the instruction holds for each; so it does in the
// unit's software.
TEST(
  KnownMathAnswers,
  AreTheUnits
)
{
  ASSERT_TRUE(fa::gKnownMathAnswers) << "sim_KnownMathAnswers is on by default";
  const ScopedSwitch restored(fa::gKnownMathAnswers, true);
  const ScopedSwitch unit(fa::gFmaMath.wanted, false); // the fast paths have the rules themselves
  const std::vector<float> edges = Edges();
  for (const float a : edges) {
    for (const float b : edges) {
      ASSERT_TRUE(SameRemainder(a, b));
      for (const float c : edges) {
        ASSERT_TRUE(SamePlus(a, b, c));
        ASSERT_TRUE(SameLogarithm(a, b, c));
        for (const float d : edges) {
          ASSERT_TRUE(SameDifference(a, b, c, d));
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
  for (unsigned i = 0; i < 200'000; ++i) {
    const float a = operand(i);
    const float b = operand(i >> 2);
    const float c = operand(i >> 4);
    const float d = operand(i >> 6);
    ASSERT_TRUE(SamePlus(a, b, c));
    ASSERT_TRUE(SamePlus(d * 0.0f, b, c)); // straight ahead or behind
    ASSERT_TRUE(SamePlus(d * 0.0f, b, c * 0.0f));
    ASSERT_TRUE(SameDifference(a, b, c, d));
    ASSERT_TRUE(SameDifference(a, b, d * 0.0f, c * 0.0f)); // no second direction
    ASSERT_TRUE(SameDifference(a, b, d * 0.0f, c));
    ASSERT_TRUE(SameDifference(d * 0.0f, c * 0.0f, b * 0.0f, a * 0.0f));
    ASSERT_TRUE(SameLogarithm(a, b, c));
    ASSERT_TRUE(SameLogarithm(a, a, c)); // the quotient is one
    ASSERT_TRUE(SameRemainder(a, b));
    ASSERT_TRUE(SameRemainder(a, std::bit_cast<double>(Mix(state))));
  }
  // Every float in each place that a rule reads.
#if SCFA_SOFT_X87
  std::uint64_t stride = 65537u; // the exact model answers what a rule leaves out, in a hundred times the time
#else
  std::uint64_t stride = 4099u;
#endif
  std::uint64_t first = 0u;
  std::uint64_t end = 0x100000000ull;
  if (const char* const env = std::getenv("SCFA_KNOWN_PART"); env != nullptr) {
    char* rest = nullptr;
    const std::uint64_t part = std::strtoul(env, &rest, 10);
    const std::uint64_t parts = *rest == '/' ? std::strtoul(rest + 1, nullptr, 10) : 0u;
    ASSERT_TRUE(part >= 1u && part <= parts) << env;
    first = end / parts * (part - 1u);
    end = part == parts ? end : end / parts * part;
    stride = 1u;
  }
  constexpr double kInfinity = std::numeric_limits<double>::infinity();
  for (std::uint64_t bits = first; bits < end; bits += stride) {
    const float v = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
    const bool same = SamePlus(0.0f, v, 0.0f) && SamePlus(0.0f, v, -0.0f) && SamePlus(-0.0f, v, 0.0f) &&
      SamePlus(-0.0f, v, -0.0f) && SamePlus(0.0f, 1.0f, v) && SamePlus(-0.0f, 1.0f, v) && SamePlus(0.0f, 0.0f, v) &&
      SamePlus(-0.0f, 0x1p-149f, v) && SameDifference(0.3f, 0.7f, 0.0f, v) && SameDifference(0.3f, 0.7f, -0.0f, v) &&
      SameDifference(v, 0.5f, -0.0f, 0.0f) && SameDifference(-0.0f, v, 0.0f, 1.0f) && SameLogarithm(v, v, 2.0f) &&
      SameLogarithm(v, v, -0.0f) && SameLogarithm(1.5f, 1.5f, v) && SameLogarithm(0x1p-140f, 0x1p-140f, v) &&
      SameRemainder(v, 6.283185307179586) && SameRemainder(v, kInfinity) && SameRemainder(1.0, v);
    ASSERT_TRUE(same) << "at float 0x" << std::hex << bits;
  }
}

/**
 * A remainder is exact, so it has one right answer, the C library's: a dividend below its divisor is that answer.
 */
TEST(
  KnownMathAnswers,
  ARemainderInRangeIsTheLibrarys
)
{
  const auto expectDividend = [](const double x, const double y) {
    const double remainder = fa::fmod(x, y);
    if (Bits(remainder) == Bits(x) && Bits(std::fmod(x, y)) == Bits(x)) [[likely]] {
      return true;
    }
    ADD_FAILURE() << std::hexfloat << "fmod(" << x << ", " << y << ") is " << remainder << ", the library's "
                  << std::fmod(x, y);
    return false;
  };
  constexpr double kInfinity = std::numeric_limits<double>::infinity();
  for (const bool fused : {false, true}) {
    const ScopedSwitch scoped(fa::gFmaMath.wanted, fused);
    for (const double x : {0x1p-1074, 0x1.fffffffffffffp-1023, 0x1p-1022, 1.0, 3.0, 0x1.fffffffffffffp1023}) {
      ASSERT_TRUE(expectDividend(x, kInfinity));
      ASSERT_TRUE(expectDividend(-x, kInfinity));
      ASSERT_TRUE(expectDividend(x, -kInfinity));
      if (x < 0x1p1023) {
        ASSERT_TRUE(expectDividend(x, std::nextafter(x, kInfinity)));
        ASSERT_TRUE(expectDividend(-x, std::nextafter(x, kInfinity)));
        ASSERT_TRUE(expectDividend(x, -2.0 * x));
      }
    }
    std::uint64_t state = 0x13198A2E03707344ull;
    for (unsigned i = 0; i < 1'000'000; ++i) {
      state = Mix(state + 0x9E3779B97F4A7C15ull);
      double x = std::bit_cast<double>(state);
      double y = std::bit_cast<double>(Mix(state));
      if (i % 4 == 1) { // an angle against a turn
        x = static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(state >> 32)));
        y = 6.283185307179586;
      } else if (i % 4 == 2) { // neighbours
        y = std::nextafter(x, (state & 1u) != 0u ? kInfinity : -kInfinity);
      }
      if (std::fabs(x) > std::fabs(y)) {
        std::swap(x, y);
      }
      if (std::fabs(x) < std::fabs(y) && x != 0.0) { // no NaN passes
        ASSERT_TRUE(expectDividend(x, y));
      }
    }
  }
}
