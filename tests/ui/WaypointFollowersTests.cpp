// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Which engineers go along when the player drags the attack-move waypoint of their factory (issue #1434): the core
// alone, src/moho/ui/WaypointFollowers.{h,cpp}. This program links nothing else of the engine, so the core can't reach
// the session, a window or the simulation.

#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "moho/ui/WaypointFollowers.h"

namespace
{
  using moho::CmdId;
  using moho::WaypointFollowers;
  using Ids = std::vector<WaypointFollowers::UnitId>;

  constexpr CmdId kNone = WaypointFollowers::kNone;
  constexpr CmdId kWaypoint = 100;      // an attack-move that factories have
  constexpr CmdId kOtherWaypoint = 101; // another one
  constexpr CmdId kOrder = 200;         // anything else

  class WaypointFollowersTest : public testing::Test
  {
  protected:
    /**
     * The simulation reports a queue that ended with `before` and ends with `after` now.
     */
    bool Queue(
      const int engineer,
      const CmdId before,
      const CmdId after,
      const bool ordered = false
    )
    {
      return followers.OnQueueChanged(engineer, {before, after, ordered}, [this](const CmdId order) {
        ++asked;
        return order == kWaypoint || order == kOtherWaypoint;
      });
    }

    /**
     * A drag of `waypoint`: who is sent, by which order.
     */
    Ids Drag(
      const CmdId waypoint,
      const CmdId order
    )
    {
      const Ids sent = followers.TakeFollowers(waypoint);
      followers.OnSent(waypoint, order, sent);
      return sent;
    }

    void Order(
      const int engineer
    )
    {
      followers.OnOrdered(std::array{engineer});
    }

    WaypointFollowers followers;
    int asked = 0; // how often the queue was asked about an order
  };
} // namespace

TEST_F(
  WaypointFollowersTest,
  WhoFinishedAtTheWaypointFollowsIt
)
{
  EXPECT_TRUE(Queue(1, kWaypoint, kNone));
  EXPECT_EQ(Drag(kWaypoint, 300), Ids{1});
}

TEST_F(
  WaypointFollowersTest,
  WhoIsUnderWayIsLeftToTheSimulation
)
{
  EXPECT_FALSE(Queue(1, kNone, kWaypoint));
  EXPECT_FALSE(Queue(1, kWaypoint, kWaypoint));
  EXPECT_EQ(Drag(kWaypoint, 300), Ids{});
}

TEST_F(
  WaypointFollowersTest,
  AnyOtherOrderThatEndsLeavesNobodyWaiting
)
{
  EXPECT_FALSE(Queue(1, kOrder, kNone));
  EXPECT_FALSE(Queue(2, kNone, kNone));
  EXPECT_TRUE(followers.Empty());
  // Shift behind the waypoint: the engineer goes on, and what it ends with is not the factory's.
  EXPECT_FALSE(Queue(3, kWaypoint, kOrder));
  EXPECT_FALSE(Queue(3, kOrder, kNone));
  EXPECT_TRUE(followers.Empty());
}

TEST_F(
  WaypointFollowersTest,
  ASecondDragOnTheWayAndAThirdAfterTheArrival
)
{
  Queue(1, kWaypoint, kNone);
  ASSERT_EQ(Drag(kWaypoint, 300), Ids{1});
  Queue(1, kNone, 300, true); // the player's order is taken off the list one step after the queue has it
  EXPECT_EQ(Drag(kWaypoint, 301), Ids{1}) << "on the way";
  Queue(1, 300, 301, true);
  Queue(1, 301, kNone);
  EXPECT_EQ(Drag(kWaypoint, 302), Ids{1}) << "after the arrival";
  EXPECT_EQ(followers.Count(), 1u);
}

TEST_F(
  WaypointFollowersTest,
  ASecondDragBeforeTheFirstReachedTheEngineer
)
{
  Queue(1, kWaypoint, kNone);
  Drag(kWaypoint, 300);
  EXPECT_EQ(Drag(kWaypoint, 301), Ids{1});
  Queue(1, kNone, 300, true); // the first arrives while the second is on its way
  Queue(1, 300, 301, true);
  Queue(1, 301, kNone);
  EXPECT_EQ(Drag(kWaypoint, 302), Ids{1});
}

