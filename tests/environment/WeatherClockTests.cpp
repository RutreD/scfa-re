// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The weather's time (src/moho/render/WeatherClock.h): it stands in a pause, goes on from there without a jump, and
// weather chosen during a pause still comes in. Each part of the weather comes and goes after the one before it, and
// neither a change of the kind, nor turning round midway, nor a new wind moves anything in one frame.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <gtest/gtest.h>

#include "moho/render/WeatherClock.h"

namespace
{
  using moho::WeatherClock;

  /**
   * A clock with a wall time of its own, moved on in frames of a sixtieth of a second.
   */
  struct Player
  {
    WeatherClock clock;
    double now = 1000.0;
    int kind = WeatherClock::kSnow;
    float change = 25.0f;
    float ramp = 60.0f;
    bool paused = false;
    float stepped = 0.0f; // what Step() came to in the last Play

    void Play(
      const double seconds,
      const double frame = 1.0 / 60.0
    )
    {
      stepped = 0.0f;
      for (double left = seconds; left > 1.0e-9; left -= frame) {
        now += frame;
        clock.Advance(now, paused, kind, change, ramp);
        stepped += clock.Step();
      }
    }
  };

  TEST(
    WeatherClock,
    HoldsEverythingInAPause
  )
  {
    Player player;
    player.Play(45.0); // the snow lies once it falls, after the sky has closed
    const WeatherClock before = player.clock;
    EXPECT_GT(before.Snow(), 0.3f);
    player.paused = true;
    player.Play(100.0);
    EXPECT_EQ(player.clock.Seconds(), before.Seconds());
    EXPECT_EQ(player.clock.Snow(), before.Snow());
    EXPECT_EQ(player.clock.Falling(), before.Falling());
  }

  TEST(
    WeatherClock,
    GroundNeitherDriesNorThawsInAPause
  )
  {
    Player player;
    player.kind = WeatherClock::kRain;
    player.Play(30.0);
    player.kind = WeatherClock::kNone;
    player.Play(10.0);
    const float wet = player.clock.Wetness();
    EXPECT_GT(wet, 0.2f);
    player.paused = true;
    player.Play(200.0);
    EXPECT_EQ(player.clock.Wetness(), wet);
  }

  TEST(
    WeatherClock,
    GoesOnWithoutAJump
  )
  {
    Player player;
    player.Play(5.0);
    const double held = player.clock.Seconds();
    const float snow = player.clock.Snow();
    player.paused = true;
    player.Play(300.0);
    player.paused = false;
    player.Play(1.0 / 60.0);
    EXPECT_NEAR(player.clock.Seconds() - held, 1.0 / 60.0, 1.0e-6);
    EXPECT_LT(player.clock.Snow() - snow, 0.001f);
    player.Play(2.0);
    EXPECT_NEAR(player.clock.Seconds() - held, 2.0 + 1.0 / 60.0, 0.02);
  }

  TEST(
    WeatherClock,
    NoFrameInAPauseIsNoJumpEither
  )
  {
    // A window that drew nothing during the pause: at most one long frame.
    Player player;
    player.Play(5.0);
    const double held = player.clock.Seconds();
    player.now += 500.0;
    player.Play(1.0 / 60.0);
    EXPECT_LE(player.clock.Seconds() - held, 0.25);
  }

  TEST(
    WeatherClock,
    StepRunsOnInAPause
  )
  {
    // What fades by itself (a bolt of lightning) goes by it, so it fades in a pause too.
    Player player;
    player.kind = WeatherClock::kStorm;
    player.Play(3.0);
    EXPECT_NEAR(player.stepped, 3.0f, 0.03f); // the first frame has no time
    player.paused = true;
    player.Play(2.0);
    EXPECT_NEAR(player.stepped, 2.0f, 0.03f);
    player.clock.Advance(player.now, true, player.kind, player.change, player.ramp);
    EXPECT_EQ(player.clock.Step(), 0.0f); // the same moment again
    player.clock.Reset();
    EXPECT_EQ(player.clock.Step(), 0.0f);
  }

  TEST(
    WeatherClock,
    WeatherChosenInAPauseComesInWithoutFalling
  )
  {
    Player player;
    player.ramp = 2.0f;
    player.Play(30.0);
    EXPECT_EQ(player.clock.Snow(), 1.0f);
    player.paused = true;
    player.Play(5.0);
    const double held = player.clock.Seconds();
    player.kind = WeatherClock::kRain;
    player.Play(30.0);
    EXPECT_EQ(player.clock.Wetness(), 1.0f);
    EXPECT_EQ(player.clock.Snow(), 0.0f);
    EXPECT_GT(player.clock.Falling(), 0.99f);
    EXPECT_EQ(player.clock.Seconds(), held);
  }

