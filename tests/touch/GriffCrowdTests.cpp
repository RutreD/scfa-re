// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Griff Enhanced's tap in a crowd (src/moho/ui/GriffCrowd.h): which unit a further tap takes.

#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/GriffCrowd.h"

namespace
{
  using moho::griff::crowd::Choice;
  using moho::griff::crowd::FurtherTapFor;
  using moho::griff::crowd::Unit;
  using moho::griff::place::Box;

  constexpr char kTank = 0;
  constexpr char kEngineer = 0;
  constexpr char kCommander = 0;

  /**
   * The nearest first: three tanks, an engineer and the commander under one fingertip.
   */
  const std::vector<Unit> kCrowd{{11, &kTank}, {12, &kTank}, {21, &kEngineer}, {13, &kTank}, {31, &kCommander}};
} // namespace

TEST(
  GriffCrowd,
  FurtherTapsTakeTheNearestOfEachKindInTurn
)
{
  Choice choice;
  // The first tap was FAF's click on the nearest, 11.
  EXPECT_EQ(choice.Next(kCrowd, 11), 21);
  EXPECT_EQ(choice.Next(kCrowd, 21), 31);
  // All three kinds had their turn: from the start.
  EXPECT_EQ(choice.Next(kCrowd, 31), 11);
  EXPECT_EQ(choice.Next(kCrowd, 11), 21);
}

TEST(
  GriffCrowd,
  UnitsThatMoveKeepTheTurn
)
{
  Choice choice;
  EXPECT_EQ(choice.Next(kCrowd, 11), 21);
  // Another order of nearness, and the tank that was selected first has left.
  EXPECT_EQ(choice.Next({{13, &kTank}, {31, &kCommander}, {21, &kEngineer}}, 21), 31);
}

TEST(
  GriffCrowd,
  OtherTapsStayFafs
)
{
  Choice choice;
  // Nothing selected, or several: the tap selects the nearest.
  EXPECT_EQ(choice.Next(kCrowd, std::nullopt), std::nullopt);
  // The unit selected is elsewhere, or is under the finger, but the tap is on another.
  EXPECT_EQ(choice.Next(kCrowd, 99), std::nullopt);
  EXPECT_EQ(choice.Next(kCrowd, 31), std::nullopt);
  // One kind alone, or one unit, and none at all.
  EXPECT_EQ(choice.Next({{11, &kTank}, {12, &kTank}}, 11), std::nullopt);
  EXPECT_EQ(choice.Next({{11, &kTank}}, 11), std::nullopt);
  EXPECT_EQ(choice.Next({}, 11), std::nullopt);
}

TEST(
  GriffCrowd,
  ASelectionMadeOtherwiseStartsAnew
)
{
  Choice choice;
  EXPECT_EQ(choice.Next(kCrowd, 11), 21);
  EXPECT_EQ(choice.Next(kCrowd, 21), 31);
  // A box took the tank since: the engineer's turn comes again, as after a first tap.
  EXPECT_EQ(choice.Next(kCrowd, 11), 21);
  // And after a tap that was FAF's, the commander, selected otherwise, is no turn of this crowd's.
  EXPECT_EQ(choice.Next(kCrowd, std::nullopt), std::nullopt);
  EXPECT_EQ(choice.Next(kCrowd, 21), std::nullopt);
}

TEST(
  GriffCrowd,
  TheHandleKeepsClearOfTheFurtherTap
)
{
  // The commander's middle lies 30 right of the finger and 40 below it.
  const std::vector<Unit> under{{11, &kTank, 2, 1}, {31, &kCommander, 30, 40}};
  const auto further = FurtherTapFor(under, 31);
  ASSERT_TRUE(further.has_value());
  EXPECT_EQ(further->unit, 31);
  // It stands at (500, 300) by now, so a finger there comes down at (470, 260): its box with 35 around that place.
  const Box kept = further->KeptClear(Box{490, 285, 510, 315}, 500, 300, 35);
  EXPECT_EQ(kept.left, 435);
  EXPECT_EQ(kept.top, 225);
  EXPECT_EQ(kept.right, 510);
  EXPECT_EQ(kept.bottom, 315);
  // No further tap where one kind stands alone, nor for a unit that is not under the finger.
  EXPECT_FALSE(FurtherTapFor({{11, &kTank, 2, 1}, {12, &kTank, 9, 0}}, 11).has_value());
  EXPECT_FALSE(FurtherTapFor(under, 99).has_value());
  EXPECT_FALSE(FurtherTapFor({}, 11).has_value());
}
