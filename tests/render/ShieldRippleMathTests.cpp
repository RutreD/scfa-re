// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ShieldRippleMath (src/moho/render/ShieldRippleMath.h): where a wave on a shield dome enters a dome that overlaps it
// (ren_ShieldRipples), how far it has run by then, and how large a hit's wave is for its damage.

#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>

#include "moho/render/ShieldRippleMath.h"

namespace
{
  using moho::shieldripple::Arc;
  using moho::shieldripple::Ball;
  using moho::shieldripple::Entry;
  using moho::shieldripple::kLongestGap;
  using moho::shieldripple::LossTick;
  using moho::shieldripple::LostHealth;
  using moho::shieldripple::Overlap;
  using moho::shieldripple::WaveSize;

  constexpr float kPi = 3.14159265f;

  /**
   * How far the point `direction` * radius from `ball`'s middle is from `other`'s surface.
   */
  float OffSurface(
    const Ball& ball,
    const float (&direction)[3],
    const Ball& other
  )
  {
    float apart = 0.0f;
    for (int i = 0; i < 3; ++i) {
      const float d = ball.center[i] + direction[i] * ball.radius - other.center[i];
      apart += d * d;
    }
    return std::fabs(std::sqrt(apart) - other.radius);
  }

  TEST(
    ShieldRippleMath,
    OverlapIsTheGamesTest
  )
  {
    const Ball a{{0.0f, 0.0f, 0.0f}, 10.0f};
    EXPECT_TRUE(Overlap(a, Ball{{15.0f, 0.0f, 0.0f}, 6.0f}));
    EXPECT_FALSE(Overlap(a, Ball{{16.0f, 0.0f, 0.0f}, 6.0f})); // touching is not overlapping
    EXPECT_TRUE(Overlap(a, Ball{{1.0f, 0.0f, 0.0f}, 2.0f}));   // one inside the other
  }

  TEST(
    ShieldRippleMath,
    ArcIsTheWayAlongTheSurface
  )
  {
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const float east[3] = {1.0f, 0.0f, 0.0f};
    const float down[3] = {0.0f, -1.0f, 0.0f};
    EXPECT_NEAR(Arc(up, east, 10.0f), 5.0f * kPi, 1.0e-3f);
    EXPECT_NEAR(Arc(up, down, 10.0f), 10.0f * kPi, 1.0e-3f);
    EXPECT_NEAR(Arc(up, up, 10.0f), 0.0f, 1.0e-3f);
  }

  /**
   * The wave enters the other dome on the circle both surfaces share, on the hit's side, and the delay is the way
   * the wave runs on the dome that was hit.
   */
  TEST(
    ShieldRippleMath,
    EntryLiesOnBothDomesNearestTheHit
  )
  {
    const Ball source{{0.0f, 0.0f, 0.0f}, 10.0f};
    const Ball other{{12.0f, 0.0f, 0.0f}, 8.0f};
    const float hit[3] = {0.0f, 1.0f, 0.0f};
    float entry[3] = {};
    float run = 0.0f;
    ASSERT_TRUE(Entry(source, hit, other, entry, run));
    // the same point seen from the source's middle
    float onSource[3];
    for (int i = 0; i < 3; ++i) {
      onSource[i] = (other.center[i] + entry[i] * other.radius - source.center[i]) / source.radius;
    }
    EXPECT_NEAR(OffSurface(other, entry, source), 0.0f, 1.0e-3f);
    EXPECT_NEAR(std::sqrt(moho::shieldripple::Dot(onSource, onSource)), 1.0f, 1.0e-4f);
    // the circle lies 7.5 from the source's middle and is 6.614 across; a hit on top enters at the circle's top
    EXPECT_NEAR(onSource[0] * source.radius, 7.5f, 1.0e-3f);
    EXPECT_NEAR(onSource[1] * source.radius, std::sqrt(100.0f - 56.25f), 1.0e-3f);
    EXPECT_NEAR(onSource[2], 0.0f, 1.0e-4f);
    EXPECT_NEAR(run, Arc(hit, onSource, source.radius), 1.0e-3f);
    EXPECT_GT(run, 0.0f);
    EXPECT_LT(run, source.radius * kPi);

    // a hit on the far side still enters on its own side of the circle, after a longer run
    const float far[3] = {-0.8f, 0.0f, 0.6f};
    float farEntry[3] = {};
    float farRun = 0.0f;
    ASSERT_TRUE(Entry(source, far, other, farEntry, farRun));
    EXPECT_GT(farEntry[2] * other.radius, 0.0f);
    EXPECT_GT(farRun, run);
  }

