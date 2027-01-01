// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// How the map environment comes to a new wish (src/moho/render/environment/Glide.h): without a jump or a corner, in
// the time given, and without holding back what moves by itself.

#include <algorithm>
#include <cmath>

#include <gtest/gtest.h>

#include "moho/render/environment/Glide.h"

namespace
{
  using moho::environment::Glide;
  using moho::environment::HourTravel;

  constexpr float kFrame = 1.0f / 60.0f;

  TEST(
    Glide,
    TheFirstWishCountsAtOnceAndZeroSecondsDoes
  )
  {
    Glide glide;
    EXPECT_EQ(glide.To(3.0f, kFrame, 25.0f), 3.0f);
    EXPECT_EQ(glide.To(3.0f, kFrame, 25.0f), 3.0f);
    EXPECT_EQ(glide.To(1.0f, kFrame, 0.0f), 1.0f);
    EXPECT_EQ(glide.To(1.0f, kFrame, 25.0f), 1.0f);
  }

  TEST(
    Glide,
    ComesToANewWishInTheTimeGiven
  )
  {
    Glide glide;
    (void)glide.To(1.0f, kFrame, 25.0f);
    float last = 1.0f;
    float steepest = 0.0f;
    for (int frame = 0; frame < 25 * 60; ++frame) {
      const float now = glide.To(4.0f, kFrame, 25.0f);
      EXPECT_GE(now, last); // never back and never past it
      steepest = std::max(steepest, now - last);
      if (frame == 0) {
        EXPECT_LT(now - last, 0.001f); // a slow start
      }
      last = now;
    }
    EXPECT_LT(steepest, 3.0f * 2.5f / 25.0f * kFrame);
    EXPECT_NEAR(last, 4.0f, 0.032f);
    for (int frame = 0; frame < 25 * 60; ++frame) {
      last = glide.To(4.0f, kFrame, 25.0f);
    }
    EXPECT_EQ(last, 4.0f); // and then it is there
  }

  TEST(
    Glide,
    TakesAnotherWishOnItsWayWithoutACorner
  )
  {
    Glide glide;
    (void)glide.To(0.0f, kFrame, 10.0f);
    float last = 0.0f;
    float speed = 0.0f;
    for (int frame = 0; frame < 3000; ++frame) {
      const float wish = frame < 150 ? 2.0f : frame < 260 ? 0.5f : 3.0f;
      const float now = glide.To(wish, kFrame, 10.0f);
      const float moved = now - last;
      EXPECT_LT(std::fabs(moved - speed), 0.0005f) << frame;
      EXPECT_GE(now, 0.0f);
      speed = moved;
      last = now;
    }
    EXPECT_EQ(last, 3.0f);
  }

  TEST(
    Glide,
    TheSameAtAnyFrameRate
  )
  {
    Glide slow;
    Glide fast;
    (void)slow.To(0.0f, 0.1f, 10.0f);
    (void)fast.To(0.0f, 0.1f, 10.0f);
    for (int k = 0; k < 40; ++k) {
      (void)slow.To(1.0f, 0.1f, 10.0f);
      for (int part = 0; part < 20; ++part) {
        (void)fast.To(1.0f, 0.005f, 10.0f);
      }
      EXPECT_NEAR(slow.Now(), fast.Now(), 1.0e-3f);
    }
  }

  TEST(
    HourTravel,
    FollowsADayThatRunsWithoutDelay
  )
  {
    HourTravel travel;
    EXPECT_EQ(travel.To(23.5f, true, kFrame, 0.0f), 23.5f);
    for (int frame = 0; frame < 300; ++frame) {
      const float hour = std::fmod(23.5f + 0.01f * static_cast<float>(frame), 24.0f);
      EXPECT_NEAR(travel.To(hour, false, kFrame, 6.0f), hour, 1.0e-4f); // round midnight too
      EXPECT_FALSE(travel.Travels());
    }
  }

  TEST(
    HourTravel,
    GoesTheShortWayRoundTheClock
  )
  {
    HourTravel travel;
    (void)travel.To(22.0f, true, kFrame, 0.0f);
    float last = 22.0f;
    bool picked = true;
    float largest = 0.0f;
    for (int frame = 0; frame < 6 * 60; ++frame) {
      const float now = travel.To(3.0f, picked, kFrame, 6.0f);
      picked = false;
      const float moved = std::fmod(now - last + 36.0f, 24.0f) - 12.0f;
      EXPECT_GE(moved, -1.0e-4f); // forward over midnight, never through noon
      EXPECT_TRUE(now >= 21.99f || now <= 3.01f) << now;
      largest = std::max(largest, moved);
      last = now;
    }
    EXPECT_NEAR(last, 3.0f, 0.06f);
    EXPECT_LT(largest, 5.0f * 2.5f / 6.0f * kFrame);
    for (int frame = 0; frame < 6 * 60; ++frame) {
      last = travel.To(3.0f, false, kFrame, 6.0f);
    }
    EXPECT_EQ(last, 3.0f);
    EXPECT_FALSE(travel.Travels());
  }

  TEST(
    HourTravel,
    HalfADayAwayGoesForwardAndAnotherPickOnTheWayDoesNotJump
  )
  {
    HourTravel travel;
    (void)travel.To(12.0f, true, kFrame, 0.0f);
    float last = travel.To(0.0f, true, kFrame, 6.0f);
    EXPECT_GE(last, 12.0f);
    for (int frame = 0; frame < 2000; ++frame) {
      const float hour = frame < 90 ? 0.0f : 8.0f;
      const float now = travel.To(hour, frame == 90, kFrame, 6.0f);
      const float moved = std::fabs(std::fmod(now - last + 36.0f, 24.0f) - 12.0f);
      EXPECT_LT(moved, 0.15f) << frame;
      last = now;
    }
    EXPECT_EQ(last, 8.0f);
  }
} // namespace
