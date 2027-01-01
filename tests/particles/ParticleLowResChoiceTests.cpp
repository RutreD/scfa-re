// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the choice of the particle buckets that take the two-resolution path (ren_ParticleLowResAhead,
// src/moho/particles/ParticleLowResChoice.h).

#include <algorithm>
#include <cstdint>
#include <random>

#include <gtest/gtest.h>

#include "moho/particles/ParticleLowResChoice.h"

namespace
{
  using moho::LargeQuadStats;
  using moho::particlelowres::CanPay;
  using moho::particlelowres::Pays;
  using moho::particlelowres::Price;

  constexpr Price kPrice{150.0e6f, 14.0f, 3840.0f, 2160.0f}; // as shipped, at 4K

  /**
   * `count` quads that all lie on the same rectangle.
   */
  [[nodiscard]] LargeQuadStats Stack(
    const std::uint32_t count,
    const float left,
    const float top,
    const float width,
    const float height
  )
  {
    return {count, static_cast<float>(count) * width * height, left, top, left + width, top + height};
  }
} // namespace

TEST(
  ParticleLowResChoice,
  OnlyABigStackOfLargeQuadsPays
)
{
  EXPECT_FALSE(Pays({}, kPrice)) << "no large quad at all";
  EXPECT_FALSE(Pays(Stack(10U, 0.0f, 0.0f, 2000.0f, 2000.0f), kPrice)) << "40 million pixels";
  EXPECT_TRUE(Pays(Stack(40U, 0.0f, 0.0f, 2000.0f, 2000.0f), kPrice));
  // Quads spread over the whole view, which they cover 13 times.
  Price price = kPrice;
  price.pixels = 100.0e6f;
  const LargeQuadStats spread = Stack(13U, 0.0f, 0.0f, 3840.0f, 2160.0f);
  EXPECT_FALSE(Pays(spread, price));
  price.overdraw = 0.0f;
  EXPECT_TRUE(Pays(spread, price));
  // A path that is forced on takes every bucket with a large quad, and none without.
  const Price forced{0.0f, 0.0f, 3840.0f, 2160.0f};
  EXPECT_TRUE(Pays(Stack(1U, 0.0f, 0.0f, 400.0f, 400.0f), forced));
  EXPECT_FALSE(Pays({}, forced));
}

TEST(
  ParticleLowResChoice,
  TooFewParticlesAreKnownWithoutAnEstimate
)
{
  EXPECT_FALSE(CanPay(0U, kPrice));
  EXPECT_FALSE(CanPay(18U, kPrice)) << "18 views are 149 million pixels";
  EXPECT_TRUE(CanPay(19U, kPrice));
  EXPECT_TRUE(CanPay(1U, Price{0.0f, 0.0f, 3840.0f, 2160.0f})) << "a path that is forced on";
}

/**
 * What the short cut leaves out, the estimate would have left out too.
 */
TEST(
  ParticleLowResChoice,
  TheShortCutNeverLosesABucket
)
{
  std::mt19937 random(5U);
  std::uniform_real_distribution<float> part(0.0f, 1.0f);
  int paying = 0;
  for (int round = 0; round < 20000; ++round) {
    const Price price{200.0e6f * part(random), 20.0f * part(random), 3840.0f, 2160.0f};
    const auto particles = static_cast<std::uint32_t>(random() % 60U);
    LargeQuadStats stats;
    for (std::uint32_t quad = 0U; quad < particles; ++quad) {
      const float left = part(random) * 0.2f * price.width;
      const float top = part(random) * 0.2f * price.height;
      const float right = left + (0.5f + 0.5f * part(random)) * (price.width - left);
      const float bottom = top + (0.5f + 0.5f * part(random)) * (price.height - top);
      ++stats.count;
      stats.pixels += (right - left) * (bottom - top);
      stats.left = std::min(stats.left, left);
      stats.right = std::max(stats.right, right);
      stats.top = std::min(stats.top, top);
      stats.bottom = std::max(stats.bottom, bottom);
    }
    if (Pays(stats, price)) {
      ++paying;
      EXPECT_TRUE(CanPay(particles, price));
    }
  }
  EXPECT_GT(paying, 1000);
}