  TEST(
    ShieldRippleMath,
    AHitOnTheLineThroughBothMiddlesEntersAtTheTop
  )
  {
    const Ball source{{0.0f, 0.0f, 0.0f}, 10.0f};
    const Ball other{{12.0f, 0.0f, 0.0f}, 8.0f};
    const float hit[3] = {-1.0f, 0.0f, 0.0f};
    float entry[3] = {};
    float run = 0.0f;
    ASSERT_TRUE(Entry(source, hit, other, entry, run));
    EXPECT_GT(entry[1], 0.0f);
    EXPECT_NEAR(entry[2], 0.0f, 1.0e-4f);
    EXPECT_NEAR(OffSurface(other, entry, source), 0.0f, 1.0e-3f);
  }

  TEST(
    ShieldRippleMath,
    ADomeInsideAnotherTakesTheWaveAtItsNearestPoint
  )
  {
    const Ball source{{0.0f, 0.0f, 0.0f}, 10.0f};
    const Ball inner{{0.0f, 0.0f, 0.0f}, 4.0f};
    const float hit[3] = {0.0f, 0.0f, 1.0f};
    float entry[3] = {};
    float run = 0.0f;
    ASSERT_TRUE(Entry(source, hit, inner, entry, run));
    EXPECT_NEAR(entry[2], 1.0f, 1.0e-4f);
    EXPECT_NEAR(run, 6.0f, 1.0e-3f);
  }

  TEST(
    ShieldRippleMath,
    DomesApartShareNoWave
  )
  {
    const Ball source{{0.0f, 0.0f, 0.0f}, 10.0f};
    const Ball other{{30.0f, 0.0f, 0.0f}, 8.0f};
    const float hit[3] = {1.0f, 0.0f, 0.0f};
    float entry[3] = {};
    float run = 0.0f;
    EXPECT_FALSE(Entry(source, hit, other, entry, run));
  }

  TEST(
    ShieldRippleMath,
    AHeavierHitMakesALargerWave
  )
  {
    float last = WaveSize(10.0f);
    EXPECT_FLOAT_EQ(last, 0.0f);
    for (const float damage : {25.0f, 60.0f, 200.0f, 950.0f, 3000.0f, 5000.0f}) {
      const float size = WaveSize(damage);
      EXPECT_GT(size, last) << damage;
      last = size;
    }
    EXPECT_FLOAT_EQ(last, 1.0f);
    // a tenfold hit is as much larger anywhere on the scale
    EXPECT_NEAR(WaveSize(300.0f) - WaveSize(30.0f), WaveSize(3000.0f) - WaveSize(300.0f), 1.0e-5f);
  }

