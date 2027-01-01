// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// UnitWetMath (src/moho/render/UnitWetMath.h): up to where a unit that comes out of the water is wet and for how long
// (ren_UnitWet), how many drops fall from it, the damp ground it leaves and the parts of the picture that are copied.

#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

#include "moho/render/UnitWetMath.h"

namespace
{
  using moho::unitwet::Area;
  using moho::unitwet::DampTrail;
  using moho::unitwet::Drip;
  using moho::unitwet::DropClass;
  using moho::unitwet::DropsOf;
  using moho::unitwet::JoinAreas;
  using moho::unitwet::kDripLast;
  using moho::unitwet::kDropClasses;
  using moho::unitwet::kMostDrops;
  using moho::unitwet::kSpots;
  using moho::unitwet::LeastBand;
  using moho::unitwet::Stance;
  using moho::unitwet::Wetness;

  constexpr float kDry = 20.0f;
  constexpr double kFrame = 1.0 / 60.0;
  constexpr float kTall = 1.0f;

  /**
   * A unit one world unit tall, that stands on its own position, `depth` deep in the water.
   */
  [[nodiscard]] Stance Deep(
    const float depth
  )
  {
    return {.depth = depth, .bottom = 0.0f, .top = kTall};
  }

  /**
   * Walks the unit from one depth to another in `seconds`, frame by frame, and returns the time it is then.
   */
  double Walk(
    Wetness& wetness,
    double now,
    const float from,
    const float to,
    const double seconds
  )
  {
    const int frames = static_cast<int>(seconds / kFrame + 0.5);
    for (int i = 1; i <= frames; ++i) {
      now += kFrame;
      wetness.Advance(Deep(from + (to - from) * static_cast<float>(i) / static_cast<float>(frames)), now, kDry);
    }
    return now;
  }

  /**
   * A unit that was seen all under the water and has walked out within two seconds.
   */
  double ComeOut(
    Wetness& wetness
  )
  {
    wetness.Advance(Deep(2.0f), 10.0, kDry);
    return Walk(wetness, 10.0, 2.0f, -0.5f, 2.0);
  }

