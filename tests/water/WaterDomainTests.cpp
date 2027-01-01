// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The checks of the simulation per water of a map with water bodies that need no GPU: the shore fields per domain
// against a brute-force reference, the fetch of small lakes, the window centre on several levels. The checks that run
// the compute shader are in the water lab (tools/watersimlab.py domains, docs/graphics/WATER_SIMULATION.md). Pure C++,
// no engine objects.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include <gtest/gtest.h>

// The checks themselves are shared with the water lab (tools/watersimlab/domains_cpu.h), which also runs them next to
// the GPU checks; the code they run is the engine's (ShoreField.h, WaterDomains.h, WaterSourceGate.h), not a copy.
#include "../../tools/watersimlab/domains_cpu.h"

#include "../../src/moho/terrain/water/WaterDryTiles.h"

TEST(
  WaterDomains,
  CpuChecks
)
{
  domains::Check check;
  RunDomainsCpu(check);
  EXPECT_GT(check.ok, 0);
  EXPECT_EQ(check.failed, 0);
}

TEST(
  WaterDomains,
  CloseViewUsesTheDistanceToTheLake
)
{
  // At this angle the sea plane (25) is well behind the raised lake. Over the low lake it is above the eye.
  const auto ground = [](float, float) {
    return 0.f;
  };
  for (const float level : {40.f, 10.f}) {
    const auto lake = [level](float, float, float& water) {
      water = level;
      return true;
    };
    float x = 0.f, z = 0.f, distance = 0.f;
    ASSERT_TRUE(
      moho::water::WaterWindowCentre(
        100.f, level + 10.f, 80.f, 0.f, -0.25f, std::sqrt(0.9375f), 6000.f, 8.f, ground, lake, x, z, &distance
      )
    );
    EXPECT_NEAR(distance, 40.f, 0.001f);
    EXPECT_NEAR(x, 100.f, 0.001f);
    EXPECT_NEAR(z, 80.f + 40.f * std::sqrt(0.9375f), 0.001f);
  }
}

namespace
{
  /**
   * The window over a map of islands, a number a tile: 1 where a full step finds land all over, else one that no other
   * place and step has.
   */
  struct DryWindow
  {
    static constexpr int kSide = moho::water::WaterDryTiles::kSide;
    static constexpr int kWidth = 641;
    static constexpr int kHeight = 385;
    static constexpr float kLevel = 2000.4f;

    std::vector<std::uint16_t> heights = std::vector<std::uint16_t>(static_cast<std::size_t>(kWidth) * kHeight);
    std::vector<std::uint16_t> uploaded; // what the GPU has of them

    DryWindow()
    {
      for (int z = 0; z < kHeight; ++z) {
        for (int x = 0; x < kWidth; ++x) {
          const double hill = std::sin(x * 0.045) * std::cos(z * 0.06) + 0.4 * std::sin(x * 0.21 + z * 0.17);
          heights[static_cast<std::size_t>(z * kWidth + x)] = static_cast<std::uint16_t>(2100.0 + 900.0 * hill);
        }
      }
      uploaded = heights;
    }

    [[nodiscard]] static int At(
      const std::vector<std::uint16_t>& from,
      const int x,
      const int z
    )
    {
      return from[static_cast<std::size_t>(z) * kWidth + static_cast<std::size_t>(x)];
    }

    /**
     * As SimCS: the ground between the four samples around each cell against the level.
     */
    [[nodiscard]] bool LandAllOver(
      const int tileX,
      const int tileZ
    ) const
    {
      for (int cell = 0; cell < 64; ++cell) {
        const float x = (static_cast<float>(tileX * 8 + cell % 8) + 0.5f) * 0.5f;
        const float z = (static_cast<float>(tileZ * 8 + cell / 8) + 0.5f) * 0.5f;
        const auto sample = [&](const int i, const int j) {
          return static_cast<float>(At(
            uploaded,
            std::clamp(static_cast<int>(std::floor(x)) + i, 0, kWidth - 1),
            std::clamp(static_cast<int>(std::floor(z)) + j, 0, kHeight - 1)
          ));
        };
        const float u = x - std::floor(x);
        const float v = z - std::floor(z);
        const float north = sample(0, 0) + (sample(1, 0) - sample(0, 0)) * u;
        const float south = sample(0, 1) + (sample(1, 1) - sample(0, 1)) * u;
        if (north + (south - north) * v <= kLevel) {
          return false;
        }
      }
      return true;
    }
  };
} // namespace

