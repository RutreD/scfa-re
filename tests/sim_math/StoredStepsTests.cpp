// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: fa::MultiplyStored, MultiplyAddStored and DotStored (legacy/math/X87Float.h)
// compute in float arithmetic where that gives the bits of the x87 stack, and step by step on fa::X87Float where it
// does not. These compare them with the steps on fa::X87Float alone, on 32-bit and 64-bit builds;
// X87Rounding.StoredProductsAndSumsRoundEachStepOnce compares them with exact arithmetic (tests/x87_soft).
#include "legacy/math/X87Float.h"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{
  using fa::X87Float;

  /**
   * `fstp dword` of a register's value.
   */
  [[nodiscard]] std::uint32_t Bits(
    const X87Float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(static_cast<float>(value));
  }

  [[nodiscard]] std::uint32_t Bits(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  /**
   * Lanes whose products and sums reach every edge: zeros, denormals, the smallest normal floats, pairs whose
   * product lies on either side of the smallest normal float, pairs whose product leaves the range, infinities and
   * NaNs.
   */
  [[nodiscard]] std::vector<float> Lanes()
  {
    constexpr float kMagnitudes[] = {
      0.0f,
      0x1p-149f,
      0x1.fffffcp-127f,
      0x1p-126f,
      0x1.000002p-126f,
      0x1.fffffep-64f,
      0x1p-63f,
      0x1.000002p-63f,
      0x1.6a09e6p-63f,
      0x1.fffffep-1f,
      1.0f,
      0x1.555556p0f,
      0x1.fffffep63f,
      0x1p64f,
      0x1.fffffep127f
    };
    std::vector<float> lanes;
    for (const float magnitude : kMagnitudes) {
      lanes.push_back(magnitude);
      lanes.push_back(-magnitude);
    }
    for (const std::uint32_t bits : {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7FC12345u, 0xFFA00001u}) {
      lanes.push_back(std::bit_cast<float>(bits));
    }
    return lanes;
  }

  [[nodiscard]] std::uint64_t Mix(
    std::uint64_t value
  ) noexcept
  {
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
  }

  struct LanePair
  {
    float a;
    float b;
  };

  /**
   * Two lanes of a product: any patterns, usual sizes, a zero, a lane of the edges, or a product within a few units
   * in the last place of the smallest normal float or of the largest float.
   */
  [[nodiscard]] LanePair RandomPair(
    std::uint64_t& state,
    const std::vector<float>& edges
  )
  {
    const auto next = [&state] {
      state = Mix(state + 0x9E3779B97F4A7C15ull);
      return state;
    };
    const auto lane = [&](const std::uint64_t kind) {
      const auto random = static_cast<std::uint32_t>(next() >> 32);
      switch (kind % 4) {
      case 0:
        return std::bit_cast<float>(random);
      case 1:
        return (static_cast<float>(random & 0xFFFFFFu) * 0x1p-23f - 1.0f) * 100.0f;
      case 2:
        return (random & 1u) != 0u ? 0.0f : -0.0f;
      default:
        return edges[random % edges.size()];
      }
    };
    const std::uint64_t kind = next() >> 40;
    if (kind % 8 < 6) {
      return {lane(kind >> 3), lane(kind >> 5)};
    }
    // a of any size that leaves b a normal float, b the float next to edge / a, a few units away.
    const bool small = kind % 8 == 6;
    const float edge = small ? 0x1p-126f : 0x1.fffffep127f;
    const int exponent = static_cast<int>((kind >> 3) % 100) + (small ? -110 : 10);
    const float a = std::ldexp(1.0f + static_cast<float>(next() >> 41) * 0x1p-23f, exponent);
    auto bits = std::bit_cast<std::uint32_t>(edge / a);
    bits += static_cast<std::uint32_t>((kind >> 12) % 5) - 2u;
    const float b = std::bit_cast<float>(bits);
    return {(kind >> 16) % 2 != 0 ? -a : a, (kind >> 17) % 2 != 0 ? -b : b};
  }
} // namespace