  TEST(
    UnitWetness,
    IsWetFromTopToBottomWhenItComesOut
  )
  {
    Wetness wetness;
    ComeOut(wetness);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 1.0f);
    EXPECT_FLOAT_EQ(wetness.Whole(Deep(-0.5f)), 1.0f);
    EXPECT_FLOAT_EQ(wetness.Pour(kTall), 1.0f);
    EXPECT_FLOAT_EQ(wetness.Level(), 0.0f);
    EXPECT_NEAR(wetness.Line(), kTall, 1.0e-4f);
    EXPECT_GT(wetness.TopAge(), wetness.LowAge());
    EXPECT_LT(wetness.LowAge(), 0.6f);
  }

  TEST(
    UnitWetness,
    DriesFromTheTopDownAndIsGoneInTheEnd
  )
  {
    Wetness wetness;
    double now = ComeOut(wetness);
    float line = wetness.Line();
    bool sank = false;
    for (int second = 0; second < 30; ++second) {
      now = Walk(wetness, now, -0.5f, -0.5f, 1.0);
      EXPECT_LE(wetness.Line(), line + 1.0e-5f);
      sank = sank || (wetness.Line() < 0.9f * kTall && wetness.Line() > 0.1f * kTall);
      line = wetness.Line();
      if (second < 15) {
        EXPECT_FLOAT_EQ(wetness.Strength(kTall), 1.0f) << second;
      }
    }
    EXPECT_TRUE(sank) << "the line goes down over some time, not at once";
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f);
    EXPECT_FLOAT_EQ(wetness.Line(), wetness.Level());
  }

  TEST(
    UnitWetness,
    KeepsTheLineThatTheWaterReached
  )
  {
    // in to less than half its height and out again
    Wetness wetness;
    wetness.Advance(Deep(-0.5f), 10.0, kDry);
    double now = Walk(wetness, 10.0, -0.5f, 0.4f, 1.0);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f) << "nothing of it has come out";
    now = Walk(wetness, now, 0.4f, -0.5f, 1.0);
    EXPECT_NEAR(wetness.Line(), 0.4f, 1.0e-4f);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 1.0f);
    EXPECT_FLOAT_EQ(wetness.Whole(Deep(-0.5f)), 0.0f);
  }

  TEST(
    UnitWetness,
    LeavesAUnitThatBobsDry
  )
  {
    Wetness wetness;
    double now = 10.0;
    wetness.Advance(Deep(0.3f), now, kDry);
    for (int i = 0; i < 20; ++i) {
      now = Walk(wetness, now, 0.3f, 0.35f, 0.5);
      now = Walk(wetness, now, 0.35f, 0.3f, 0.5);
      EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f);
    }
    EXPECT_LT(0.05f, LeastBand(kTall));
  }

  TEST(
    UnitWetness,
    LeavesAUnitOnLandDry
  )
  {
    Wetness wetness;
    wetness.Advance(Deep(-3.0f), 10.0, kDry);
    Walk(wetness, 10.0, -3.0f, -0.5f, 3.0);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f);
    EXPECT_FLOAT_EQ(wetness.Pour(kTall), 0.0f);
  }

  TEST(
    UnitWetness,
    TakesAUnitFirstSeenRisingForOneThatWasUnder
  )
  {
    Wetness wetness;
    wetness.Advance(Deep(0.5f), 10.0, kDry);
    const double now = Walk(wetness, 10.0, 0.5f, 0.2f, 0.5);
    EXPECT_FLOAT_EQ(wetness.Line(), kTall);
    Walk(wetness, now, 0.2f, -0.2f, 1.0);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 1.0f) << "it comes in softly";
  }

  TEST(
    UnitWetness,
    TakesAUnitThatStoodInTheWaterForNoMore
  )
  {
    Wetness wetness;
    wetness.Advance(Deep(0.3f), 10.0, kDry);
    double now = Walk(wetness, 10.0, 0.3f, 0.3f, 3.0);
    Walk(wetness, now, 0.3f, -0.2f, 1.0);
    EXPECT_NEAR(wetness.Line(), 0.3f, 1.0e-4f) << "its top was dry all the time";
  }

  TEST(
    UnitWetness,
    StandsStillWhilePausedAndForAnotherViewOfTheFrame
  )
  {
    Wetness wetness;
    const double now = ComeOut(wetness);
    const float topAge = wetness.TopAge();
    for (int i = 0; i < 100; ++i) {
      wetness.Advance(Deep(-0.5f), now, kDry);
      wetness.Advance(Deep(-0.5f), now - 0.01, kDry); // the clock between two ticks is no exact one
    }
    EXPECT_FLOAT_EQ(wetness.TopAge(), topAge);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 1.0f);
  }

  TEST(
    UnitWetness,
    StartsOverWhenTheGameGoesBack
  )
  {
    Wetness wetness;
    const double now = ComeOut(wetness);
    wetness.Advance(Deep(-0.5f), now - 30.0, kDry);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f);
    EXPECT_DOUBLE_EQ(wetness.SeenAt(), now - 30.0);
  }

  TEST(
    UnitWetness,
    LearnsNothingFromATimeOutOfView
  )
  {
    // in the water when the view left it, on land when it came back
    Wetness wetness;
    wetness.Advance(Deep(2.0f), 10.0, kDry);
    wetness.Advance(Deep(-0.5f), 60.0, kDry);
    EXPECT_FLOAT_EQ(wetness.Strength(kTall), 0.0f);
    // and one that was wet when the view left it goes on drying
    Wetness wet;
    const double now = ComeOut(wet);
    wet.Advance(Deep(-0.5f), now + 8.0, kDry);
    EXPECT_FLOAT_EQ(wet.Strength(kTall), 1.0f);
    wet.Advance(Deep(-0.5f), now + 40.0, kDry);
    EXPECT_FLOAT_EQ(wet.Strength(kTall), 0.0f);
  }

  TEST(
    UnitWetness,
    IsTheSameAtTenTimesTheSpeed
  )
  {
    Wetness slow;
    Wetness fast;
    slow.Advance(Deep(1.5f), 0.0, kDry);
    fast.Advance(Deep(1.5f), 0.0, kDry);
    const auto depthAt = [](const double now) {
      return std::max(1.5f - static_cast<float>(now), -0.5f);
    };
    for (int i = 1; i <= 600; ++i) {
      const double now = i * kFrame;
      slow.Advance(Deep(depthAt(now)), now, kDry);
      if (i % 10 == 0) {
        fast.Advance(Deep(depthAt(now)), now, kDry);
      }
    }
    EXPECT_NEAR(slow.Line(), fast.Line(), 0.02f);
    EXPECT_NEAR(slow.TopAge(), fast.TopAge(), 0.3f);
    EXPECT_NEAR(slow.LowAge(), fast.LowAge(), 0.3f);
  }

  TEST(
    UnitWetDrops,
    ThinOutAndEnd
  )
  {
    EXPECT_FLOAT_EQ(Drip(0.0f), 1.0f);
    EXPECT_GT(Drip(1.0f), 0.55f);
    EXPECT_LT(Drip(8.0f), 0.15f);
    EXPECT_GT(Drip(8.0f), 0.0f);
    EXPECT_FLOAT_EQ(Drip(kDripLast), 0.0f);
    EXPECT_FLOAT_EQ(Drip(100.0f), 0.0f);
  }

  TEST(
    UnitWetDrops,
    GoByTheUnitsSizeAndItsSizeOnTheScreen
  )
  {
    const std::uint32_t tank = DropsOf(0.4f, 0.5f, 2.0f, 1.0f);
    const std::uint32_t large = DropsOf(2.0f, 2.5f, 2.0f, 1.0f);
    EXPECT_GT(tank, 30U);
    EXPECT_GT(large, 2U * tank);
    EXPECT_LT(DropsOf(0.4f, 0.5f, 0.3f, 1.0f), tank);
    EXPECT_EQ(DropsOf(0.4f, 0.5f, 0.15f, 1.0f), 0U) << "far under a pixel";
    EXPECT_EQ(DropsOf(0.4f, 0.5f, 2.0f, 0.0f), 0U);
    EXPECT_EQ(DropsOf(0.4f, 0.5f, 2.0f, -1.0f), 0U);
    EXPECT_EQ(DropsOf(50.0f, 50.0f, 2.0f, 4.0f), kMostDrops);
    for (std::uint32_t drops = 1U; drops <= kMostDrops; ++drops) {
      ASSERT_LT(DropClass(drops), kDropClasses.size());
      EXPECT_LE(drops, kDropClasses[DropClass(drops)]);
    }
  }

  TEST(
    DampTrail,
    LaysAPatchOnlyWhereTheLastOneIsFarOff
  )
  {
    DampTrail trail;
    EXPECT_FALSE(trail.Any(5.0, kDry));
    for (int i = 0; i < 60; ++i) {
      trail.Wet(10.0f + 0.005f * static_cast<float>(i), 10.0f, 0.6f, 1.0f, 0.5f, 5.0 + i * kFrame);
    }
    EXPECT_GE(trail.Spots()[0].laidAt, 0.0);
    EXPECT_LT(trail.Spots()[1].laidAt, 0.0);
    trail.Wet(11.0f, 10.0f, 0.6f, 1.0f, 0.5f, 7.0);
    EXPECT_GE(trail.Spots()[1].laidAt, 0.0);
    EXPECT_FLOAT_EQ(trail.Spots()[0].x, 10.0f);
    // hardly any water wets nothing, and the oldest makes room
    trail.Wet(20.0f, 10.0f, 0.6f, 0.01f, 0.5f, 7.0);
    EXPECT_LT(trail.Spots()[2].laidAt, 0.0);
    for (std::size_t i = 0U; i + 1U < kSpots; ++i) {
      trail.Wet(20.0f + static_cast<float>(i), 10.0f, 0.6f, 1.0f, 0.5f, 8.0);
    }
    EXPECT_GT(trail.Spots()[0].x, 19.0f);
  }

  TEST(
    DampTrail,
    ComesInAndDriesSoftly
  )
  {
    DampTrail trail;
    trail.Wet(10.0f, 10.0f, 0.6f, 1.0f, 0.5f, 5.0);
    const DampTrail::Spot& spot = trail.Spots()[0];
    EXPECT_FLOAT_EQ(DampTrail::Damp(spot, 4.0, kDry), 0.0f) << "before it was laid";
    EXPECT_FLOAT_EQ(DampTrail::Damp(spot, 5.0, kDry), 0.0f);
    EXPECT_FLOAT_EQ(DampTrail::Damp(spot, 7.0, kDry), 1.0f);
    float before = 1.0f;
    for (double now = 7.0; now < 26.0; now += 0.1) {
      const float damp = DampTrail::Damp(spot, now, kDry);
      EXPECT_LE(damp, before + 1.0e-5f);
      EXPECT_LT(before - damp, 0.02f) << "no step at " << now;
      before = damp;
    }
    EXPECT_FLOAT_EQ(DampTrail::Damp(spot, 25.1, kDry), 0.0f);
    EXPECT_TRUE(trail.Any(20.0, kDry));
    EXPECT_FALSE(trail.Any(25.1, kDry));
  }

  TEST(
    UnitWetAreas,
    AreJoinedWhereTheyLieTogether
  )
  {
    std::vector<Area> areas{
      {0, 0, 100, 100}, {500, 500, 600, 600}, {10, 10, 110, 110}, {100, 0, 200, 100}, {50, 50, 60, 60}
    };
    JoinAreas(areas);
    ASSERT_EQ(areas.size(), 2U);
    std::int64_t pixels = 0;
    for (const Area& area : areas) {
      pixels += area.Size();
    }
    EXPECT_EQ(pixels, 200 * 110 + 100 * 100);
    EXPECT_EQ((Area{10, 10, 10, 40}.Size()), 0);
    std::vector<Area> none;
    JoinAreas(none);
    EXPECT_TRUE(none.empty());
  }
} // namespace
