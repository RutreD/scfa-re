// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which orders sim_FixOrderChecks refuses for a place that isn't a number. An order
// refused by mistake would end a game's lockstep, so what a plain order looks like is tested as well.

#include <limits>

#include <gtest/gtest.h>

#include "moho/sim/OrderPlaces.h"

namespace
{
  constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
  constexpr float kInfinity = std::numeric_limits<float>::infinity();

  [[nodiscard]] moho::SSTICommandIssueData MoveTo(
    const float x,
    const float y,
    const float z
  )
  {
    moho::SSTICommandIssueData order(moho::EUnitCommandType::UNITCOMMAND_Move);
    order.mTarget.mType = moho::EAiTargetType::AITARGET_Ground;
    order.mTarget.mPos = moho::math::Vector3f(x, y, z);
    return order;
  }

  TEST(
    OrderPlaces,
    OrdersWithoutAPlaceOrWithARealOneAreKept
  )
  {
    EXPECT_TRUE(moho::OrderPlacesAreFinite(moho::SSTICommandIssueData(moho::EUnitCommandType::UNITCOMMAND_Stop)));
    EXPECT_TRUE(moho::OrderPlacesAreFinite(MoveTo(12.5f, 20.0f, 300.0f)));
    EXPECT_TRUE(moho::OrderPlacesAreFinite(MoveTo(-50.0f, 0.0f, 1.0e6f))); // off the map is the scripts' matter
  }

  TEST(
    OrderPlaces,
    APlaceThatIsNoNumberIsRefusedInEachCoordinate
  )
  {
    for (const float bad : {kNan, kInfinity, -kInfinity}) {
      EXPECT_FALSE(moho::OrderPlacesAreFinite(MoveTo(bad, 0.0f, 0.0f)));
      EXPECT_FALSE(moho::OrderPlacesAreFinite(MoveTo(0.0f, bad, 0.0f)));
      EXPECT_FALSE(moho::OrderPlacesAreFinite(MoveTo(0.0f, 0.0f, bad)));
    }
    moho::SSTICommandIssueData order = MoveTo(1.0f, 2.0f, 3.0f);
    order.mTarget2.mPos.z = kNan;
    EXPECT_FALSE(moho::OrderPlacesAreFinite(order));
  }

  /**
   * The facing and the scale mean something only in an order with a formation, so only there they count.
   */
  TEST(
    OrderPlaces,
    TheFacingCountsOnlyForAFormation
  )
  {
    moho::SSTICommandIssueData order = MoveTo(1.0f, 2.0f, 3.0f);
    order.mOri.x = kNan;
    order.unk4C = kNan;
    EXPECT_TRUE(moho::OrderPlacesAreFinite(order));
    order.unk38 = 0;
    EXPECT_FALSE(moho::OrderPlacesAreFinite(order));
    order.mOri.x = 0.0f;
    EXPECT_FALSE(moho::OrderPlacesAreFinite(order));
    order.unk4C = 1.0f;
    EXPECT_TRUE(moho::OrderPlacesAreFinite(order));
  }
} // namespace
