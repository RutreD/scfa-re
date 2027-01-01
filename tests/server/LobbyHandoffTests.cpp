// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/LobbyHandoff.h"

#include <gtest/gtest.h>

#include "remote/net/RoomSignals.h"

// Added in our engine implementation: a lobby's server hands its players over to a game server (issue #854).

namespace
{
  using scfa::server::CLobbyHandoff;
  using EState = CLobbyHandoff::EState;

  const CLobbyHandoff::SPlace kPlace{"203.0.113.5:15010", "token"};

  TEST(
    LobbyHandoff,
    GivesEachPlayerTheirPlaceAndEndsOnceAllHaveLeft
  )
  {
    CLobbyHandoff handoff;
    EXPECT_EQ(handoff.State(), EState::Open);
    EXPECT_FALSE(handoff.Complete());
    ASSERT_TRUE(handoff.Hold({7, 9}, {7, 9, 11}, 100.0));
    EXPECT_EQ(handoff.State(), EState::Waiting);
    EXPECT_EQ(handoff.Number(), 1);

    EXPECT_EQ(handoff.Give(1, 7, kPlace), "");
    EXPECT_FALSE(handoff.Complete());
    EXPECT_EQ(handoff.Give(1, 9, {"203.0.113.5:15010", "other"}), "");
    ASSERT_TRUE(handoff.Complete());
    EXPECT_EQ(handoff.Players().at(7)->token, "token");
    EXPECT_EQ(handoff.Players().at(9)->token, "other");

    handoff.Sent(110.0);
    EXPECT_FALSE(handoff.Complete()); // sent once, not every turn of the loop
    EXPECT_FALSE(handoff.Done({7, 9, 11}, 110.0));
    EXPECT_FALSE(handoff.Done({9, 11}, 111.0));
    EXPECT_TRUE(handoff.Done({11}, 112.0)); // one who only watched the lobby doesn't keep it
    EXPECT_EQ(handoff.OffBecause({}, 112.0), "");
  }

  TEST(
    LobbyHandoff,
    EndsWhenAPlayerDoesNotLeave
  )
  {
    CLobbyHandoff handoff;
    ASSERT_TRUE(handoff.Hold({7}, {7, 9, 11}, 0.0));
    ASSERT_EQ(handoff.Give(1, 7, kPlace), "");
    handoff.Sent(50.0);
    EXPECT_FALSE(handoff.Done({7}, 50.0 + CLobbyHandoff::kLeaveSeconds));
    EXPECT_TRUE(handoff.Done({7}, 50.1 + CLobbyHandoff::kLeaveSeconds));
  }

  TEST(
    LobbyHandoff,
    HoldsOneLaunchAtATime
  )
  {
    CLobbyHandoff handoff;
    EXPECT_FALSE(handoff.Hold({}, {}, 0.0));
    ASSERT_TRUE(handoff.Hold({7}, {7, 9, 11}, 0.0));
    EXPECT_FALSE(handoff.Hold({9}, {7, 9, 11}, 1.0));
    EXPECT_TRUE(handoff.Players().contains(7));
    EXPECT_FALSE(handoff.Players().contains(9));
  }

  TEST(
    LobbyHandoff,
    TakesNoAnswerToAnEarlierLaunch
  )
  {
    CLobbyHandoff handoff;
    EXPECT_NE(handoff.Give(0, 7, kPlace), ""); // nothing was launched
    ASSERT_TRUE(handoff.Hold({7, 9}, {7, 9, 11}, 0.0));
    ASSERT_EQ(handoff.Give(1, 7, kPlace), "");
    handoff.Drop();
    EXPECT_EQ(handoff.State(), EState::Open);
    EXPECT_NE(handoff.NotWaiting(1), "");

    ASSERT_TRUE(handoff.Hold({7, 9}, {7, 9, 11}, 5.0));
    EXPECT_EQ(handoff.Number(), 2);
    EXPECT_NE(handoff.NotWaiting(1), "");
    EXPECT_EQ(handoff.NotWaiting(2), "");
    EXPECT_NE(handoff.Give(1, 7, kPlace), "");
    EXPECT_FALSE(handoff.Players().at(7).has_value()); // nor is the place of the first launch left
  }

  TEST(
    LobbyHandoff,
    RefusesAPlaceThatIsNotOne
  )
  {
    CLobbyHandoff handoff;
    ASSERT_TRUE(handoff.Hold({7}, {7, 9, 11}, 0.0));
    EXPECT_NE(handoff.Give(1, 8, kPlace), "");
    EXPECT_NE(handoff.Give(1, 7 + (std::int64_t{1} << 32), kPlace), "");
    EXPECT_NE(handoff.Give(1, 7, {"", "token"}), "");
    EXPECT_NE(handoff.Give(1, 7, {"203.0.113.5:15010", ""}), "");
    EXPECT_NE(
      handoff.Give(1, 7, {"203.0.113.5:15010", std::string(scfa::remote::net::kLobbySignalMaxName + 1u, 'a')}), ""
    ); // the message to the player would cut it
    EXPECT_FALSE(handoff.Complete());
  }

  TEST(
    LobbyHandoff,
    IsOffWhenAPlayerLeavesOrTheTimeIsUp
  )
  {
    CLobbyHandoff handoff;
    EXPECT_EQ(handoff.OffBecause({}, 1.0e9), ""); // nothing is held
    ASSERT_TRUE(handoff.Hold({7, 9}, {7, 9, 11}, 100.0));
    EXPECT_EQ(handoff.OffBecause({9, 7, 11}, 100.0 + CLobbyHandoff::kWaitSeconds), "");
    EXPECT_NE(handoff.OffBecause({9, 7}, 100.1 + CLobbyHandoff::kWaitSeconds), "");
    EXPECT_NE(handoff.OffBecause({7}, 100.0), "");
    // One who watched the lobby at the launch may go; one who comes would be left behind.
    EXPECT_EQ(handoff.OffBecause({7, 9}, 100.0), "");
    EXPECT_NE(handoff.OffBecause({7, 9, 13}, 100.0), "");
  }
} // namespace
