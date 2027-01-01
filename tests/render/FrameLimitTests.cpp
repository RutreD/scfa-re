// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Options > Video > Frame rate limit on displays of many rates (moho/render/FrameLimitRule.h, issues #962 and #1186).

#include <cmath>
#include <limits>
#include <gtest/gtest.h>

#include "moho/render/FrameLimitRule.h"

namespace
{
  using namespace moho::framelimit;

  constexpr int kHalf = 10;
  constexpr int kThird = 11;
  constexpr float kClamp = 4.0f; // sc_FrameTimeClamp as the engine starts
  constexpr double kNotKnown = 0.0;

  float Shortest(
    const int level,
    const double displayHz,
    const bool vsync = false
  )
  {
    return ShortestFrameMs(LimitOf(level, displayHz), level == kUnlimited, vsync, displayHz, kClamp);
  }

  TEST(
    FrameLimit,
    PartsOfTheDisplaysRateFollowIt
  )
  {
    for (const double hz : {59.94, 60.0, 75.0, 100.0, 120.0, 144.0, 164.99, 240.0, 360.0}) {
      for (int part = 1; part <= 4; ++part) {
        const int level = kDisplayRate + part - 1;
        EXPECT_NEAR(LimitOf(level, hz), hz / part, 0.001) << hz;
        EXPECT_NEAR(Shortest(level, hz), 1000.0 * part / hz, 0.001) << hz;
      }
    }
  }

  TEST(
    FrameLimit,
    ALevelKeepsItsMeaning
  )
  {
    // Scripts and consoles hold the numbers.
    constexpr float kFps[] = {0.0f, 30.0f, 60.0f, 90.0f, 120.0f, 144.0f, 165.0f, 200.0f, 240.0f};
    for (int level = 0; level < 9; ++level) {
      EXPECT_FLOAT_EQ(LimitOf(level, 75.0), kFps[level]);
    }
    EXPECT_FLOAT_EQ(LimitOf(k100Fps, 75.0), 100.0f);
    for (const int unknown : {-100, -2, 14, 1000}) {
      EXPECT_FLOAT_EQ(LimitOf(unknown, 75.0), 0.0f);
      EXPECT_FLOAT_EQ(Shortest(unknown, 75.0), kClamp);
    }
  }

  TEST(
    FrameLimit,
    UnlimitedLiftsTheClampToo
  )
  {
    EXPECT_FLOAT_EQ(Shortest(kUnlimited, 165.0), 0.0f);
    EXPECT_FLOAT_EQ(Shortest(0, 165.0), kClamp);
    // A limit that was set from outside (the battle behind the launcher, a phone's battery saver) still counts.
    EXPECT_FLOAT_EQ(ShortestFrameMs(30.0f, true, false, 165.0, kClamp), 1000.0f / 30.0f);
  }

  TEST(
    FrameLimit,
    TheDisplaySetsThePaceWithVsync
  )
  {
    for (const double hz : {59.94, 144.0, 164.99, 240.0, 360.0}) {
      for (const int level : {kDisplayRate, kUnlimited, 0}) {
        const float shortest = Shortest(level, hz, true);
        EXPECT_LE(shortest, 1000.0 / hz * 0.76) << "the limit would fight with the display at " << hz;
        EXPECT_GT(shortest, 0.0f) << "a covered window would run without a pause";
      }
      EXPECT_NEAR(Shortest(kHalf, hz, true), 2000.0 / hz, 0.001) << "a part is below the display's rate and counts";
    }
    EXPECT_LE(Shortest(6, 164.99, true), kClamp) << "165 fps on a display that names 164.99";
    EXPECT_LE(Shortest(8, 60.0, true), kClamp) << "above the display's rate nothing is left to limit";
    EXPECT_NEAR(Shortest(2, 165.0, true), 1000.0 / 60.0, 0.001);
  }

  TEST(
    FrameLimit,
    ADisplayWithoutARateLeavesTheClamp
  )
  {
    for (const double hz : {kNotKnown, -1.0, std::numeric_limits<double>::quiet_NaN()}) {
      EXPECT_FLOAT_EQ(LimitOf(kDisplayRate, hz), 0.0f);
      EXPECT_FLOAT_EQ(Shortest(kDisplayRate, hz), kClamp);
      EXPECT_FLOAT_EQ(Shortest(kThird, hz, true), kClamp);
      EXPECT_FLOAT_EQ(Shortest(kUnlimited, hz, true), kClamp);
      EXPECT_FLOAT_EQ(Shortest(2, hz), 1000.0f / 60.0f);
      EXPECT_EQ(RateText(hz, 1), "");
    }
  }

  TEST(
    FrameLimit,
    TheListShowsTheNumber
  )
  {
    EXPECT_EQ(RateText(164.99, 1), " (165)");
    EXPECT_EQ(RateText(164.99, 2), " (82.5)");
    EXPECT_EQ(RateText(164.99, 3), " (55)");
    EXPECT_EQ(RateText(164.99, 4), " (41.25)");
    EXPECT_EQ(RateText(59.94, 2), " (30)");
    EXPECT_EQ(RateText(100.0, 3), " (33.33)");
  }
} // namespace
