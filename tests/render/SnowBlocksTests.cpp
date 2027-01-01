// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (ren_WeatherSnowRate): which pixel of a block of 2x2 the lying snow works out, and
// when it is drawn in blocks (src/moho/render/SnowBlocks.h). The picture itself: FrameChainShaderTests.cpp,
// WeatherSnowBlocks.

#include <cstdint>
#include <limits>
#include <set>

#include <gtest/gtest.h>

#include "moho/render/SnowBlocks.h"

namespace
{
  using namespace moho::snowblocks;

  [[nodiscard]] std::uint32_t Number(
    const Place place
  )
  {
    return place.x + 2U * place.y;
  }
} // namespace

TEST(
  SnowBlocks,
  EachPixelHasItsTurnInFourFrames
)
{
  for (std::uint32_t from = 0U; from < 64U; from += 4U) {
    std::set<std::uint32_t> places;
    for (std::uint32_t frame = from; frame < from + 4U; ++frame) {
      places.insert(Number(PlaceOf(frame)));
    }
    EXPECT_EQ(places.size(), 4U) << from;
  }
}

TEST(
  SnowBlocks,
  EachPixelMeetsEachOffset
)
{
  std::set<std::uint32_t> met;
  for (std::uint32_t frame = 0U; frame < 4U * kOffsets; ++frame) {
    met.insert(Number(PlaceOf(frame)) * kOffsets + frame % kOffsets);
  }
  EXPECT_EQ(met.size(), 4U * kOffsets);
  EXPECT_LT(Number(PlaceOf(std::numeric_limits<std::uint32_t>::max())), 4U);
}

TEST(
  SnowBlocks,
  ThePlaceReachesTheShader
)
{
  EXPECT_EQ(Packed({0U, 0U}), 1.0f);
  EXPECT_EQ(Packed({1U, 0U}), 2.0f);
  EXPECT_EQ(Packed({0U, 1U}), 3.0f);
  EXPECT_EQ(Packed({1U, 1U}), 4.0f);
  EXPECT_EQ(FromMiddle(0U), -0.25f);
  EXPECT_EQ(FromMiddle(1U), 0.25f);
}

TEST(
  SnowBlocks,
  OnlyInPicturesOfTheViewsSizeWithALongMemory
)
{
  EXPECT_TRUE(Wanted(1, true, 0.9f));
  EXPECT_FALSE(Wanted(0, true, 0.9f));
  EXPECT_FALSE(Wanted(1, false, 0.9f)); // ren_RenderScale: the resolve weighs the samples its own way
  EXPECT_FALSE(Wanted(1, true, 0.0f));  // ren_TaaHistory: too short a memory shows the blocks
}