TEST_F(
  WaypointFollowersTest,
  AnOrderOfThePlayerEndsTheWaiting
)
{
  Queue(1, kWaypoint, kNone);
  Order(1); // a stop: nothing of it shows in the queue
  EXPECT_EQ(Drag(kWaypoint, 300), Ids{});

  Queue(2, kWaypoint, kNone);
  Drag(kWaypoint, 301);
  Order(2); // on the way
  Queue(2, 301, kNone, true);
  EXPECT_EQ(Drag(kWaypoint, 302), Ids{});
}

TEST_F(
  WaypointFollowersTest,
  AStopOnTheWayToTheWaypointIsNoArrival
)
{
  Order(1);
  EXPECT_FALSE(Queue(1, kWaypoint, kNone, true));
  EXPECT_EQ(Drag(kWaypoint, 300), Ids{});
}

TEST_F(
  WaypointFollowersTest,
  AnOrderFromSomebodyElseEndsTheWaiting
)
{
  Queue(1, kWaypoint, kNone);
  Queue(1, kNone, kOrder); // a script of the game, or another player of this army
  EXPECT_TRUE(followers.Empty());

  Queue(2, kWaypoint, kNone);
  Drag(kWaypoint, 300);
  Queue(2, kNone, 300);
  Queue(2, 300, kOrder); // behind the order of the drag
  EXPECT_TRUE(followers.Empty());
}

TEST_F(
  WaypointFollowersTest,
  AWaypointThatIsGoneTakesItsEngineersAlong
)
{
  Queue(1, kWaypoint, kNone);
  Queue(2, kOtherWaypoint, kNone);
  followers.OnOrderGone(kWaypoint); // deleted, or the last factory that had it was lost
  EXPECT_EQ(followers.Count(), 1u);
  // Its id goes to another order one day, and that may be a waypoint too.
  EXPECT_EQ(Drag(kWaypoint, 300), Ids{});
  EXPECT_EQ(Drag(kOtherWaypoint, 301), Ids{2});
}

TEST_F(
  WaypointFollowersTest,
  TheOrderOfADragThatIsGoneLeavesTheEngineerWaiting
)
{
  Queue(1, kWaypoint, kNone);
  Drag(kWaypoint, 300);
  Queue(1, 300, kNone);
  followers.OnOrderGone(300);
  EXPECT_EQ(followers.Count(), 1u);
  Queue(1, kNone, 300); // the same id, another order
  EXPECT_TRUE(followers.Empty());
}

TEST_F(
  WaypointFollowersTest,
  OnlyTheEngineersOfTheDraggedWaypointFollow
)
{
  Queue(1, kWaypoint, kNone);
  Queue(2, kOtherWaypoint, kNone);
  Queue(3, kWaypoint, kNone); // of another factory that has the same waypoint
  EXPECT_EQ(Drag(kWaypoint, 300), (Ids{1, 3}));
  EXPECT_EQ(Drag(kOtherWaypoint, 301), Ids{2});
  EXPECT_EQ(followers.Count(), 3u);
}

TEST_F(
  WaypointFollowersTest,
  WhoCannotBeSentIsForgotten
)
{
  Queue(1, kWaypoint, kNone);
  Queue(2, kWaypoint, kNone);
  ASSERT_EQ(followers.TakeFollowers(kWaypoint), (Ids{1, 2}));
  followers.OnSent(kWaypoint, 300, std::array{2}); // engineer 1 was lost
  EXPECT_EQ(Drag(kWaypoint, 301), Ids{2});
}

TEST_F(
  WaypointFollowersTest,
  WaitingAsksNothing
)
{
  for (int engineer = 0; engineer < 500; ++engineer) {
    EXPECT_TRUE(Queue(engineer, kWaypoint, kNone));
  }
  EXPECT_EQ(asked, 500);
  // What the other units of the game do meanwhile: no waypoint is looked up for an engineer that waits already, nor for
  // a queue that got an order.
  for (int engineer = 0; engineer < 500; ++engineer) {
    EXPECT_FALSE(Queue(1000 + engineer, kNone, kOrder));
  }
  EXPECT_EQ(asked, 500);
  EXPECT_EQ(Drag(kWaypoint, 300).size(), 500u);
  EXPECT_EQ(followers.Count(), 500u);
  EXPECT_EQ(asked, 500);
}
