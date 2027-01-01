// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The heights the water keeps of the ground, to tell a unit from the bed (src/moho/terrain/water/BedHeights.h).
#include "moho/terrain/water/BedHeights.h"

#include <gtest/gtest.h>

#include <algorithm>

namespace
{
  using moho::water::BedHeights;

  struct Ground
  {
    std::int32_t width;
    std::int32_t height;
    std::vector<std::uint16_t> samples;

    Ground(
      const std::int32_t across,
      const std::int32_t down
    )
      : width(across)
      , height(down)
      , samples(static_cast<std::size_t>(across) * static_cast<std::size_t>(down))
    {
      // ridges and pits of up to 12 units from one sample to the next
      std::uint32_t seed = 7U;
      for (std::uint16_t& sample : samples) {
        seed = seed * 1664525U + 1013904223U;
        sample = static_cast<std::uint16_t>(2000U + (seed >> 16U) % 1536U);
      }
    }

    [[nodiscard]] std::uint16_t& At(
      const std::int32_t x,
      const std::int32_t z
    )
    {
      return samples[static_cast<std::size_t>(z) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
    }
  };

  /**
   * The kept height at a sample of the ground, as a texture read halfway between texels gives it.
   */
  float KeptAt(
    const BedHeights& bed,
    const std::int32_t x,
    const std::int32_t z
  )
  {
    const float u = static_cast<float>(x) / static_cast<float>(bed.Stride());
    const float v = static_cast<float>(z) / static_cast<float>(bed.Stride());
    const std::int32_t x0 = std::min(static_cast<std::int32_t>(u), bed.Across() - 1);
    const std::int32_t z0 = std::min(static_cast<std::int32_t>(v), bed.Down() - 1);
    const std::int32_t x1 = std::min(x0 + 1, bed.Across() - 1);
    const std::int32_t z1 = std::min(z0 + 1, bed.Down() - 1);
    const auto kept = [&](const std::int32_t column, const std::int32_t row) {
      return static_cast<float>(bed.Kept()[static_cast<std::size_t>(row * bed.Across() + column)]);
    };
    const float fx = u - static_cast<float>(x0);
    const float fz = v - static_cast<float>(z0);
    return (kept(x0, z0) * (1.0f - fx) + kept(x1, z0) * fx) * (1.0f - fz) +
      (kept(x0, z1) * (1.0f - fx) + kept(x1, z1) * fx) * fz;
  }

  int LookThrough(
    BedHeights& bed,
    const Ground& ground
  )
  {
    int changes = 0;
    for (int frame = 0; frame < 2 * (BedHeights::kMaxAcross / BedHeights::kRowsAFrame + 1); ++frame) {
      changes += bed.Look(ground.samples.data()) ? 1 : 0;
    }
    return changes;
  }
} // namespace

TEST(
  BedHeights,
  ASmallMapIsKeptAsItIs
)
{
  Ground ground(257, 129);
  BedHeights bed;
  bed.Take(ground.samples.data(), ground.width, ground.height);
  EXPECT_EQ(bed.Stride(), 1);
  EXPECT_EQ(bed.Kept(), ground.samples);
}

TEST(
  BedHeights,
  NoGroundOfALargeMapStandsOverIt
)
{
  for (const std::int32_t size : {2049, 4097}) {
    Ground ground(size, size);
    BedHeights bed;
    bed.Take(ground.samples.data(), ground.width, ground.height);
    EXPECT_LE(bed.Across(), BedHeights::kMaxAcross);
    EXPECT_EQ(bed.Stride(), (size + 1024) / 1025);
    int over = 0;
    for (std::int32_t z = 0; z < size; z += 3) {
      for (std::int32_t x = 0; x < size; ++x) {
        over += static_cast<float>(ground.At(x, z)) > KeptAt(bed, x, z) + 0.01f ? 1 : 0;
      }
    }
    EXPECT_EQ(over, 0) << size;
  }
}

TEST(
  BedHeights,
  GroundThatRisesOrSinksInAGameIsFound
)
{
  for (const std::int32_t size : {513, 2049}) {
    Ground ground(size, size);
    BedHeights bed;
    bed.Take(ground.samples.data(), ground.width, ground.height);
    EXPECT_FALSE(bed.Look(ground.samples.data()));

    for (const int step : {400, -400}) {
      for (std::int32_t z = 200; z < 215; ++z) {
        for (std::int32_t x = 301; x < 316; ++x) {
          ground.At(x, z) = static_cast<std::uint16_t>(ground.At(x, z) + step);
        }
      }
      EXPECT_FALSE(bed.IsAnotherMap(ground.samples.data(), size, size));
      bed.GroundChanged();
      EXPECT_EQ(LookThrough(bed, ground), 1);
      BedHeights fresh;
      fresh.Take(ground.samples.data(), size, size);
      EXPECT_EQ(bed.Kept(), fresh.Kept());
    }
    // a change of the ground that the kept heights don't show gives nothing to send
    bed.GroundChanged();
    EXPECT_EQ(LookThrough(bed, ground), 0);
  }
}

TEST(
  BedHeights,
  AChangeBehindTheLookIsFoundToo
)
{
  Ground ground(513, 513);
  BedHeights bed;
  bed.Take(ground.samples.data(), ground.width, ground.height);
  bed.GroundChanged();
  EXPECT_FALSE(bed.Look(ground.samples.data()));
  ground.At(5, 5) = 9000U; // in the rows it has been over
  bed.GroundChanged();
  EXPECT_EQ(LookThrough(bed, ground), 1);
  EXPECT_EQ(bed.Kept()[5U * 513U + 5U], 9000U);
}

TEST(
  BedHeights,
  AnotherMapIsTakenAtOnce
)
{
  Ground ground(513, 513);
  BedHeights bed;
  EXPECT_TRUE(bed.IsAnotherMap(ground.samples.data(), 513, 513));
  bed.Take(ground.samples.data(), ground.width, ground.height);
  EXPECT_FALSE(bed.IsAnotherMap(ground.samples.data(), 513, 513));
  EXPECT_TRUE(bed.IsAnotherMap(ground.samples.data(), 513, 257));
  for (std::uint16_t& sample : ground.samples) {
    sample = static_cast<std::uint16_t>(sample + 1000U);
  }
  EXPECT_TRUE(bed.IsAnotherMap(ground.samples.data(), 513, 513));
}
