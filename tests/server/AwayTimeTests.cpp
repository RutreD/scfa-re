// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The time a player may be away from a match (server/AwayTime.h): every absence takes from one total, until the player
// plays again, and a player who is on the way back when it runs out gets a minute more, once.

#include <cstdint>

#include <gtest/gtest.h>

#include "server/AwayTime.h"

namespace
{
  using scfa::server::CAwayTime;

  constexpr double kLimit = 300.0;

  constexpr std::uint64_t At(
    const double seconds
  )
  {
    return static_cast<std::uint64_t>(seconds * 1e6);
  }
} // namespace

TEST(
  AwayTime,
  TwoAbsencesAddUpAndTheSecondStartsWithTheRest
)
{
  CAwayTime away;
  EXPECT_EQ(away.LeftSeconds(kLimit, At(50)), 300.0);
  away.Lost(At(100));
  EXPECT_EQ(away.LeftSeconds(kLimit, At(160)), 240.0);
  away.Linked(); // receiving the game and loading it count too
  EXPECT_EQ(away.LeftSeconds(kLimit, At(180)), 220.0);
  away.Playing(At(200));
  EXPECT_FALSE(away.Away());
  EXPECT_EQ(away.LeftSeconds(kLimit, At(900)), 200.0) << "playing takes nothing and gives nothing back";
  away.Lost(At(1000));
  EXPECT_EQ(away.LeftSeconds(kLimit, At(1000)), 200.0);
  EXPECT_FALSE(away.RanOut(kLimit, At(1199), false));
  EXPECT_TRUE(away.RanOut(kLimit, At(1200), false));
}

TEST(
  AwayTime,
  ACrashOnTheWayBackGoesOnWithTheSameAbsence
)
{
  CAwayTime away;
  away.Lost(At(0));
  away.Linked();
  away.Lost(At(50));
  EXPECT_EQ(away.LeftSeconds(kLimit, At(60)), 240.0);
}

TEST(
  AwayTime,
  AMinuteMoreOnceForAPlayerOnTheWayBack
)
{
  CAwayTime away;
  away.Lost(At(0));
  away.Linked();
  EXPECT_FALSE(away.RanOut(kLimit, At(300), true));
  EXPECT_FALSE(away.RanOut(kLimit, At(359), true));
  EXPECT_TRUE(away.RanOut(kLimit, At(320), false)) << "its game no longer reports";
  away.Playing(At(350));
  EXPECT_FALSE(away.RanOut(kLimit, At(400), true)) << "in the match";
  // The next time nothing is left, also for one who is back at once.
  away.Lost(At(500));
  EXPECT_TRUE(away.RanOut(kLimit, At(500), false));
  away.Linked();
  EXPECT_TRUE(away.RanOut(kLimit, At(501), true));

  CAwayTime slow;
  slow.Lost(At(0));
  slow.Linked();
  EXPECT_FALSE(slow.RanOut(kLimit, At(300), true));
  EXPECT_TRUE(slow.RanOut(kLimit, At(360), true));
}
