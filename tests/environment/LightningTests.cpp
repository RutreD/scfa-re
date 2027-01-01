// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A storm's lightning (src/moho/render/lightning/LightningModel.h): the same strikes for every player whatever the
// frame rate, none in a pause or after a jump, no strobe in a fast replay, and bolts that end on the ground.

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/lightning/LightningModel.h"

namespace
{
  using moho::lightning::GlowAt;
  using moho::lightning::Point;
  using moho::lightning::Storm;
  using moho::lightning::Strike;
  using moho::lightning::View;

  constexpr std::uint32_t kSeed = 4242U;

  View Middle(
    const float zoom = 150.0f
  )
  {
    return {256.0f, 256.0f, zoom, 512.0f, 512.0f};
  }

  /**
   * Runs a storm and gathers its strikes by seed.
   */
  struct Sky
  {
    Storm storm;
    double game = 100.0;
    std::map<std::uint32_t, Strike> seen;
    int started = 0;

    void Play(
      const double seconds,
      const View& view,
      const double frame = 1.0 / 60.0,
      const double speed = 1.0
    )
    {
      const int frames = static_cast<int>(std::lround(seconds / frame));
      for (int k = 0; k < frames; ++k) {
        game += frame * speed;
        storm.Advance(static_cast<float>(frame), game);
        storm.Watch(kSeed, view);
        for (std::size_t i = 0U; i < moho::lightning::kMaxStrikes; ++i) {
          if (storm.Alight(i) && seen.emplace(storm.Strikes()[i].seed, storm.Strikes()[i]).second) {
            ++started;
          }
        }
      }
    }
  };

  TEST(
    Lightning,
    StrikesAViewEveryFewSeconds
  )
  {
    for (const float zoom : {80.0f, 150.0f, 400.0f}) {
      Sky sky;
      sky.Play(300.0, Middle(zoom));
      EXPECT_GT(sky.started, 20) << zoom; // one in 15 seconds at least
      EXPECT_LT(sky.started, 200) << zoom;
    }
  }

  TEST(
    Lightning,
    IsTheSameAtAnyFrameRate
  )
  {
    Sky slow;
    Sky fast;
    slow.Play(120.0, Middle(), 1.0 / 20.0);
    fast.Play(120.0, Middle(), 1.0 / 240.0);
    int shared = 0;
    for (const auto& [seed, strike] : slow.seen) {
      const auto same = fast.seen.find(seed);
      if (same != fast.seen.end()) {
        ++shared;
        EXPECT_EQ(same->second.x, strike.x);
        EXPECT_EQ(same->second.z, strike.z);
        EXPECT_EQ(same->second.toGround, strike.toGround);
      }
    }
    // The shortest wait between two strikes is on the wall clock, so a rare one may be left out on one side.
    EXPECT_GE(shared * 10, slow.started * 9);
    EXPECT_GE(shared * 10, fast.started * 9);
  }

  TEST(
    Lightning,
    TwoPlayersSeeAStrikeAtTheSamePlaceAndMoment
  )
  {
    // Two games that run on, one camera close and one far out: each leaves out some that the other has, but a strike
    // that both show is the same one.
    Sky close;
    Sky far;
    std::map<std::uint32_t, Strike> seen;
    int both = 0;
    for (int frame = 0; frame < 60 * 900; ++frame) {
      close.Play(1.0 / 60.0, Middle(100.0f));
      far.Play(1.0 / 60.0, Middle(420.0f));
      for (std::size_t i = 0U; i < moho::lightning::kMaxStrikes; ++i) {
        if (close.storm.Alight(i)) {
          seen.emplace(close.storm.Strikes()[i].seed, close.storm.Strikes()[i]);
        }
      }
      for (std::size_t i = 0U; i < moho::lightning::kMaxStrikes; ++i) {
        const Strike& strike = far.storm.Strikes()[i];
        const auto same = far.storm.Alight(i) ? seen.find(strike.seed) : seen.end();
        if (same != seen.end()) {
          ++both;
          EXPECT_EQ(same->second.due, strike.due);
          EXPECT_EQ(same->second.x, strike.x);
          EXPECT_EQ(same->second.z, strike.z);
          EXPECT_EQ(same->second.toGround, strike.toGround);
        }
      }
    }
    EXPECT_GT(both, 0);
  }

  TEST(
    Lightning,
    AWiderViewShowsStrikesTheCloseOneHas
  )
  {
    // Without the shortest wait in the way: every strike of the wide view that is near is one the close view knows.
    std::set<std::uint32_t> close;
    std::vector<Strike> wide;
    for (double at = 0.0; at < 400.0; at += 0.05) {
      Storm a;
      Storm b;
      a.Advance(1.0f, at);
      a.Advance(0.05f, at + 0.05);
      a.Watch(kSeed, Middle(100.0f));
      b.Advance(1.0f, at);
      b.Advance(0.05f, at + 0.05);
      b.Watch(kSeed, Middle(420.0f));
      for (std::size_t i = 0U; i < moho::lightning::kMaxStrikes; ++i) {
        if (a.Alight(i)) {
          close.insert(a.Strikes()[i].seed);
        }
        if (
          b.Alight(i) && std::fabs(b.Strikes()[i].x - 256.0f) < 120.0f && std::fabs(b.Strikes()[i].z - 256.0f) < 120.0f
        ) {
          wide.push_back(b.Strikes()[i]);
        }
      }
    }
    ASSERT_GT(wide.size(), 3U);
    std::size_t known = 0U;
    for (const Strike& strike : wide) {
      known += close.count(strike.seed);
    }
    EXPECT_GE(known * 10U, wide.size() * 9U);
  }