  TEST(
    ShieldRippleMath,
    WaveSizeStaysInRangeForAnyDamage
  )
  {
    EXPECT_FLOAT_EQ(WaveSize(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(WaveSize(3.0f), 0.0f);
    EXPECT_FLOAT_EQ(WaveSize(1.0e9f), 1.0f);
    EXPECT_FLOAT_EQ(WaveSize(INFINITY), 1.0f);
    // damage that is not known gives a wave between a tank's and a heavy shell's
    for (const float unknown : {-1.0f, -1.0e9f, NAN}) {
      EXPECT_GT(WaveSize(unknown), WaveSize(60.0f)) << unknown;
      EXPECT_LT(WaveSize(unknown), WaveSize(950.0f)) << unknown;
    }
  }

  TEST(
    ShieldRippleMath,
    AHitTakesWhatTheDomeLostInTheTicksBeforeIt
  )
  {
    LostHealth lost;
    bool sameTick = true;
    EXPECT_FLOAT_EQ(lost.Take(100, 2, sameTick), 0.0f); // nothing lost: the damage is not known
    EXPECT_FALSE(sameTick);

    lost.Add(100, 24.0f);
    EXPECT_FLOAT_EQ(lost.Take(101, 2, sameTick), 24.0f);
    EXPECT_FALSE(sameTick);
    EXPECT_FLOAT_EQ(lost.Take(101, 2, sameTick), 0.0f); // taken once

    // several drops in one tick, and in the two ticks before, add up
    lost.Add(110, 100.0f);
    lost.Add(110, 50.0f);
    lost.Add(111, 24.0f);
    EXPECT_FLOAT_EQ(lost.Take(112, 2, sameTick), 174.0f);

    // what was lost longer ago than that belongs to a hit the game showed no impact for
    lost.Add(120, 750.0f);
    EXPECT_FLOAT_EQ(lost.Take(123, 2, sameTick), 0.0f);
    EXPECT_FLOAT_EQ(lost.Take(124, 2, sameTick), 0.0f);
  }

  TEST(
    ShieldRippleMath,
    ALightHitDoesNotTakeTheDamageOfAHeavyOneThatLandsATickLater
  )
  {
    // a tank's shell lands in tick 521 and a heavy shell in tick 522; their impacts show in ticks 522 and 523
    LostHealth lost;
    bool sameTick = false;
    lost.Add(521, 24.0f);
    lost.Add(522, 750.0f);
    EXPECT_FLOAT_EQ(lost.Take(522, 2, sameTick), 24.0f);
    EXPECT_FALSE(sameTick);
    EXPECT_FLOAT_EQ(lost.Take(523, 2, sameTick), 750.0f);
    EXPECT_FALSE(sameTick);
  }

  TEST(
    ShieldRippleMath,
    AHitThatShowsInTheTickItLandsInTakesThatTicksLoss
  )
  {
    LostHealth lost;
    bool sameTick = false;
    lost.Add(300, 100.0f);
    EXPECT_FLOAT_EQ(lost.Take(300, 2, sameTick), 100.0f);
    EXPECT_TRUE(sameTick);
    EXPECT_FLOAT_EQ(lost.Take(301, 2, sameTick), 0.0f); // and the next tick's impact finds nothing left of it
  }

  TEST(
    ShieldRippleMath,
    ADropSeenAfterSkippedTicksIsLostInTheTickBefore
  )
  {
    EXPECT_EQ(LossTick(100, 100), 100); // a second frame in one tick
    EXPECT_EQ(LossTick(100, 101), 101);
    EXPECT_EQ(LossTick(100, 102), 101);
    EXPECT_EQ(LossTick(100, 100 + kLongestGap), 99 + kLongestGap);
    // the option was off, the window minimised, or this is another game: no hit's damage
    EXPECT_LT(LossTick(100, 101 + kLongestGap), 0);
    EXPECT_LT(LossTick(100, 4000), 0);
    EXPECT_LT(LossTick(-1, 7), 0);
    EXPECT_LT(LossTick(100, 3), 0);
  }

  TEST(
    ShieldRippleMath,
    AGameRunningTwoTicksAFramePairsTheImpactsWithTheLossBetweenTheFrames
  )
  {
    // a gun takes 24 off the dome every tick; a frame comes every second tick and sees two ticks' loss and two impacts
    LostHealth lost;
    bool sameTick = false;
    std::int32_t last = 100;
    for (std::int32_t now = 102; now <= 120; now += 2) {
      lost.Add(LossTick(last, now), 48.0f);
      EXPECT_FLOAT_EQ(lost.Take(now, std::clamp(now - last, 2, kLongestGap), sameTick), 48.0f) << now;
      EXPECT_FALSE(sameTick) << now;
      last = now;
    }
  }

  TEST(
    ShieldRippleMath,
    LostHealthKeepsItsTicksApartOverALongGame
  )
  {
    // the four slots are reused every four ticks: an old amount must never be read as a new tick's
    LostHealth lost;
    bool sameTick = false;
    lost.Add(1000, 500.0f); // never taken
    lost.Add(1004, 24.0f);  // the same slot, four ticks later
    EXPECT_FLOAT_EQ(lost.Take(1005, 2, sameTick), 24.0f);
    lost.Add(72000, 60.0f);
    EXPECT_FLOAT_EQ(lost.Take(72002, 2, sameTick), 60.0f);
  }
} // namespace