  TEST(
    WeatherClock,
    WeatherChosenAndTakenBackInAPauseSettlesToo
  )
  {
    Player player;
    player.ramp = 10.0f;
    player.Play(60.0);
    player.paused = true;
    player.kind = WeatherClock::kRain;
    player.Play(20.0); // the lying snow goes once hardly any falls
    EXPECT_LT(player.clock.Snow(), 0.8f);
    player.kind = WeatherClock::kSnow;
    player.Play(60.0);
    EXPECT_EQ(player.clock.Snow(), 1.0f);
    EXPECT_EQ(player.clock.Wetness(), 0.0f);
  }

  TEST(
    WeatherClock,
    WeatherTurnedOnInAPauseComesInAndThenStands
  )
  {
    Player player;
    player.paused = true;
    player.ramp = 1.0f;
    player.Play(30.0);
    EXPECT_EQ(player.clock.Snow(), 1.0f);
    EXPECT_GT(player.clock.Falling(), 0.98f);
    EXPECT_EQ(player.clock.Seconds(), 0.0);
    const float settled = player.clock.Falling();
    player.Play(30.0);
    EXPECT_EQ(player.clock.Falling(), settled);
  }

  TEST(
    WeatherClock,
    RunsInRealSecondsAtAnyFrameRate
  )
  {
    // Nothing but the wall clock moves it, so a fast game's rain falls no faster.
    Player slow;
    Player fast;
    slow.Play(30.0, 0.1);
    fast.Play(30.0, 0.001);
    EXPECT_NEAR(slow.clock.Seconds(), 30.0, 0.11);
    EXPECT_NEAR(fast.clock.Seconds(), 30.0, 0.11);
    EXPECT_GT(fast.clock.Snow(), 0.2f);
    EXPECT_NEAR(slow.clock.Snow(), fast.clock.Snow(), 0.01f);
  }

  TEST(
    WeatherClock,
    SecondViewOfAFrameMovesNothing
  )
  {
    Player player;
    player.Play(5.0);
    const double seconds = player.clock.Seconds();
    player.clock.Advance(player.now, false, player.kind, player.change, player.ramp);
    EXPECT_EQ(player.clock.Seconds(), seconds);
  }

  /**
   * What a picture shows of the weather: the parts in the air, the dimmed light, the ground.
   */
  [[nodiscard]] std::array<float, 8> Shown(
    const WeatherClock& clock
  )
  {
    return {
      clock.Overcast(),
      clock.Gloom(),
      clock.Rain(),
      clock.Snowing(),
      clock.Storm(),
      clock.RainForce(),
      clock.Wetness(),
      clock.Snow()
    };
  }

  /**
   * The largest change of any part in one frame over `seconds`.
   */
  [[nodiscard]] float LargestStep(
    Player& player,
    const double seconds
  )
  {
    constexpr double kFrame = 1.0 / 60.0;
    float largest = 0.0f;
    std::array<float, 8> last = Shown(player.clock);
    for (double left = seconds; left > 1.0e-9; left -= kFrame) {
      player.Play(kFrame);
      const std::array<float, 8> now = Shown(player.clock);
      for (std::size_t part = 0U; part < now.size(); ++part) {
        largest = std::max(largest, std::fabs(now[part] - last[part]));
      }
      last = now;
    }
    return largest;
  }

  /**
   * Seconds from now until `part` of Shown is at or past `level`, or 1000 when it never is.
   */
  [[nodiscard]] double When(
    Player player,
    const std::size_t part,
    const float level,
    const bool over
  )
  {
    constexpr double kFrame = 1.0 / 60.0;
    for (double at = 0.0; at < 400.0; at += kFrame) {
      const float now = Shown(player.clock)[part];
      if (over ? now >= level : now <= level) {
        return at;
      }
      player.Play(kFrame);
    }
    return 1000.0;
  }

  constexpr std::size_t kAir = 0U;
  constexpr std::size_t kGloom = 1U;
  constexpr std::size_t kDrops = 2U;
  constexpr std::size_t kFlakes = 3U;
  constexpr std::size_t kThunder = 4U;
  constexpr std::size_t kWet = 6U;

