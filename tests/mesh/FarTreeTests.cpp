// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cstddef>
#include <vector>

#include <gtest/gtest.h>

#include "moho/mesh/FarTreeChoice.h"

namespace
{
  using moho::fartrees::IsTreeModel;
  using moho::fartrees::Turn;
  using moho::fartrees::WideEnough;

  /**
   * How many of 10,000 trees, a few steps apart as in a forest, are drawn when each is `pixels` wide.
   */
  [[nodiscard]] int Drawn(
    const float pixels
  )
  {
    int drawn = 0;
    for (int x = 0; x < 100; ++x) {
      for (int z = 0; z < 100; ++z) {
        const float turn = Turn(300.0f + static_cast<float>(x) * 1.75f, 512.0f + static_cast<float>(z) * 1.25f);
        drawn += WideEnough(pixels, turn, 1.0f) ? 1 : 0;
      }
    }
    return drawn;
  }
} // namespace

TEST(
  FarTrees,
  AForestThinsOutInsteadOfEndingAtOnce
)
{
  EXPECT_EQ(Drawn(3.0f), 10'000);
  EXPECT_NEAR(Drawn(2.5f), 7'500, 300);
  EXPECT_NEAR(Drawn(2.0f), 5'000, 300);
  EXPECT_NEAR(Drawn(1.5f), 2'500, 300);
  EXPECT_EQ(Drawn(0.99f), 0);
}

TEST(
  FarTrees,
  NoPartOfAForestGoesBeforeTheRest
)
{
  // Of each square of 10 by 10 trees, about half are left when half of all are.
  for (int square = 0; square < 100; ++square) {
    int drawn = 0;
    for (int tree = 0; tree < 100; ++tree) {
      const auto x = static_cast<float>((square % 10) * 10 + tree % 10);
      const auto z = static_cast<float>((square / 10) * 10 + tree / 10);
      drawn += WideEnough(2.0f, Turn(x * 2.0f, z * 2.0f), 1.0f) ? 1 : 0;
    }
    EXPECT_GE(drawn, 25) << "square " << square;
    EXPECT_LE(drawn, 75) << "square " << square;
  }
}

TEST(
  FarTrees,
  ATreeThatIsWiderNeverGoesFirst
)
{
  for (int step = 0; step < 1'000; ++step) {
    const float turn = Turn(static_cast<float>(step), 7.0f);
    ASSERT_GE(turn, 0.0f);
    ASSERT_LT(turn, 1.0f);
    bool drawn = false;
    for (float pixels = 0.5f; pixels < 4.0f; pixels += 0.125f) {
      const bool now = WideEnough(pixels, turn, 1.0f);
      ASSERT_TRUE(now || !drawn) << pixels << " pixels, turn " << turn;
      drawn = now;
    }
  }
}

TEST(
  FarTrees,
  NoTreeIsFartherThanTheBoxSays
)
{
  // As a camera that looks down askew measures distances, and one from the other side.
  for (const float side : {1.0f, -1.0f}) {
    const float x = 0.36f * side;
    const float y = -0.8f;
    const float z = 0.48f * side;
    moho::fartrees::Around around;
    float most = -1.0e9f;
    for (int tree = 0; tree < 500; ++tree) {
      const auto step = static_cast<float>(tree);
      const moho::fartrees::Place place{step * 2.0f, Turn(step, 1.0f) * 40.0f, Turn(step, 2.0f) * 900.0f, 1.0f, 0.0f};
      around.Take(place);
      most = std::max(most, place.x * x + place.y * y + place.z * z + 700.0f);
    }
    const float farthest = around.Farthest(x, y, z, 700.0f);
    EXPECT_GE(farthest, most);
    EXPECT_LE(farthest, most + 600.0f);
  }
  moho::fartrees::Around one;
  one.Take({10.0f, 20.0f, 30.0f, 1.0f, 0.0f});
  EXPECT_FLOAT_EQ(one.Farthest(1.0f, -1.0f, 1.0f, 5.0f), 25.0f);
}

TEST(
  FarTrees,
  ATreeIsKnownByItsFolder
)
{
  EXPECT_TRUE(IsTreeModel("/env/evergreen/props/trees/pine06_mesh"));
  EXPECT_TRUE(IsTreeModel("/env/Tropical/Props/Trees/Groups/Palm01_GroupA_mesh"));
  EXPECT_TRUE(IsTreeModel("/maps/some_map/env/custom/props/trees/oak_mesh")); // a map brings its own
  EXPECT_FALSE(IsTreeModel("/env/evergreen/props/rocks/rock01_mesh"));
  EXPECT_FALSE(IsTreeModel("/env/evergreen/props/trees"));
  EXPECT_FALSE(IsTreeModel("/units/uel0201/uel0201_mesh"));
  EXPECT_FALSE(IsTreeModel(""));
}