// The cases that float arithmetic alone gets wrong, by their bits: each needs the step on the register.
TEST(
  StoredSteps,
  TheEdgesHaveTheRegistersBits
)
{
  constexpr float kMost = 0x1.fffffep127f;
  // A product below the smallest normal float keeps 24 bits on the register: less the smallest normal float it is
  // -2^-150, which the store rounds to -0. A float product would have been that float itself, and the sum +0.
  EXPECT_EQ(Bits(fa::DotStored(0x1.fffffep-64f, -0x1p-63f, 0x1p-63f, 0x1p-63f)), 0x80000000u);
  EXPECT_EQ(Bits(fa::MultiplyAddStored(0x1.fffffep-64f, 0x1p-63f, -0x1p-126f)), 0x80000000u);
  EXPECT_EQ(Bits(fa::DotStored(0x1.fffffep-64f, -0x1p-63f, 0.0f, 0x1p-63f, 0x1p-63f, 1.0f)), 0x80000000u);
  // At it, and above it.
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1.fffffep-64f, 0x1p-63f)), 0x00800000u);
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1p-63f, 0x1p-63f)), 0x00800000u);
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1.000002p-63f, 0x1p-63f)), 0x00800001u);
  EXPECT_EQ(Bits(fa::DotStored(0x1.000002p-63f, 0x1p-63f, 0x1p-63f, -0x1p-63f)), 0x00000001u);
  // Denormal operands: a product in the normal range, and one that the store rounds to nothing.
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1p-149f, 0x1p100f)), Bits(0x1p-49f));
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1p-149f, 0.5f)), 0u);
  EXPECT_EQ(Bits(fa::MultiplyStored(-0x1.8p-148f, 0.5f)), 0x80000002u);
  EXPECT_EQ(Bits(fa::MultiplyAddStored(0x1p-149f, 1.0f, 0x1p-149f)), 2u);
  // Zeros of both signs.
  EXPECT_EQ(Bits(fa::MultiplyStored(-0.0f, 3.0f)), 0x80000000u);
  EXPECT_EQ(Bits(fa::MultiplyStored(-0.0f, -3.0f)), 0u);
  EXPECT_EQ(Bits(fa::MultiplyAddStored(-0.0f, 5.0f, -0.0f)), 0x80000000u);
  EXPECT_EQ(Bits(fa::MultiplyAddStored(-0.0f, 5.0f, 0.0f)), 0u);
  EXPECT_EQ(Bits(fa::DotStored(-0.0f, 0.0f, 1.0f, -1.0f)), 0x80000000u);
  EXPECT_EQ(Bits(fa::DotStored(-0.0f, 0.0f, 1.0f, 1.0f)), 0u);
  EXPECT_EQ(Bits(fa::DotStored(2.0f, -2.0f, 0.0f, 3.0f, 3.0f, -1.0f)), 0u); // a sum that cancels is +0
  // An inner sum past the float range comes back on the register, where floats have an infinity by then.
  EXPECT_EQ(Bits(fa::DotStored(kMost, kMost, kMost, 1.0f, 1.0f, -1.0f)), Bits(kMost));
  EXPECT_EQ(Bits(fa::DotStored(0x1p64f, kMost, 0x1p64f, -1.0f)), Bits(0x1p104f));
  EXPECT_EQ(Bits(fa::MultiplyAddStored(0x1p64f, 0x1p64f, -kMost)), Bits(0x1p104f));
  // What stays past it is an infinity in both.
  EXPECT_EQ(Bits(fa::MultiplyStored(0x1p64f, 0x1p64f)), 0x7F800000u);
  EXPECT_EQ(Bits(fa::MultiplyStored(-kMost, 0x1.000002p0f)), 0xFF800000u);
  EXPECT_EQ(Bits(fa::DotStored(kMost, kMost, 1.0f, 1.0f)), 0x7F800000u);
  // A NaN is the register's: its own for an invalid operation, the operand's otherwise.
  const float infinity = std::numeric_limits<float>::infinity();
  const float nan = std::bit_cast<float>(0x7FC12345u);
  EXPECT_EQ(Bits(fa::MultiplyStored(0.0f, infinity)), Bits(X87Float(0.0f) * infinity));
  EXPECT_EQ(Bits(fa::MultiplyStored(nan, 2.0f)), Bits(X87Float(nan) * 2.0f));
  EXPECT_EQ(Bits(fa::MultiplyAddStored(1.0f, infinity, -infinity)), Bits(X87Float(1.0f) * infinity + -infinity));
  EXPECT_EQ(Bits(fa::DotStored(nan, 1.0f, 1.0f, 1.0f)), Bits(X87Float(nan) * 1.0f + X87Float(1.0f) * 1.0f));
  EXPECT_NE(fa::MultiplyStored(0.0f, infinity), fa::MultiplyStored(0.0f, infinity));
}

/**
 * Each helper against the register's steps one by one, for every kind of lane.
 */
TEST(
  StoredSteps,
  AreTheRegisters
)
{
  const std::vector<float> lanes = Lanes();
  std::uint64_t wrong = 0;
  for (const float a : lanes) {
    for (const float b : lanes) {
      wrong += Bits(fa::MultiplyStored(a, b)) != Bits(X87Float(a) * b);
      for (const float c : lanes) {
        wrong += Bits(fa::MultiplyAddStored(a, b, c)) != Bits(X87Float(a) * b + c);
        for (const float d : lanes) {
          wrong += Bits(fa::DotStored(a, b, c, d)) != Bits(X87Float(a) * c + X87Float(b) * d);
        }
      }
    }
  }
  EXPECT_EQ(wrong, 0u) << "on the lanes of the edges";

  std::uint64_t state = 0x452821E638D01377ull;
  std::uint64_t finite = 0;
  std::uint64_t tiny = 0;
  for (int round = 0; round < 3'000'000 && wrong == 0; ++round) {
    const LanePair x = RandomPair(state, lanes);
    const LanePair y = RandomPair(state, lanes);
    const LanePair z = RandomPair(state, lanes);
    const float dot = fa::DotStored(x.a, y.a, z.a, x.b, y.b, z.b);
    wrong += Bits(dot) != Bits((X87Float(x.a) * x.b + X87Float(y.a) * y.b) + X87Float(z.a) * z.b);
    wrong += Bits(fa::DotStored(x.a, y.a, x.b, y.b)) != Bits(X87Float(x.a) * x.b + X87Float(y.a) * y.b);
    wrong += Bits(fa::MultiplyAddStored(x.a, x.b, y.a)) != Bits(X87Float(x.a) * x.b + y.a);
    wrong += Bits(fa::MultiplyAddStored(x.a, x.b, dot)) != Bits(X87Float(x.a) * x.b + dot);
    wrong += Bits(fa::MultiplyStored(x.a, x.b)) != Bits(X87Float(x.a) * x.b);
    finite += std::isfinite(dot) ? 1 : 0;
    tiny += dot != 0.0f && std::fabs(dot) < 0x1p-125f ? 1 : 0;
    if (wrong != 0) {
      ADD_FAILURE() << std::hexfloat << "(" << x.a << " * " << x.b << " + " << y.a << " * " << y.b << ") + " << z.a
                    << " * " << z.b;
    }
  }
  EXPECT_EQ(wrong, 0u) << "on random lanes";
  EXPECT_GT(finite, 500'000u) << "the lanes no longer give sums of every kind";
  EXPECT_GT(tiny, 10'000u) << "the lanes no longer give sums next to the smallest normal float";
}
