// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Griff Enhanced's scroll at the view's edges (moho/ui/GriffEdge.h): when a finger's drag moves the map, and how fast.

#include <cstdint>
#include <gtest/gtest.h>

#include "moho/ui/GriffEdge.h"

namespace
{
  using moho::griff::edge::kFastest;
  using moho::griff::edge::kLongestFrameMilliseconds;
  using moho::griff::edge::kSlowest;
  using moho::griff::edge::kWaitMilliseconds;
  using moho::griff::edge::Pan;
  using moho::griff::edge::Scroll;
  using moho::griff::place::Box;

  constexpr Box kView{.left = 0, .top = 0, .right = 2000, .bottom = 1000};
  constexpr float kZone = 60;
  constexpr std::int64_t kFrame = 20;

  /**
   * A finger that stays at a place for this long, a frame every 20 ms: how far the map went.
   */
  [[nodiscard]] Pan Stay(
    Scroll& scroll,
    std::int64_t& now,
    const float x,
    const float y,
    const std::int64_t milliseconds,
    const Box& view = kView
  )
  {
    Pan sum;
    for (std::int64_t end = now + milliseconds; now < end;) {
      now += kFrame;
      const Pan pan = scroll.Step(view, x, y, now);
      sum.x += pan.x;
      sum.y += pan.y;
    }
    return sum;
  }
} // namespace

TEST(
  GriffEdge,
  TheMapMovesOnTowardsTheEdgeTheFingerIsAt
)
{
  const auto from = [](const float x, const float y) {
    Scroll scroll(kZone);
    std::int64_t now = 5000;
    const Pan middle = Stay(scroll, now, 1000, 500, 1000);
    EXPECT_EQ(middle.x, 0);
    EXPECT_EQ(middle.y, 0);
    return Stay(scroll, now, x, y, 500);
  };
  // As CameraPan takes them: the map goes right where the finger is at the left edge, so more of its left shows.
  EXPECT_GT(from(5, 500).x, 0);
  EXPECT_LT(from(1995, 500).x, 0);
  EXPECT_GT(from(1000, 5).y, 0);
  EXPECT_LT(from(1000, 995).y, 0);
  EXPECT_EQ(from(5, 500).y, 0);
  EXPECT_EQ(from(1000, 5).x, 0);
  const Pan corner = from(1995, 995);
  EXPECT_LT(corner.x, 0);
  EXPECT_LT(corner.y, 0);
  EXPECT_FLOAT_EQ(corner.x, corner.y) << "as fast down as across";
}

TEST(
  GriffEdge,
  ABoxThatOnlyEndsAtTheEdgeMovesNothing
)
{
  Scroll scroll(kZone);
  std::int64_t now = 0;
  (void)Stay(scroll, now, 1000, 500, 100);
  EXPECT_EQ(Stay(scroll, now, 1995, 500, kWaitMilliseconds).x, 0);
  EXPECT_LT(Stay(scroll, now, 1995, 500, 100).x, 0);
  // Away and back: it waits again.
  EXPECT_EQ(Stay(scroll, now, 1900, 500, kFrame).x, 0);
  EXPECT_EQ(Stay(scroll, now, 1995, 500, kWaitMilliseconds).x, 0);
}

TEST(
  GriffEdge,
  ADragThatBeganAtAnEdgeFirstLeavesIt
)
{
  Scroll scroll(kZone);
  std::int64_t now = 0;
  // Down along the left edge, as a box around units there.
  EXPECT_EQ(Stay(scroll, now, 10, 300, 1000).x, 0);
  EXPECT_EQ(Stay(scroll, now, 10, 700, 1000).x, 0);
  // The bottom edge is another.
  EXPECT_LT(Stay(scroll, now, 10, 995, 500).y, 0);
  EXPECT_EQ(Stay(scroll, now, 200, 700, 100).x, 0);
  EXPECT_GT(Stay(scroll, now, 10, 700, 500).x, 0);
}

TEST(
  GriffEdge,
  TheMapGoesFasterNearerTheEdgeAndByTheTimeThatPassed
)
{
  const auto second = [](const float x, const std::int64_t frame) {
    Scroll scroll(kZone);
    std::int64_t now = 0;
    (void)scroll.Step(kView, 1000, 500, now);
    (void)scroll.Step(kView, x, 500, now);
    now += kWaitMilliseconds;
    (void)scroll.Step(kView, x, 500, now);
    float way = 0;
    for (std::int64_t passed = 0; passed < 1000; passed += frame) {
      now += frame;
      way += scroll.Step(kView, x, 500, now).x;
    }
    return way;
  };
  EXPECT_NEAR(second(0, 20), kFastest * 1000, 1);
  EXPECT_NEAR(second(0, 50), kFastest * 1000, 1) << "the frame rate changes nothing";
  EXPECT_NEAR(second(kZone / 2, 20), kFastest * 1000, 1) << "a fingertip need not reach the very edge";
  EXPECT_NEAR(second(kZone * 0.999f, 20), kSlowest * 1000, 5);
  EXPECT_NEAR(second(kZone * 0.75f, 20), (kSlowest + kFastest) / 2 * 1000, 1);
}

TEST(
  GriffEdge,
  APauseMakesNoJump
)
{
  Scroll scroll(kZone);
  std::int64_t now = 0;
  (void)Stay(scroll, now, 1000, 500, 100);
  (void)Stay(scroll, now, 0, 500, 500);
  now += 5000;
  EXPECT_FLOAT_EQ(
    scroll.Step(kView, 0, 500, now).x, kFastest * 1000 * static_cast<float>(kLongestFrameMilliseconds) / 1000
  );
}

TEST(
  GriffEdge,
  ASmallViewKeepsAMiddleAndPlainGriffHasNoEdge
)
{
  constexpr Box kSmall{.left = 500, .top = 100, .right = 700, .bottom = 200};
  std::int64_t now = 0;
  Scroll small(kZone);
  EXPECT_EQ(Stay(small, now, 600, 150, 1000, kSmall).x, 0);
  EXPECT_EQ(Stay(small, now, 530, 150, 1000, kSmall).x, 0);
  EXPECT_GT(Stay(small, now, 505, 150, 1000, kSmall).x, 0);
  Scroll none(0);
  EXPECT_EQ(Stay(none, now, 1000, 500, 100).x, 0);
  EXPECT_EQ(Stay(none, now, 0, 0, 1000).x, 0);
}