  TEST(
    WeatherClock,
    NothingJumpsWhateverComesAfterWhatever
  )
  {
    // The quickest part takes 0.35 of the change, and a smooth curve is 1.5 times as steep in its middle as on average.
    constexpr float kMost = 1.5f / (0.35f * 25.0f) / 60.0f + 1.0e-4f;
    for (int from = WeatherClock::kNone; from <= WeatherClock::kStorm; ++from) {
      for (int to = WeatherClock::kNone; to <= WeatherClock::kStorm; ++to) {
        for (const double turn : {3.0, 9.0, 14.0, 21.0, 60.0}) {
          Player player;
          player.kind = from;
          EXPECT_LE(LargestStep(player, 60.0), kMost) << from;
          player.kind = to;
          EXPECT_LE(LargestStep(player, turn), kMost) << from << " to " << to;
          player.kind = from; // turns round wherever it has got to
          EXPECT_LE(LargestStep(player, 60.0), kMost) << to << " back to " << from << " after " << turn;
        }
      }
    }
  }

  TEST(
    WeatherClock,
    AStormComesAfterTheDarkTheDropsAndMoreOfThem
  )
  {
    Player player;
    player.kind = WeatherClock::kStorm;
    player.ramp = 20.0f;
    player.Play(1.0 / 60.0);
    const double dark = When(player, kGloom, 0.3f, true);
    const double drops = When(player, kDrops, 0.02f, true);
    const double rain = When(player, kDrops, 0.5f, true);
    const double wet = When(player, kWet, 0.1f, true);
    const double thunder = When(player, kThunder, 0.02f, true);
    EXPECT_LT(dark, drops);
    EXPECT_LT(drops, rain);
    EXPECT_LT(rain, wet);
    EXPECT_LT(rain, thunder);
    EXPECT_NEAR(When(player, kThunder, 1.0f, true), 25.0, 0.3); // in full once the change is over
  }

  TEST(
    WeatherClock,
    AStormGoesDropsFirstThenTheDarkThenTheAirThenTheWet
  )
  {
    Player player;
    player.kind = WeatherClock::kStorm;
    player.Play(200.0);
    player.kind = WeatherClock::kNone;
    const double thunder = When(player, kThunder, 0.5f, false);
    const double drops = When(player, kDrops, 0.5f, false);
    const double dark = When(player, kGloom, 0.5f, false);
    const double air = When(player, kAir, 0.5f, false);
    const double dry = When(player, kWet, 0.5f, false);
    EXPECT_LT(thunder, drops);
    EXPECT_LT(drops, dark);
    EXPECT_LT(dark, air);
    EXPECT_LT(air, dry);
    EXPECT_NEAR(When(player, kAir, 0.0f, false), 25.0, 0.3);
    EXPECT_FALSE(player.clock.Gone());
    player.Play(200.0);
    EXPECT_TRUE(player.clock.Gone());
  }

  TEST(
    WeatherClock,
    RainAndSnowFallTogetherWhileOneTurnsToTheOther
  )
  {
    Player player;
    player.kind = WeatherClock::kRain;
    player.Play(60.0);
    player.kind = WeatherClock::kSnow;
    player.Play(6.0);
    EXPECT_GT(player.clock.Rain(), 0.2f);
    EXPECT_GT(player.clock.Snowing(), 0.2f);
    EXPECT_EQ(player.clock.Overcast(), 1.0f); // the sky stays closed
    player.Play(60.0);
    EXPECT_EQ(player.clock.Rain(), 0.0f);
    EXPECT_EQ(player.clock.Snowing(), 1.0f);
    EXPECT_EQ(player.clock.Dimming(), 0.0f);
  }

  TEST(
    WeatherClock,
    EveryKindEndsAsItIsInFull
  )
  {
    for (int kind = WeatherClock::kNone; kind <= WeatherClock::kStorm; ++kind) {
      Player player;
      player.kind = (kind + 1) % 4;
      player.Play(9.0);
      player.kind = kind;
      player.Play(400.0);
      const bool rains = kind == WeatherClock::kRain || kind == WeatherClock::kStorm;
      EXPECT_EQ(player.clock.Overcast(), kind != WeatherClock::kNone ? 1.0f : 0.0f);
      EXPECT_EQ(player.clock.Rain(), rains ? 1.0f : 0.0f);
      EXPECT_EQ(player.clock.Wetness(), rains ? 1.0f : 0.0f);
      EXPECT_EQ(player.clock.Snowing(), kind == WeatherClock::kSnow ? 1.0f : 0.0f);
      EXPECT_EQ(player.clock.Snow(), kind == WeatherClock::kSnow ? 1.0f : 0.0f);
      EXPECT_FLOAT_EQ(player.clock.Dimming(), kind == WeatherClock::kStorm ? 0.22f : rains ? 0.12f : 0.0f);
      EXPECT_FLOAT_EQ(player.clock.RainForce(), kind == WeatherClock::kStorm ? 1.0f : rains ? 0.7f : 0.0f);
      EXPECT_EQ(player.clock.Gone(), kind == WeatherClock::kNone);
    }
  }