  TEST(
    Lightning,
    NoneBeginsInAPauseAndTheLastFadesOut
  )
  {
    Sky sky;
    while (!sky.storm.AnyAlight()) {
      ASSERT_LT(sky.game, 400.0);
      sky.Play(1.0 / 60.0, Middle());
    }
    const int before = sky.started;
    sky.Play(60.0, Middle(), 1.0 / 60.0, 0.0);
    EXPECT_EQ(sky.started, before);
    EXPECT_FALSE(sky.storm.AnyAlight());
  }

  TEST(
    Lightning,
    AJumpInTimeBringsNoBurst
  )
  {
    Sky sky;
    sky.Play(1.0 / 60.0, Middle());
    sky.game = 5000.0;
    const int before = sky.started;
    sky.Play(1.0 / 60.0, Middle());
    EXPECT_EQ(sky.started, before);
    sky.game = 50.0; // and back
    sky.Play(1.0 / 60.0, Middle());
    EXPECT_EQ(sky.started, before);
  }

  TEST(
    Lightning,
    AFastReplayIsNoStrobe
  )
  {
    // At fifty times the speed: no more than one strike in kShortestGap seconds of the player's own time.
    Sky sky;
    sky.Play(30.0, Middle(), 1.0 / 60.0, 50.0);
    EXPECT_LE(sky.started, static_cast<int>(30.0f / moho::lightning::kShortestGap) + 1);
  }

  TEST(
    Lightning,
    TheWholePictureRisesOnceAndFades
  )
  {
    // The bolt flickers; the light over the whole picture must not, nor the land's by more than a trace.
    for (std::uint32_t seed = 1U; seed < 200U; ++seed) {
      Strike strike;
      strike.seed = seed * 7919U;
      strike.toGround = seed % 3U != 0U;
      float last = 0.0f;
      float lowestLand = 1.0f; // since its peak
      bool falling = false;
      for (float age = 0.0f; age < 1.3f; age += 1.0f / 240.0f) {
        strike.age = age;
        const auto glow = GlowAt(strike);
        for (const float part : {glow.bolt, glow.ground, glow.sky, glow.reach}) {
          EXPECT_GE(part, 0.0f);
          EXPECT_LE(part, 1.0f);
        }
        if (falling) {
          EXPECT_LE(glow.sky, last + 1.0e-5f) << seed << " at " << age;
        }
        falling = falling || glow.sky < last - 1.0e-5f;
        if (falling) {
          EXPECT_LE(glow.ground, lowestLand + 0.1f) << seed << " at " << age;
          lowestLand = std::min(lowestLand, glow.ground);
        }
        last = glow.sky;
      }
      EXPECT_EQ(last, 0.0f);
    }
  }

  TEST(
    Lightning,
    AFarStrikeLightsThePictureLess
  )
  {
    Sky sky;
    while (sky.storm.SkyLight(Middle()) < 0.2f) {
      ASSERT_LT(sky.game, 700.0);
      sky.Play(1.0 / 60.0, Middle());
    }
    View away = Middle();
    away.x += 5000.0f;
    EXPECT_LT(sky.storm.SkyLight(away), 0.1f * sky.storm.SkyLight(Middle()));
  }

  TEST(
    Lightning,
    ABoltReachesTheGroundAndFitsItsBuffer
  )
  {
    std::vector<Point> points;
    for (std::uint32_t seed = 0U; seed < 2000U; ++seed) {
      moho::lightning::BuildBolt(seed * 2654435761U, 100.0f, 20.0f, 200.0f, points);
      ASSERT_LE(points.size(), moho::lightning::kMaxPoints);
      ASSERT_GT(points.size(), 70U);
      EXPECT_EQ(points.back().last, 1.0f);
      // the channel is the first run: from the cloud down to the place it hits
      std::size_t end = 0U;
      while (points[end].last < 0.5f) {
        ++end;
      }
      EXPECT_GT(points[0].position[1], 100.0f);
      EXPECT_FLOAT_EQ(points[end].position[0], 100.0f);
      EXPECT_FLOAT_EQ(points[end].position[1], 20.0f);
      EXPECT_FLOAT_EQ(points[end].position[2], 200.0f);
      EXPECT_EQ(points[end].reach, 1.0f);
      for (const Point& point : points) {
        EXPECT_TRUE(std::isfinite(point.position[0] + point.position[1] + point.position[2]));
        EXPECT_GT(point.position[1], 19.0f); // no branch goes under the ground
        EXPECT_GT(point.halfWidth, 0.0f);
      }
    }
  }

  TEST(
    Lightning,
    ABoltIsTheSameForItsSeed
  )
  {
    std::vector<Point> first;
    std::vector<Point> second;
    moho::lightning::BuildBolt(77U, 10.0f, 5.0f, 10.0f, first);
    moho::lightning::BuildBolt(77U, 10.0f, 5.0f, 10.0f, second);
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t k = 0U; k < first.size(); ++k) {
      EXPECT_EQ(first[k].position[0], second[k].position[0]);
      EXPECT_EQ(first[k].position[1], second[k].position[1]);
      EXPECT_EQ(first[k].position[2], second[k].position[2]);
    }
  }
} // namespace
