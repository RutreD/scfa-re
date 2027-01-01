// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which views hold no water (src/moho/render/environment/LowGround.h): the rain on the water is skipped in them, so a
// wrong "none" would take the rain off a lake that is on screen.

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/environment/LowGround.h"

namespace
{
  constexpr std::int32_t kSide = 257; // samples of a 256 unit map
  constexpr float kWater = 20.0f;

  std::vector<std::uint16_t> LandWithPond(
    const std::int32_t pondX,
    const std::int32_t pondZ
  )
  {
    std::vector<std::uint16_t> samples(static_cast<std::size_t>(kSide) * kSide, 30U * 128U);
    if (pondX >= 0) {
      samples[static_cast<std::size_t>(pondZ) * kSide + static_cast<std::size_t>(pondX)] = 10U * 128U;
    }
    return samples;
  }

  /**
   * The corners of a view straight down that covers `half` units each way at the water from 100 units above it.
   */
  std::array<std::array<float, 3>, 4> Down(
    const float half
  )
  {
    const float s = half / 100.0f;
    return {{{-s, -1.0f, -s}, {s, -1.0f, -s}, {s, -1.0f, s}, {-s, -1.0f, s}}};
  }

  TEST(
    LowGround,
    UnknownGroundCountsAsWater
  )
  {
    const moho::LowGround ground;
    EXPECT_TRUE(ground.MayShowBelow(kWater, {128.0f, 120.0f, 128.0f}, Down(10.0f)));
  }

  TEST(
    LowGround,
    DryLandShowsNone
  )
  {
    moho::LowGround ground;
    const auto samples = LandWithPond(-1, -1);
    ground.Build(samples.data(), kSide, kSide);
    EXPECT_FALSE(ground.MayShowBelow(kWater, {128.0f, 120.0f, 128.0f}, Down(500.0f)));
    EXPECT_FALSE(ground.MayShowBelow(kWater, {-4000.0f, 120.0f, 9000.0f}, Down(10.0f))) << "off the map";
  }

  TEST(
    LowGround,
    APondCountsOnlyWhereTheViewReachesIt
  )
  {
    moho::LowGround ground;
    const auto samples = LandWithPond(200, 40);
    ground.Build(samples.data(), kSide, kSide);
    EXPECT_TRUE(ground.MayShowBelow(kWater, {200.0f, 120.0f, 40.0f}, Down(5.0f)));
    EXPECT_TRUE(ground.MayShowBelow(kWater, {128.0f, 120.0f, 128.0f}, Down(100.0f)));
    EXPECT_FALSE(ground.MayShowBelow(kWater, {40.0f, 120.0f, 200.0f}, Down(10.0f)));
    EXPECT_FALSE(ground.MayShowBelow(5.0f, {200.0f, 120.0f, 40.0f}, Down(5.0f))) << "the pond's bed is above it";
  }

  TEST(
    LowGround,
    EveryPondIsFoundFromAboveIt
  )
  {
    for (std::int32_t at = 0; at < kSide; at += 1) {
      moho::LowGround ground;
      const auto samples = LandWithPond(at, kSide - 1 - at);
      ground.Build(samples.data(), kSide, kSide);
      // Half a unit beside the lowest sample the ground is still under the water there.
      const auto x = static_cast<float>(at);
      const auto z = static_cast<float>(kSide - 1 - at);
      EXPECT_TRUE(ground.MayShowBelow(kWater, {x - 0.5f, 120.0f, z + 0.5f}, Down(0.1f))) << at;
      EXPECT_TRUE(ground.MayShowBelow(kWater, {x + 0.5f, 120.0f, z - 0.5f}, Down(0.1f))) << at;
    }
  }

  TEST(
    LowGround,
    AViewOfTheSkyOrFromUnderTheWaterCannotTell
  )
  {
    moho::LowGround ground;
    const auto samples = LandWithPond(-1, -1);
    ground.Build(samples.data(), kSide, kSide);
    auto corners = Down(10.0f);
    corners[1][1] = 0.0f;
    EXPECT_TRUE(ground.MayShowBelow(kWater, {128.0f, 120.0f, 128.0f}, corners));
    EXPECT_TRUE(ground.MayShowBelow(kWater, {128.0f, 15.0f, 128.0f}, Down(10.0f)));
  }
} // namespace
