// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Issue #795: the route a server-mode client guesses for its own unit when the player orders it (src/remote/client/
// PredictRoute.h): straight when nothing stands in the way, round a wall, to the nearest cell when the point is shut
// in, nothing when the unit is, and a footprint too wide for a gap goes round. The cells a structure takes (its
// occupy rects, or else its footprint) and what a taken cell leaves a mover.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "remote/client/PredictRoute.h"

namespace
{
  using scfa::remote::client::CellPassable;
  using scfa::remote::client::ERouteResult;
  using scfa::remote::client::PlanRoute;
  using scfa::remote::client::SRouteRequest;

  /**
   * A wall of blocked cells at x = 5 for z in [-10, 10]; every other cell is free.
   */
  [[nodiscard]] bool OpenButWall(
    const std::int32_t x,
    const std::int32_t z
  )
  {
    return !(x == 5 && z >= -10 && z <= 10);
  }

  /**
   * Whether the straight line from a to b keeps off the wall, sampled finely (a unit's centre, half a cell wide).
   */
  [[nodiscard]] bool MissesWall(
    const std::array<float, 2>& a,
    const std::array<float, 2>& b
  )
  {
    for (int step = 0; step <= 400; ++step) {
      const float t = static_cast<float>(step) / 400.0f;
      const float x = a[0] + (b[0] - a[0]) * t;
      const float z = a[1] + (b[1] - a[1]) * t;
      if (x > 5.0f && x < 6.0f && z > -10.0f && z < 11.0f) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] SRouteRequest From(
    const float fromX,
    const float fromZ,
    const float toX,
    const float toZ
  )
  {
    SRouteRequest request;
    request.fromX = fromX;
    request.fromZ = fromZ;
    request.toX = toX;
    request.toZ = toZ;
    return request;
  }
} // namespace

TEST(
  PredictRoute,
  NothingInTheWayIsStraight
)
{
  std::vector<std::array<float, 2>> corners{{1.0f, 1.0f}};
  EXPECT_EQ(PlanRoute(From(0.5f, 0.5f, 3.5f, 20.5f), OpenButWall, corners), ERouteResult::Straight);
  EXPECT_TRUE(corners.empty());
}

TEST(
  PredictRoute,
  GoesRoundAWall
)
{
  std::vector<std::array<float, 2>> corners;
  ASSERT_EQ(PlanRoute(From(0.5f, 0.5f, 10.5f, 0.5f), OpenButWall, corners), ERouteResult::Found);
  ASSERT_GE(corners.size(), 2u);
  EXPECT_LE(corners.size(), scfa::remote::client::kMostGuessedCorners);
  EXPECT_FLOAT_EQ(corners.back()[0], 10.5f); // the order's own point last
  EXPECT_FLOAT_EQ(corners.back()[1], 0.5f);
  std::array<float, 2> from{0.5f, 0.5f};
  for (const std::array<float, 2>& corner : corners) {
    EXPECT_TRUE(MissesWall(from, corner))
      << "(" << from[0] << ", " << from[1] << ") to (" << corner[0] << ", " << corner[1] << ")";
    from = corner;
  }
  // Round one end of the wall, not a long way about.
  float length = 0.0f;
  from = {0.5f, 0.5f};
  for (const std::array<float, 2>& corner : corners) {
    length += std::hypot(corner[0] - from[0], corner[1] - from[1]);
    from = corner;
  }
  EXPECT_LT(length, 30.0f);
}

TEST(
  PredictRoute,
  APointShutInGetsTheNearestCell
)
{
  // The point stands inside a closed ring of blocked cells, on ground 51 cells across (the search covers it all before
  // its budget runs out): the route ends at the ring's outside.
  const CellPassable ring = [](const std::int32_t x, const std::int32_t z) {
    const bool onRing = std::max(std::abs(x - 20), std::abs(z)) == 3;
    return !onRing && std::abs(x - 10) <= 25 && std::abs(z) <= 25;
  };
  std::vector<std::array<float, 2>> corners;
  ASSERT_EQ(PlanRoute(From(0.5f, 0.5f, 20.5f, 0.5f), ring, corners), ERouteResult::Nearest);
  ASSERT_FALSE(corners.empty());
  EXPECT_LT(std::abs(corners.back()[0] - 20.5f), 5.0f);
}

TEST(
  PredictRoute,
  AUnitShutInGetsNothing
)
{
  const CellPassable shut = [](const std::int32_t x, const std::int32_t z) {
    return x == 0 && z == 0; // only its own cell
  };
  std::vector<std::array<float, 2>> corners;
  EXPECT_EQ(PlanRoute(From(0.5f, 0.5f, 10.5f, 0.5f), shut, corners), ERouteResult::None);
  EXPECT_TRUE(corners.empty());
}

TEST(
  PredictRoute,
  AWideFootprintGoesRoundAGapANarrowOneTakes
)
{
  // A wall at x = 5 from z = -20 to 20 with a one-cell gap at z = 0. A footprint's cells are its origin's and the next
  // ones along, so a 2x2 one fits the gap only if both of its rows do: it can't, and goes round the wall's end.
  const auto wallFor = [](const std::int32_t size) {
    return CellPassable([size](const std::int32_t x, const std::int32_t z) {
      for (std::int32_t cz = z; cz < z + size; ++cz) {
        for (std::int32_t cx = x; cx < x + size; ++cx) {
          if (cx == 5 && cz >= -20 && cz <= 20 && cz != 0) {
            return false;
          }
        }
      }
      return true;
    });
  };
  std::vector<std::array<float, 2>> narrow;
  SRouteRequest one = From(0.5f, 0.5f, 10.5f, 0.5f);
  EXPECT_EQ(PlanRoute(one, wallFor(1), narrow), ERouteResult::Straight); // through the gap in a line

  std::vector<std::array<float, 2>> wide;
  SRouteRequest two = From(1.0f, 1.0f, 11.0f, 1.0f);
  two.sizeX = 2;
  two.sizeZ = 2;
  ASSERT_EQ(PlanRoute(two, wallFor(2), wide), ERouteResult::Found);
  bool roundTheEnd = false;
  for (const std::array<float, 2>& corner : wide) {
    roundTheEnd = roundTheEnd || std::abs(corner[1]) > 19.0f;
  }
  EXPECT_TRUE(roundTheEnd);
}

TEST(
  PredictRoute,
  ASearchThatRunsOutGoesOnForThePoint
)
{
  // A wall 600 cells long between the unit and a point 300 cells off: the search runs out before it gets round, and
  // the route ends at the order's point instead of stopping at the nearest cell it reached.
  const CellPassable longWall = [](const std::int32_t x, const std::int32_t z) {
    return !(x == 5 && z >= -300 && z <= 300);
  };
  std::vector<std::array<float, 2>> corners;
  ASSERT_EQ(PlanRoute(From(0.5f, 0.5f, 300.5f, 0.5f), longWall, corners), ERouteResult::Partial);
  ASSERT_FALSE(corners.empty());
  EXPECT_FLOAT_EQ(corners.back()[0], 300.5f);
  EXPECT_FLOAT_EQ(corners.back()[1], 0.5f);
}

TEST(
  PredictRoute,
  AStructureWithoutOccupyRectsTakesItsFootprint
)
{
  // The footprint's origin rounds to nearest, ties to even: a 3 x 3 at x 10.0 starts at 8.5, which rounds to 8.
  std::vector<scfa::remote::client::SCellRect> cells;
  scfa::remote::client::StructureCells(2, 2, {}, 10.0f, 10.0f, cells);
  ASSERT_EQ(cells.size(), 1u);
  EXPECT_EQ(cells[0].x0, 9);
  EXPECT_EQ(cells[0].z0, 9);
  EXPECT_EQ(cells[0].x1, 11);
  EXPECT_EQ(cells[0].z1, 11);
  scfa::remote::client::StructureCells(3, 3, {}, 10.0f, 11.0f, cells);
  ASSERT_EQ(cells.size(), 1u);
  EXPECT_EQ(cells[0].x0, 8);
  EXPECT_EQ(cells[0].z0, 10); // 9.5 rounds to 10
  EXPECT_EQ(cells[0].x1, 11);
  EXPECT_EQ(cells[0].z1, 13);
}

TEST(
  PredictRoute,
  AStructureWithOccupyRectsTakesOnlyThose
)
{
  // A 4 x 4 factory whose one rect leaves its south edge open (as an exit): only cells z 18 .. 19 are taken, not the
  // footprint's 18 .. 21, and a second rect adds its own cells.
  const std::vector<scfa::remote::client::SOccupyRect> rects{{0.0f, -1.0f, 2.0f, 1.0f}, {3.0f, 0.0f, 0.5f, 0.5f}};
  std::vector<scfa::remote::client::SCellRect> cells;
  scfa::remote::client::StructureCells(4, 4, rects, 20.0f, 20.0f, cells);
  ASSERT_EQ(cells.size(), 2u);
  EXPECT_EQ(cells[0].x0, 18);
  EXPECT_EQ(cells[0].z0, 18);
  EXPECT_EQ(cells[0].x1, 22);
  EXPECT_EQ(cells[0].z1, 20);
  EXPECT_EQ(cells[1].x0, 23); // 22.5 rounds half up
  EXPECT_EQ(cells[1].z0, 20);
  EXPECT_EQ(cells[1].x1, 24);
  EXPECT_EQ(cells[1].z1, 21);
}

TEST(
  PredictRoute,
  ATakenCellLeavesAMoverTheLayersStructuresDontHold
)
{
  using scfa::remote::client::CapsLeft;
  using scfa::remote::client::kTakenTerrain;
  using scfa::remote::client::kTakenWater;
  using scfa::remote::client::TakenLayers;
  constexpr std::uint8_t land = 0x1u;
  constexpr std::uint8_t sub = 0x4u;
  constexpr std::uint8_t water = 0x8u;
  EXPECT_EQ(TakenLayers(land), kTakenTerrain);
  EXPECT_EQ(TakenLayers(water), kTakenWater);
  EXPECT_EQ(TakenLayers(land | water), kTakenTerrain | kTakenWater);
  EXPECT_EQ(TakenLayers(0x10u), 0u); // an air cap takes no layer
  EXPECT_EQ(CapsLeft(land, kTakenTerrain, false), 0u);
  EXPECT_EQ(CapsLeft(land, kTakenTerrain, true), land);           // it ignores structures
  EXPECT_EQ(CapsLeft(land | water, kTakenTerrain, false), water); // a hover goes on over water
  EXPECT_EQ(CapsLeft(water, kTakenTerrain, false), water);
  EXPECT_EQ(CapsLeft(water, kTakenWater, true), 0u); // ignoring structures doesn't free the water surface
  EXPECT_EQ(CapsLeft(sub, kTakenTerrain, false), sub);
  EXPECT_EQ(CapsLeft(land, 0u, false), land);
}

TEST(
  PredictRoute,
  AWayPassesAStructureWithinTwoCellsOfTheUnit
)
{
  using scfa::remote::client::PassesStructures;
  using scfa::remote::client::SCellRect;
  // A 2 x 2 generator on the cells 20 .. 21 by 20 .. 21.
  const auto taken = [](const SCellRect& cells) {
    return cells.x0 < 22 && cells.x1 > 20 && cells.z0 < 22 && cells.z1 > 20;
  };
  EXPECT_TRUE(PassesStructures(1, 1, 18.5f, 5.5f, {{18.5f, 40.5f}}, taken));               // a cell between them
  EXPECT_FALSE(PassesStructures(1, 1, 16.5f, 5.5f, {{16.5f, 40.5f}}, taken));              // three
  EXPECT_TRUE(PassesStructures(5, 5, 16.5f, 5.5f, {{16.5f, 40.5f}}, taken));               // a unit five cells wide
  EXPECT_FALSE(PassesStructures(1, 1, 18.5f, 5.5f, {{18.5f, 10.5f}}, taken));              // it stops well short
  EXPECT_TRUE(PassesStructures(1, 1, 5.5f, 5.5f, {{5.5f, 21.5f}, {40.5f, 21.5f}}, taken)); // on the second leg
  EXPECT_FALSE(PassesStructures(1, 1, 20.5f, 20.5f, {}, taken));                           // it goes nowhere
}
