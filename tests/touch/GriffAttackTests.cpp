// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Griff Enhanced's route to the enemy (src/moho/ui/GriffAttack.h): which buildings it attacks, in which order, and
// which of its waypoints the units still walk.

#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/GriffAttack.h"

namespace
{
  using moho::griff::attack::End;
  using moho::griff::attack::kMostTargets;
  using moho::griff::attack::Place;
  using moho::griff::attack::Plan;
  using moho::griff::attack::PlanOf;
  using moho::griff::attack::Target;

  /**
   * Straight on from the group at 0, a waypoint every 10, to 100.
   */
  const std::vector<Place>
    kLine{{0, 0}, {10, 0}, {20, 0}, {30, 0}, {40, 0}, {50, 0}, {60, 0}, {70, 0}, {80, 0}, {90, 0}, {100, 0}};

  /**
   * Units that fire 18 far, a building the line meets within 3 of its middle.
   */
  [[nodiscard]] Target At(
    const int id,
    const float x,
    const float z
  )
  {
    return {.id = id, .at = {x, z}, .meets = 3, .range = 18};
  }

  [[nodiscard]] std::vector<int> Targets(
    const std::optional<Plan>& plan
  )
  {
    return plan.has_value() ? plan->targets : std::vector<int>{-1};
  }
} // namespace

TEST(
  GriffAttack,
  TheBuildingsOfTheLineAreAttackedInItsOrder
)
{
  const std::vector<Target> buildings{At(3, 95, 0), At(1, 60, 2), At(9, 70, 8), At(2, 75, -3)};
  const std::optional<Plan> plan = PlanOf(kLine, buildings, End::kGround, std::nullopt);
  // The one 8 beside the line is not on it.
  EXPECT_EQ(Targets(plan), (std::vector<int>{1, 2, 3}));
  // The first can be fired at from 42 on: the waypoints up to 40 are walked, none after.
  EXPECT_EQ(plan->walked, 4u);
  EXPECT_TRUE(plan->goesOn);
}

TEST(
  GriffAttack,
  AWallAtTheEndIsGround
)
{
  const Target wall = At(50, 100, 0);
  const std::optional<Plan> plan = PlanOf(kLine, {At(1, 70, 0)}, End::kWall, wall);
  EXPECT_EQ(Targets(plan), (std::vector<int>{1}));
  EXPECT_EQ(plan->walked, 5u);
  EXPECT_TRUE(plan->goesOn);

  // With nothing on the way an attack-move to it, from out of range.
  const std::optional<Plan> alone = PlanOf(kLine, {}, End::kWall, wall);
  EXPECT_EQ(Targets(alone), std::vector<int>{});
  EXPECT_EQ(alone->walked, 8u);
  EXPECT_TRUE(alone->goesOn);

  // Units that can't fire at a wall go there all the same.
  const std::optional<Plan> harmless = PlanOf(kLine, {}, End::kWall, std::nullopt);
  EXPECT_EQ(Targets(harmless), std::vector<int>{});
  EXPECT_EQ(harmless->walked, 9u);
}

TEST(
  GriffAttack,
  AnEnemyAtTheEndIsTheLastTarget
)
{
  // The building under the finger is also one the line meets: attacked once.
  const std::optional<Plan> plan = PlanOf(kLine, {At(7, 100, 0), At(1, 80, 1)}, End::kEnemy, At(7, 100, 0));
  EXPECT_EQ(Targets(plan), (std::vector<int>{1, 7}));
  EXPECT_EQ(plan->walked, 6u);
  EXPECT_FALSE(plan->goesOn);

  const std::optional<Plan> alone = PlanOf(kLine, {}, End::kEnemy, At(7, 100, 0));
  EXPECT_EQ(Targets(alone), std::vector<int>{7});
  EXPECT_EQ(alone->walked, 8u);
}

TEST(
  GriffAttack,
  ARouteThatPassesTheEnemyGoesAsDrawn
)
{
  // Out of a base and home: its end is out of range of the building it crossed.
  EXPECT_FALSE(PlanOf(kLine, {At(1, 20, 0)}, End::kGround, std::nullopt).has_value());
  // Nothing on the line, and nothing the units could fire at.
  EXPECT_FALSE(PlanOf(kLine, {At(1, 95, 9)}, End::kGround, std::nullopt).has_value());
  Target harmless = At(1, 95, 0);
  harmless.range = 0;
  EXPECT_FALSE(PlanOf(kLine, {harmless}, End::kGround, std::nullopt).has_value());
  EXPECT_FALSE(PlanOf({{0, 0}}, {At(1, 0, 0)}, End::kGround, std::nullopt).has_value());
}

TEST(
  GriffAttack,
  NoWaypointIsWalkedOnceTheFirstTargetIsMet
)
{
  // Around the first building and on to a second: the way between them is the attacks' own.
  const std::vector<Place> around{{0, 0}, {40, 0}, {80, 0}, {80, 80}, {0, 80}};
  const std::optional<Plan> plan = PlanOf(around, {At(1, 60, 0), At(2, 5, 80)}, End::kGround, std::nullopt);
  EXPECT_EQ(Targets(plan), (std::vector<int>{1, 2}));
  EXPECT_EQ(plan->walked, 1u);

  // The finger began among the enemy's buildings.
  const std::optional<Plan> inside = PlanOf(kLine, {At(1, 5, 0), At(2, 90, 0)}, End::kGround, std::nullopt);
  EXPECT_EQ(Targets(inside), (std::vector<int>{1, 2}));
  EXPECT_EQ(inside->walked, 0u);

  // A waypoint that comes near a later target ends the walk too.
  const std::vector<Place> past{{0, 0}, {-40, 0}, {0, 30}, {60, 60}, {60, 0}, {0, 20}};
  const std::optional<Plan> near = PlanOf(past, {At(1, 60, 30), At(2, 10, 16)}, End::kGround, std::nullopt);
  EXPECT_EQ(Targets(near), (std::vector<int>{1, 2}));
  EXPECT_EQ(near->walked, 1u);
}

TEST(
  GriffAttack,
  ALongLineThroughABaseHasItsMostTargets
)
{
  std::vector<Target> buildings;
  for (int id = 0; id < 50; ++id) {
    buildings.push_back(At(id, 50 + static_cast<float>(id), 0));
  }
  EXPECT_EQ(Targets(PlanOf(kLine, buildings, End::kGround, std::nullopt)).size(), kMostTargets);
  // The one under the finger is among them.
  const std::vector<int> withEnd = Targets(PlanOf(kLine, buildings, End::kEnemy, At(77, 100, 0)));
  EXPECT_EQ(withEnd.size(), kMostTargets);
  EXPECT_EQ(withEnd.back(), 77);
}
