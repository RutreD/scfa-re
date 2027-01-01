// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: where the player's own place and size for a part of the interface puts a point,
// and how it finds the way back (moho/ui/UiPlacement.h).

#include <gtest/gtest.h>

#include "moho/ui/UiPlacement.h"

namespace
{
  using moho::UiPlacement;

  TEST(
    UiPlacement,
    HomeMovesNothing
  )
  {
    const UiPlacement home;
    EXPECT_TRUE(home.IsHome());
    EXPECT_FLOAT_EQ(home.ToScreen(12.0f, 34.0f).x, 12.0f);
    EXPECT_FLOAT_EQ(home.ToLayout(12.0f, 34.0f).y, 34.0f);
    EXPECT_FALSE((UiPlacement{1.0f, 0.0f, 1.0f}).IsHome());
    EXPECT_FALSE((UiPlacement{0.8f, 0.0f, 0.0f}).IsHome());
  }

  TEST(
    UiPlacement,
    APointOfTheScreenComesBackToItsLayout
  )
  {
    // a panel in the top right corner of 1920 x 1080 at 150 %, kept in its corner and then moved 20 down
    const UiPlacement panel{1.5f, 1920.0f * (1.0f - 1.5f), 20.0f};
    EXPECT_FLOAT_EQ(panel.ToScreen(1920.0f, 0.0f).x, 1920.0f);
    EXPECT_FLOAT_EQ(panel.ToScreen(1920.0f, 0.0f).y, 20.0f);
    EXPECT_FLOAT_EQ(panel.ToScreen(1720.0f, 100.0f).x, 1620.0f);
    for (const float x : {0.0f, 1.0f, 777.0f, 1920.0f}) {
      const auto screen = panel.ToScreen(x, x * 0.5f);
      EXPECT_NEAR(panel.ToLayout(screen.x, screen.y).x, x, 1e-3f);
      EXPECT_NEAR(panel.ToLayout(screen.x, screen.y).y, x * 0.5f, 1e-3f);
    }
  }

  TEST(
    UiPlacement,
    OneInsideAnotherGoesWithIt
  )
  {
    const UiPlacement inner{2.0f, 10.0f, -4.0f};
    const UiPlacement outer{0.5f, 100.0f, 50.0f};
    const UiPlacement both = inner.Under(outer);
    const auto step = inner.ToScreen(30.0f, 40.0f);
    const auto expected = outer.ToScreen(step.x, step.y);
    EXPECT_FLOAT_EQ(both.ToScreen(30.0f, 40.0f).x, expected.x);
    EXPECT_FLOAT_EQ(both.ToScreen(30.0f, 40.0f).y, expected.y);
    EXPECT_TRUE(UiPlacement{}.Under(UiPlacement{}).IsHome());
  }

  /**
   * A panel the player moved keeps its place when the interface is drawn larger: both are 30 units from the corner.
   */
  TEST(
    UiPlacement,
    TheInterfacesSizeComesAfterAPanelsOwnPlace
  )
  {
    const UiPlacement panel{0.8f, 30.0f, 10.0f};
    const UiPlacement onScreen = panel.Under(UiPlacement{1.5f, 0.0f, 0.0f});
    EXPECT_FLOAT_EQ(onScreen.ToScreen(0.0f, 0.0f).x, 45.0f);
    EXPECT_FLOAT_EQ(onScreen.ToScreen(0.0f, 0.0f).y, 15.0f);
    EXPECT_FLOAT_EQ(onScreen.ToScreen(100.0f, 0.0f).x, 45.0f + 120.0f);
    EXPECT_FLOAT_EQ(onScreen.ToLayout(165.0f, 15.0f).x, 100.0f);
  }
} // namespace