// The wave simulation leaves tiles of land out (ren_WaterSimDryTiles): both of its buffers hold after every step what
// a whole step writes, while the camera wanders and the ground changes before the GPU gets the new heights.
TEST(
  WaterDryTiles,
  AStepWithoutTheLandLeavesTheSameWindow
)
{
  constexpr int kSide = DryWindow::kSide;
  DryWindow map;
  moho::water::WaterDryTiles tiles;
  std::vector<std::int64_t> state[2];
  state[0].assign(static_cast<std::size_t>(kSide) * kSide, 0);
  state[1] = state[0];
  std::mt19937 random(7U);
  std::vector<std::int64_t> picture(state[0].size(), -1); // made of a tile and the four beside it in the window
  int originX = -20;
  int originZ = -40;
  bool fresh = true;
  std::int64_t left = 0;
  std::int64_t skipped = 0;
  std::int64_t land = 0;
  for (int step = 0; step < 400; ++step) {
    if (step % 11 > 6) { // the camera moves for some steps, then rests
      originX += static_cast<int>(random() % 7U) - 3;
      originZ += static_cast<int>(random() % 5U) - 2;
    }
    if (step == 200) {
      originX += 300; // a jump
    }
    if (step % 23 == 9) { // a building levels its ground, some of it under water
      const int x = static_cast<int>(random() % 600U);
      const int z = static_cast<int>(random() % 350U);
      const auto to = static_cast<std::uint16_t>(random() % 2U == 0U ? 1500U : 2600U);
      for (int j = 0; j < 30; ++j) {
        std::fill_n(map.heights.begin() + (z + j) * DryWindow::kWidth + x, 40, to);
      }
      fresh = false;
    }
    if (step % 23 == 14) { // the GPU gets it some steps later
      map.uploaded = map.heights;
      fresh = true;
      tiles.Rebuild([&map](const int x, const int z) {
        return DryWindow::At(map.heights, x, z);
      }, DryWindow::kWidth, DryWindow::kHeight, DryWindow::kLevel);
    }
    const auto target = static_cast<std::uint32_t>(step & 1);
    const auto skip = tiles.Step([&map](const int x, const int z) {
      return DryWindow::At(map.heights, x, z);
    }, DryWindow::kWidth, DryWindow::kHeight, DryWindow::kLevel, originX, originZ, target, fresh);
    for (int at = 0; at < kSide * kSide; ++at) {
      const int column = at % kSide;
      const int row = at / kSide;
      const int x = originX + (((column - originX) % kSide) + kSide) % kSide;
      const int z = originZ + (((row - originZ) % kSide) + kSide) % kSide;
      const bool dry = map.LandAllOver(x, z);
      const std::int64_t whole = dry ? 1 : 2 + step;
      std::int64_t& held = state[target][static_cast<std::size_t>(at)];
      land += dry ? 1 : 0;
      if (((skip[static_cast<std::size_t>(at / 32)] >> (at % 32)) & 1U) != 0U) {
        ++skipped;
      } else {
        held = whole;
      }
      ASSERT_EQ(held, whole) << "step " << step << ", tile " << x << ", " << z;
    }
    if (step % 5 == 3) {
      continue; // two steps in one frame
    }
    if (step % 37 == 20) {
      tiles.ResetPicture();
      picture.assign(picture.size(), -1);
    }
    const auto leave = tiles.Picture(target);
    bool allLand = true;
    for (int at = 0; at < kSide * kSide; ++at) {
      const int column = at % kSide;
      const int row = at / kSide;
      const auto tile = [&state, target](const int x, const int z) {
        return state[target][static_cast<std::size_t>((z + kSide) % kSide * kSide + (x + kSide) % kSide)];
      };
      const std::int64_t around =
        tile(column - 1, row) + tile(column + 1, row) + tile(column, row - 1) + tile(column, row + 1);
      const std::int64_t whole = tile(column, row) == 1 && around == 4 ? 0 : 7 + tile(column, row) * 10 + around;
      allLand = allLand && tile(column, row) == 1;
      std::int64_t& shown = picture[static_cast<std::size_t>(at)];
      if (((leave[static_cast<std::size_t>(at / 32)] >> (at % 32)) & 1U) != 0U) {
        ++left;
      } else {
        shown = whole;
      }
      ASSERT_EQ(shown, whole) << "picture of step " << step << ", tile " << column << ", " << row;
    }
    ASSERT_EQ(tiles.AllLand(target), allLand) << step;
  }
  EXPECT_GT(left, skipped / 4);
  std::printf("%lld of %lld tiles of land left out\n", static_cast<long long>(skipped), static_cast<long long>(land));
  EXPECT_GT(skipped, land * 8 / 10);
}
