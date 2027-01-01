// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Where the performance panel stands once the player has moved it (src/moho/render/PerformancePlace.h).

#include "moho/render/PerformancePlace.h"

#include <limits>
#include <optional>

#include <gtest/gtest.h>

namespace
{
  using namespace moho::perfpanel;

  constexpr Size kScreen{1920.0f, 1080.0f};
  constexpr Size kSmall{260.0f, 80.0f};
  constexpr Size kLarge{520.0f, 400.0f};

  void ExpectCorner(
    const Corner corner,
    const float right,
    const float top
  )
  {
    EXPECT_FLOAT_EQ(corner.right, right);
    EXPECT_FLOAT_EQ(corner.top, top);
  }

  TEST(
    PerformancePlace,
    ThePanelFollowsTheMouseFromWhereItWasTaken
  )
  {
    Drag drag(1300.0f, 20.0f, {1490.0f, 8.0f});
    const std::optional<Place> place = drag.To(1000.0f, 520.0f, kSmall, kScreen);
    ASSERT_TRUE(place.has_value());
    EXPECT_TRUE(drag.Moved());
    ExpectCorner(CornerAt(*place, kSmall, kScreen), 1190.0f, 508.0f);
  }

  /**
   * A double click on the handle, and one that does nothing, must not pin the panel where it stands.
   */
  TEST(
    PerformancePlace,
    AClickAloneMovesNothing
  )
  {
    Drag drag(1300.0f, 20.0f, {1490.0f, 8.0f});
    EXPECT_FALSE(drag.To(1300.0f, 20.0f, kSmall, kScreen).has_value());
    EXPECT_FALSE(drag.Moved());

    // Once it has moved, the first pixel is a place like any other.
    EXPECT_TRUE(drag.To(1301.0f, 20.0f, kSmall, kScreen).has_value());
    const std::optional<Place> back = drag.To(1300.0f, 20.0f, kSmall, kScreen);
    ASSERT_TRUE(back.has_value());
    ExpectCorner(CornerAt(*back, kSmall, kScreen), 1490.0f, 8.0f);
  }

  TEST(
    PerformancePlace,
    ItStaysOnTheScreen
  )
  {
    Drag drag(1300.0f, 20.0f, {1490.0f, 8.0f});
    ExpectCorner(CornerAt(*drag.To(-500.0f, -500.0f, kSmall, kScreen), kSmall, kScreen), 260.0f, 0.0f);
    ExpectCorner(CornerAt(*drag.To(5000.0f, 5000.0f, kSmall, kScreen), kSmall, kScreen), 1920.0f, 1000.0f);
    // The mouse comes back from outside: the panel is under it again at once.
    ExpectCorner(CornerAt(*drag.To(1000.0f, 520.0f, kSmall, kScreen), kSmall, kScreen), 1190.0f, 508.0f);
  }

  /**
   * The large window opens where there is room for it, and folds back to where the small one was.
   */
  TEST(
    PerformancePlace,
    TheLargeWindowDoesNotMoveThePlaceOfTheSmallOne
  )
  {
    Drag drag(1300.0f, 20.0f, {1490.0f, 8.0f});
    const Place place = *drag.To(0.0f, 5000.0f, kSmall, kScreen);
    ExpectCorner(CornerAt(place, kSmall, kScreen), 260.0f, 1000.0f);
    ExpectCorner(CornerAt(place, kLarge, kScreen), 520.0f, 680.0f);
    ExpectCorner(CornerAt(place, kSmall, kScreen), 260.0f, 1000.0f);
  }

  TEST(
    PerformancePlace,
    ItHoldsInAnotherResolution
  )
  {
    const Place place{0.5f, 0.25f};
    ExpectCorner(CornerAt(place, kSmall, kScreen), 960.0f, 270.0f);
    ExpectCorner(CornerAt(place, kSmall, {3840.0f, 2160.0f}), 1920.0f, 540.0f);
    ExpectCorner(CornerAt({1.0f, 1.0f}, kSmall, {1280.0f, 720.0f}), 1280.0f, 640.0f);
  }

  TEST(
    PerformancePlace,
    OfAPanelLargerThanTheScreenTheKeysAreThere
  )
  {
    ExpectCorner(CornerAt({0.1f, 0.9f}, {900.0f, 700.0f}, {800.0f, 600.0f}), 800.0f, 0.0f);
  }

  TEST(
    PerformancePlace,
    ThePreferencesAreBelievedOnlyWithAShareOfTheScreen
  )
  {
    ASSERT_TRUE(PlaceFrom(0.0f, 1.0f).has_value());
    EXPECT_FLOAT_EQ(PlaceFrom(0.25f, 0.5f)->right, 0.25f);
    EXPECT_FLOAT_EQ(PlaceFrom(0.25f, 0.5f)->top, 0.5f);
    EXPECT_FALSE(PlaceFrom(-1.0f, -1.0f).has_value()) << "the preferences hold none";
    EXPECT_FALSE(PlaceFrom(0.5f, -1.0f).has_value());
    EXPECT_FALSE(PlaceFrom(1490.0f, 8.0f).has_value()) << "pixels";
    EXPECT_FALSE(PlaceFrom(std::numeric_limits<float>::quiet_NaN(), 0.5f).has_value());
    EXPECT_FALSE(PlaceFrom(0.5f, std::numeric_limits<float>::infinity()).has_value());
  }
} // namespace
