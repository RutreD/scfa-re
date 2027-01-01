// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The circles of vision that the fog of war leaves out (ren_FogCover, moho/render/VisionCover.h): what is left has to
// cover every place that all of them do, with the 45 corners they are drawn with and at every moment between two ticks,
// and an army that stands together has to need few.

#include "moho/render/VisionCover.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  struct Place
  {
    float x = 0.0f;
    float y = 0.0f;
  };

  struct Circle
  {
    Place Center;
    float Radius = 0.0f;
  };

  struct Emitter
  {
    Circle mPrevious;
    Circle mCurrent;
  };

  [[nodiscard]] Emitter Still(
    const float x,
    const float z,
    const float radius
  )
  {
    return {{{x, z}, radius}, {{x, z}, radius}};
  }

  [[nodiscard]] std::vector<Emitter> Needed(
    const std::vector<Emitter>& emitters
  )
  {
    moho::VisionCover cover;
    std::vector<Emitter> needed;
    cover.Reduce(emitters, needed);
    return needed;
  }

  /**
   * Whether the place is inside the circle as it is drawn at this moment: 45 corners, the first at angle 0. `grow`
   * makes the circle larger, for places that rounding could put on either side.
   */
  [[nodiscard]] bool Sees(
    const Emitter& emitter,
    const float moment,
    const Place place,
    const float grow
  )
  {
    const auto between = [&](const float from, const float to) {
      return from + (to - from) * moment;
    };
    const float x = place.x - between(emitter.mPrevious.Center.x, emitter.mCurrent.Center.x);
    const float z = place.y - between(emitter.mPrevious.Center.y, emitter.mCurrent.Center.y);
    const float radius = between(emitter.mPrevious.Radius, emitter.mCurrent.Radius) + grow;
    constexpr float kStep = 6.2831853f / 45.0f;
    const float angle = std::atan2(z, x);
    const float side = (std::floor(angle / kStep) + 0.5f) * kStep; // the middle of the edge it is behind
    return x * std::cos(side) + z * std::sin(side) <= radius * std::cos(0.5f * kStep);
  }

  [[nodiscard]] bool AnySees(
    const std::vector<Emitter>& emitters,
    const float moment,
    const Place place,
    const float grow
  )
  {
    for (const Emitter& emitter : emitters) {
      if (Sees(emitter, moment, place, grow)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Places all over the emitters' area, most of them near a circle's edge, where a circle too few would show.
   */
  void ExpectSameSight(
    const std::vector<Emitter>& emitters,
    const std::vector<Emitter>& needed,
    std::mt19937& random
  )
  {
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    for (int sample = 0; sample < 4000; ++sample) {
      const Emitter& at = emitters[random() % emitters.size()];
      const float moment = sample % 4 == 0 ? 0.0f : sample % 4 == 1 ? 1.0f : share(random);
      const float angle = share(random) * 6.2831853f;
      const float away = at.mCurrent.Radius * (0.9f + 0.1f * share(random));
      const Place place{
        at.mPrevious.Center.x + (at.mCurrent.Center.x - at.mPrevious.Center.x) * moment + away * std::cos(angle),
        at.mPrevious.Center.y + (at.mCurrent.Center.y - at.mPrevious.Center.y) * moment + away * std::sin(angle)
      };
      if (AnySees(emitters, moment, place, 0.0f)) {
        ASSERT_TRUE(AnySees(needed, moment, place, 0.002f))
          << place.x << ", " << place.y << " at " << moment << " with " << needed.size() << " of " << emitters.size();
      }
    }
  }

  /**
   * The part of the map the camera's box holds, and whether the emitter's circle meets it, as the shader asks.
   */
  struct Box
  {
    Place center;
    Place extent;
  };

  [[nodiscard]] bool Meets(
    const Emitter& emitter,
    const float moment,
    const Box& box,
    const float margin
  )
  {
    const auto between = [&](const float from, const float to) {
      return from + (to - from) * moment;
    };
    const float x = std::abs(between(emitter.mPrevious.Center.x, emitter.mCurrent.Center.x) - box.center.x);
    const float z = std::abs(between(emitter.mPrevious.Center.y, emitter.mCurrent.Center.y) - box.center.y);
    const float outX = std::fmax(x - box.extent.x - margin, 0.0f);
    const float outZ = std::fmax(z - box.extent.y - margin, 0.0f);
    return std::sqrt(outX * outX + outZ * outZ) <= between(emitter.mPrevious.Radius, emitter.mCurrent.Radius);
  }

  TEST(
    VisionCover,
    AnArmyThatStandsTogetherNeedsFewCircles
  )
  {
    std::vector<Emitter> army;
    for (int unit = 0; unit < 600; ++unit) {
      const float radius = 18.0f + static_cast<float>(unit % 5) * 2.0f;
      army.push_back(Still(4.0f * static_cast<float>(unit % 30), 4.0f * static_cast<float>(unit / 30), radius));
    }
    const std::vector<Emitter> needed = Needed(army);
    EXPECT_LT(needed.size(), army.size() / 4U); // those at the army's rim, and a few within
    std::mt19937 random(1U);
    ExpectSameSight(army, needed, random);
  }

  TEST(
    VisionCover,
    WhatIsLeftSeesAllThatTheWholeSetDoes
  )
  {
    std::mt19937 random(7U);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    for (int round = 0; round < 60; ++round) {
      const float side = 40.0f + 400.0f * share(random);
      const float speed = round % 3 == 0 ? 0.0f : 6.0f * share(random);
      std::vector<Emitter> emitters;
      for (int unit = 0; unit < 20 + round * 5; ++unit) {
        const Circle from{{side * share(random), side * share(random)}, 1.0f + 40.0f * share(random)};
        Emitter emitter{from, from};
        emitter.mCurrent.Center.x += speed * (share(random) - 0.5f);
        emitter.mCurrent.Center.y += speed * (share(random) - 0.5f);
        emitter.mCurrent.Radius += round % 2 == 0 ? 0.0f : share(random);
        emitters.push_back(emitter);
      }
      if (round % 5 == 0) {
        emitters.push_back(Still(4000.0f, -300.0f, 30.0f)); // far off: the cells are larger
      }
      const std::vector<Emitter> needed = Needed(emitters);
      EXPECT_LE(needed.size(), emitters.size());
      ExpectSameSight(emitters, needed, random);
      if (HasFatalFailure()) {
        return;
      }
    }
  }

  /**
   * A tall unit's top at the screen's edge is outside the box of the ground in view. What a circle that meets the box
   * showed there, one of those left has to show, and it has to meet the box that `BoxMargin` widens.
   */
  TEST(
    VisionCover,
    WhatIsLeftIsDrawnAtTheEdgeOfTheView
  )
  {
    std::mt19937 random(11U);
    std::uniform_real_distribution<float> share(0.0f, 1.0f);
    int withoutMargin = 0;
    for (int round = 0; round < 40; ++round) {
      std::vector<Emitter> emitters;
      for (int unit = 0; unit < 300; ++unit) {
        const Circle from{{200.0f * share(random), 200.0f * share(random)}, 15.0f + 25.0f * share(random)};
        Emitter emitter{from, from};
        emitter.mCurrent.Center.x += 4.0f * (share(random) - 0.5f);
        emitters.push_back(emitter);
      }
      moho::VisionCover cover;
      std::vector<Emitter> needed;
      cover.Reduce(emitters, needed);
      ASSERT_LT(needed.size(), emitters.size());
      const Box box{{100.0f, 100.0f}, {20.0f + 30.0f * share(random), 20.0f + 30.0f * share(random)}};
      for (int sample = 0; sample < 2000; ++sample) {
        const float moment = share(random);
        const Place place{200.0f * share(random), 200.0f * share(random)};
        const auto shown = [&](const std::vector<Emitter>& circles, const float margin, const float grow) {
          for (const Emitter& emitter : circles) {
            if (Meets(emitter, moment, box, margin) && Sees(emitter, moment, place, grow)) {
              return true;
            }
          }
          return false;
        };
        if (!shown(emitters, 0.0f, 0.0f)) {
          continue;
        }
        ASSERT_TRUE(shown(needed, cover.BoxMargin(), 0.002f)) << place.x << ", " << place.y << " at " << moment;
        withoutMargin += shown(needed, 0.0f, 0.002f) ? 0 : 1;
      }
    }
    EXPECT_GT(withoutMargin, 0) << "the places don't try the margin";
  }

  /**
   * Nothing is left out, so nothing more is drawn.
   */
  TEST(
    VisionCover,
    TheViewStaysAsItIsWhereAllCirclesAreKept
  )
  {
    moho::VisionCover cover;
    std::vector<Emitter> needed;
    cover.Reduce(std::vector<Emitter>{Still(0.0f, 0.0f, 20.0f), Still(100.0f, 0.0f, 20.0f)}, needed);
    EXPECT_EQ(needed.size(), 2U);
    EXPECT_EQ(cover.BoxMargin(), 0.0f);
  }

  TEST(
    VisionCover,
    CirclesApartAllStay
  )
  {
    std::vector<Emitter> emitters;
    for (int unit = 0; unit < 50; ++unit) {
      emitters.push_back(Still(30.0f * static_cast<float>(unit % 10), 30.0f * static_cast<float>(unit / 10), 20.0f));
    }
    EXPECT_EQ(Needed(emitters).size(), emitters.size());
  }

  TEST(
    VisionCover,
    OneOfTwoAtTheSamePlaceIsEnough
  )
  {
    EXPECT_EQ(Needed({Still(100.0f, 100.0f, 25.0f), Still(100.0f, 100.0f, 20.0f)}).size(), 1U);
    // At the same place and of the same size, neither covers the other's rim for sure: both may stay.
    EXPECT_GE(Needed({Still(100.0f, 100.0f, 20.0f), Still(100.0f, 100.0f, 20.0f)}).size(), 1U);
  }

  /**
   * Two that change places cover a third at both ticks, and both are elsewhere between them.
   */
  TEST(
    VisionCover,
    AMomentBetweenTheTicksCounts
  )
  {
    const Circle left{{0.0f, 0.0f}, 20.0f};
    const Circle right{{60.0f, 0.0f}, 20.0f};
    const Emitter third = Still(0.0f, 0.0f, 10.0f);
    const std::vector<Emitter> needed = Needed({{left, right}, {right, left}, third});
    ASSERT_EQ(needed.size(), 3U);
    EXPECT_TRUE(AnySees(needed, 0.5f, {0.0f, 0.0f}, 0.0f));
  }

  TEST(
    VisionCover,
    NothingIsLeftOutWhereAPlaceIsNoNumber
  )
  {
    EXPECT_TRUE(Needed({}).empty());
    EXPECT_EQ(Needed({Still(5.0f, 5.0f, 20.0f)}).size(), 1U);
    const float none = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(Needed({Still(5.0f, 5.0f, 20.0f), Still(5.0f, 5.0f, 10.0f), Still(none, 5.0f, 20.0f)}).size(), 3U);
  }

  TEST(
    VisionCover,
    StackedAndIdenticallyMovingCirclesCollapseToOne
  )
  {
    std::vector<Emitter> stacked(1000U, Still(512.0f, 512.0f, 26.0f));
    EXPECT_EQ(Needed(stacked).size(), 1U);

    const Emitter moving{{{512.0f, 512.0f}, 26.0f}, {{514.0f, 512.0f}, 26.0f}};
    std::vector<Emitter> swarm(1000U, moving);
    EXPECT_EQ(Needed(swarm).size(), 1U);

    const Emitter larger{{{512.0f, 512.0f}, 27.0f}, {{514.0f, 512.0f}, 27.0f}};
    const Emitter shifted{{{512.5f, 512.0f}, 26.0f}, {{514.5f, 512.0f}, 26.0f}};
    EXPECT_EQ(Needed({larger, shifted}).size(), 1U);

    // Equal-radius circles offset by 0.5 units cannot cover each other: both must remain.
    EXPECT_EQ(Needed({moving, shifted}).size(), 2U);
  }

  TEST(
    VisionCover,
    ClusterMergeCollapsesJitteredMovingSwarmWithoutHidingSight
  )
  {
    std::mt19937 random(42U);
    std::uniform_real_distribution<float> jitter(-0.5f, 0.5f);
    std::vector<Emitter> swarm;
    swarm.reserve(500U);
    for (int i = 0; i < 500; ++i) {
      const float x = 512.0f + jitter(random);
      const float z = 512.0f + jitter(random);
      swarm.push_back({{{x, z}, 26.0f}, {{x + 2.0f, z + jitter(random) * 0.2f}, 26.0f}});
    }
    moho::VisionCover cover;
    std::vector<Emitter> merged;
    cover.Reduce(swarm, merged, 1.5f);
    EXPECT_LE(merged.size(), 4U);

    // Every original 45-gon's inscribed rim must still be covered at t=0, t=0.5, and t=1.
    constexpr int kRimSamples = 16;
    const float kInscribed = std::cos(3.14159265f / 45.0f);
    for (const Emitter& orig : swarm) {
      for (const float t : {0.0f, 0.5f, 1.0f}) {
        const auto interp = [&](const float c0, const float c1) {
          return c0 + (c1 - c0) * t;
        };
        const float cx = interp(orig.mPrevious.Center.x, orig.mCurrent.Center.x);
        const float cz = interp(orig.mPrevious.Center.y, orig.mCurrent.Center.y);
        const float r = interp(orig.mPrevious.Radius, orig.mCurrent.Radius) * kInscribed;
        for (int s = 0; s < kRimSamples; ++s) {
          const float angle = (2.0f * 3.14159265f * static_cast<float>(s)) / static_cast<float>(kRimSamples);
          const Place rim{cx + std::cos(angle) * r, cz + std::sin(angle) * r};
          ASSERT_TRUE(AnySees(merged, t, rim, 0.002f));
        }
      }
    }
    for (const Emitter& out : merged) {
      EXPECT_LE(out.mPrevious.Radius, 27.31f);
      EXPECT_LE(out.mCurrent.Radius, 27.31f);
    }

    // Small-vision units must be capped at 5% growth (6.0 * 1.05 = 6.30), not full mergeEps (1.5).
    std::vector<Emitter> smallMerged;
    cover.Reduce({Still(100.0f, 100.0f, 6.0f), Still(100.6f, 100.0f, 6.0f)}, smallMerged, 1.5f);
    EXPECT_EQ(smallMerged.size(), 2U);
    EXPECT_LE(smallMerged[0].mPrevious.Radius, 6.301f);

    // Diverging trajectories (close at t=0, far at t=1) must not merge.
    std::vector<Emitter> diverging;
    cover.Reduce(
      {{{{100.0f, 100.0f}, 26.0f}, {{100.0f, 100.0f}, 26.0f}}, {{{100.1f, 100.0f}, 26.0f}, {{106.0f, 100.0f}, 26.0f}}},
      diverging,
      1.5f
    );
    EXPECT_EQ(diverging.size(), 2U);

    // 45-gon edge normal: offset by 1.0 with dr=1.0 protrudes past the flat edge and must not be dropped at eps=0.
    std::vector<Emitter> polygonEdge;
    cover.Reduce({Still(100.0f, 100.0f, 27.0f), Still(101.0f, 100.0f, 26.0f)}, polygonEdge, 0.0f);
    EXPECT_EQ(polygonEdge.size(), 2U);

    // Negative, NaN, and +Inf mergeEps must fall back safely to exact mode (0.0).
    for (const float badEps :
         {-1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      std::vector<Emitter> safe;
      cover.Reduce({Still(100.0f, 100.0f, 26.0f), Still(100.5f, 100.0f, 26.0f)}, safe, badEps);
      EXPECT_EQ(safe.size(), 2U);
    }
  }
} // namespace