  TEST(
    WeatherClock,
    NoSecondsIsAtOnce
  )
  {
    Player player;
    player.change = 0.0f;
    player.ramp = 0.0f;
    player.kind = WeatherClock::kStorm;
    player.Play(2.0 / 60.0);
    EXPECT_EQ(player.clock.Storm(), 1.0f);
    EXPECT_EQ(player.clock.Wetness(), 1.0f);
    player.kind = WeatherClock::kNone;
    player.Play(1.0 / 60.0);
    EXPECT_TRUE(player.clock.Gone());
  }

  TEST(
    WeatherClock,
    WeatherOnItsWayStandsInAPause
  )
  {
    Player player;
    player.kind = WeatherClock::kStorm;
    player.Play(13.0);
    const std::array<float, 8> before = Shown(player.clock);
    const std::array<float, 3> fallen = player.clock.Fallen(false, 60.0f);
    player.paused = true;
    player.Play(30.0);
    EXPECT_EQ(Shown(player.clock), before);
    player.kind = WeatherClock::kSnow; // comes in, but nothing falls
    player.Play(30.0);
    EXPECT_EQ(player.clock.Snowing(), 1.0f);
    EXPECT_EQ(player.clock.Fallen(false, 60.0f), fallen);
  }

  TEST(
    WeatherClock,
    AStormsWindMovesNoDropFromItsPlace
  )
  {
    // An hour into the rain the wind picks up: each frame a drop goes on by its speed then, and no further.
    constexpr float kBox = 97.0f;
    Player player;
    player.kind = WeatherClock::kRain;
    player.Play(3600.0, 0.1);
    player.kind = WeatherClock::kStorm;
    std::array<float, 3> last = player.clock.Fallen(false, kBox);
    for (int frame = 0; frame < 2000; ++frame) {
      player.Play(1.0 / 60.0);
      const std::array<float, 3> now = player.clock.Fallen(false, kBox);
      const std::array<float, 3> speed = player.clock.RainFall();
      for (std::size_t axis = 0U; axis < now.size(); ++axis) {
        float way = now[axis] - last[axis];
        way -= kBox * std::round(way / kBox); // it may have come round the box
        EXPECT_NEAR(way, speed[axis] / 60.0f, 1.0e-3f);
      }
      last = now;
    }
    EXPECT_FLOAT_EQ(player.clock.RainFall()[0], 4.0f);
  }

  TEST(
    WeatherClock,
    DropsComeOneByOneAndFadeIn
  )
  {
    // From none to 30000 in 12.5 seconds: no drop's share of its full strength changes by much in a frame, and a drop
    // that is not drawn shows nothing.
    moho::FallingDrops last = moho::DropsFor(0.0f);
    EXPECT_EQ(last.count, 0U);
    for (int frame = 1; frame <= 750; ++frame) {
      const float at = static_cast<float>(frame) / 750.0f;
      const moho::FallingDrops now = moho::DropsFor(30000.0f * at * at * (3.0f - 2.0f * at));
      EXPECT_GE(now.count, last.count);
      for (std::uint32_t drop = 0U; drop < now.count; drop += 1U + now.count / 200U) {
        const float before = drop < last.count ? moho::DropShows(last, drop) : 0.0f;
        EXPECT_GE(moho::DropShows(now, drop), before);
        EXPECT_LT(moho::DropShows(now, drop) - before, 0.08f) << frame << " " << drop;
      }
      EXPECT_EQ(moho::DropShows(now, now.count), 0.0f);
      last = now;
    }
    // In full they come to what is wanted, the faint ones counted by how much they show.
    float sum = 0.0f;
    for (std::uint32_t drop = 0U; drop < last.count; ++drop) {
      sum += moho::DropShows(last, drop);
    }
    EXPECT_NEAR(sum, 30000.0f, 60.0f);
  }
} // namespace
