// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which units keep their bars with `ui_LifebarOnlyDamaged` (moho/ui/UnitBars.h).

#include <gtest/gtest.h>

#include "moho/ui/UnitBars.h"

namespace
{
  using moho::UnitBarsTellSomething;

  constexpr float kNoShield = 0.0f;
  constexpr float kNoFuelTank = -1.0f;
  constexpr float kIdle = 0.0f;
  constexpr bool kNothingToBuild = false;

  TEST(
    UnitBars,
    AnUnharmedUnitHasNothingToTell
  )
  {
    EXPECT_FALSE(UnitBarsTellSomething(1.0f, kNoShield, kNoFuelTank, kIdle, kNothingToBuild));
    EXPECT_FALSE(UnitBarsTellSomething(1.0f, 1.0f, kNoFuelTank, kIdle, kNothingToBuild));
    // Aircraft: a full tank, and one in use.
    EXPECT_FALSE(UnitBarsTellSomething(1.0f, kNoShield, 1.0f, kIdle, kNothingToBuild));
    EXPECT_FALSE(UnitBarsTellSomething(1.0f, kNoShield, 0.2f, kIdle, kNothingToBuild));
  }

  TEST(
    UnitBars,
    DamageToTheUnitOrItsShieldShows
  )
  {
    EXPECT_TRUE(UnitBarsTellSomething(0.999f, kNoShield, kNoFuelTank, kIdle, kNothingToBuild));
    EXPECT_TRUE(UnitBarsTellSomething(0.0f, kNoShield, kNoFuelTank, kIdle, kNothingToBuild));
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, 0.999f, kNoFuelTank, kIdle, kNothingToBuild));
  }

  TEST(
    UnitBars,
    WorkAndLowFuelShowOnAnUnharmedUnit
  )
  {
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, kNoShield, kNoFuelTank, 0.01f, kNothingToBuild));
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, 1.0f, kNoFuelTank, 0.01f, kNothingToBuild));
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, kNoShield, 0.19f, kIdle, kNothingToBuild));
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, kNoShield, 0.0f, kIdle, kNothingToBuild));
  }

  /**
   * Between two units of its queue a factory's work stands at 0 for as long as the last one rolls out.
   */
  TEST(
    UnitBars,
    AFactoryKeepsItsBarsBetweenTheUnitsOfItsQueue
  )
  {
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, kNoShield, kNoFuelTank, 0.99f, true));
    EXPECT_TRUE(UnitBarsTellSomething(1.0f, kNoShield, kNoFuelTank, kIdle, true));
    EXPECT_FALSE(UnitBarsTellSomething(1.0f, kNoShield, kNoFuelTank, kIdle, kNothingToBuild));
  }
} // namespace
