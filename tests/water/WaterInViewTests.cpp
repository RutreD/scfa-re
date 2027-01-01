// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which views can show water (src/moho/terrain/water/WaterInView.h) and when the waves rest (WaterRest.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "moho/terrain/water/WaterInView.h"
#include "moho/terrain/water/WaterRest.h"
#include "moho/terrain/water/WaterWaves.h"

namespace
{
  using moho::water::WaterRest;
  using moho::water::WaterSight;
  using Point = std::array<float, 3>;

  constexpr float kLevel = 20.0f;

  float Dot(
    const Point& a,
    const Point& b
  )
  {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  }

  /**
   * Heights at whole units, and the lowest of each tile, as a map keeps them: with the samples on its far edges.
   */
  struct Ground
  {
    int width = 200;
    int height = 136;
    std::vector<float> samples;

    explicit Ground(
      const float all
    )
      : samples(static_cast<std::size_t>(width + 1) * (height + 1), all)
    {}

    float& At(
      const int x,
      const int z
    )
    {
      return samples[static_cast<std::size_t>(z * (width + 1) + x)];
    }

    void Fill(
      const int x0,
      const int z0,
      const int x1,
      const int z1,
      const float to
    )
    {
      for (int z = std::max(z0, 0); z <= std::min(z1, height); ++z) {
        for (int x = std::max(x0, 0); x <= std::min(x1, width); ++x) {
          At(x, z) = to;
        }
      }
    }

    [[nodiscard]] float Lowest(
      const int tier,
      const int x,
      const int z
    ) const
    {
      float lowest = 1000.0f;
      for (int j = z << tier; j <= std::min((z + 1) << tier, height); ++j) {
        for (int i = x << tier; i <= std::min((x + 1) << tier, width); ++i) {
          lowest = std::min(lowest, samples[static_cast<std::size_t>(j * (width + 1) + i)]);
        }
      }
      return lowest;
    }
  };

  /**
   * A camera over `at`, looking down by `pitch` along `heading`: 65 degrees wide, 16 to 9.
   */
  struct View
  {
    Point eye{};
    Point ahead{};
    Point right{};
    Point up{};
    float wide = std::tan(0.5f * 65.0f * 0.0174533f);
    float tall = wide * 9.0f / 16.0f;

    View(
      const Point& at,
      const float distance,
      const float pitch,
      const float heading
    )
    {
      const float cp = std::cos(pitch);
      const float sp = std::sin(pitch);
      const float ch = std::cos(heading);
      const float sh = std::sin(heading);
      ahead = {cp * sh, -sp, cp * ch};
      right = {ch, 0.0f, -sh};
      up = {sp * sh, cp, sp * ch};
      for (int i = 0; i < 3; ++i) {
        eye[i] = at[i] - distance * ahead[i];
      }
    }

    [[nodiscard]] bool Shows(
      const Point& p
    ) const
    {
      const Point to{p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
      const float depth = Dot(to, ahead);
      return depth > 0.1f && std::fabs(Dot(to, right)) <= depth * wide && std::fabs(Dot(to, up)) <= depth * tall;
    }

    /**
     * Whether no side of the view has the whole box behind it, as the engine asks its camera.
     */
    [[nodiscard]] bool Reaches(
      const Point& low,
      const Point& high
    ) const
    {
      for (int side = 0; side < 5; ++side) {
        Point in = ahead;
        for (int i = 0; i < 3 && side < 4; ++i) {
          const Point& across = side < 2 ? right : up;
          in[i] = ahead[i] * (side < 2 ? wide : tall) + ((side & 1) != 0 ? across[i] : -across[i]);
        }
        float best = -Dot(in, eye);
        for (int i = 0; i < 3; ++i) {
          best += in[i] * (in[i] > 0.0f ? high[i] : low[i]);
        }
        if (best < 0.0f) {
          return false;
        }
      }
      return true;
    }

    /**
     * As WaterInView makes it, for waves that lift the surface by `lift`.
     */
    [[nodiscard]] WaterSight Narrow(
      const float lift
    ) const
    {
      WaterSight sight;
      sight.level = kLevel;
      sight.wet = kLevel + 0.02f;
      for (int i = 0; i < 3; ++i) {
        sight.eye[i] = eye[i];
        sight.across[i] = 2.0f * wide * ahead[i];
      }
      sight.across[3] = -2.0f * wide * Dot(ahead, eye);
      sight.lift = lift + 0.05f;
      sight.spread = 2.75f;
      sight.groundCell = 0.002f;
      sight.surfaceCell =
        lift > 0.0f ? moho::water::kSurfaceGridMargin / static_cast<float>(moho::water::kSurfaceGridCells) : 0.0f;
      sight.smallestShare = 1.0f / 64.0f;
      return sight;
    }

    [[nodiscard]] WaterSight Wide() const
    {
      WaterSight sight = Narrow(0.0f);
      sight.wet = kLevel + moho::water::kWetMargin;
      sight.lift = moho::water::kWaveReach;
      sight.spread = moho::water::kWaveReach;
      sight.groundCell = 0.0f;
      sight.smallest = 3;
      sight.smallestShare = 0.0f;
      return sight;
    }

    [[nodiscard]] bool Finds(
      const Ground& ground,
      const WaterSight& sight
    ) const
    {
      return moho::water::AnyWaterSeen(sight, [&ground](const int tier, const int x, const int z) {
        return ground.Lowest(tier, x, z);
      }, [this](const float x0, const float y0, const float z0, const float x1, const float y1, const float z1) {
        return Reaches({x0, y0, z0}, {x1, y1, z1});
      }, ground.width, ground.height, 8);
    }

    /**
     * Where the ray through a place on the screen (-1 to 1 across and up) meets the water's level; false over it.
     */
    [[nodiscard]] bool OnWater(
      const float x,
      const float y,
      Point& at
    ) const
    {
      Point ray{};
      for (int i = 0; i < 3; ++i) {
        ray[i] = ahead[i] + right[i] * wide * x + up[i] * tall * y;
      }
      if (ray[1] > -1.0e-3f) {
        return false;
      }
      const float t = (kLevel - eye[1]) / ray[1];
      at = {eye[0] + t * ray[0], kLevel, eye[2] + t * ray[2]};
      return true;
    }
  };

  constexpr float kStraightOn = 1.0f; // the usual camera's pitch

  TEST(
    WaterInView,
    LowLandWithoutWaterIsLeftOut
  )
  {
    // Sand half a unit over the water, as wide as the map, with a lake well outside the view.
    Ground sand(kLevel + 0.5f);
    sand.Fill(0, 0, 20, 20, kLevel - 3.0f);
    const View view({130.0f, kLevel, 80.0f}, 50.0f, kStraightOn, 0.0f);
    EXPECT_FALSE(view.Finds(sand, view.Narrow(3.0f)));
    EXPECT_TRUE(view.Finds(sand, view.Wide())); // what the wide check can't rule out
  }

  TEST(
    WaterInView,
    WaterAtTheEdgeOfTheViewCounts
  )
  {
    const View view({100.0f, kLevel, 60.0f}, 50.0f, kStraightOn, 0.0f);
    // One sample of water that a corner or a side of the screen just shows, in land a unit higher.
    for (const auto& [x, y] : {std::pair{0.97f, 0.0f}, {-0.97f, 0.0f}, {0.0f, 0.97f}, {0.0f, -0.97f}, {0.95f, 0.95f}}) {
      Point at{};
      ASSERT_TRUE(view.OnWater(x, y, at));
      Ground land(kLevel + 1.0f);
      land.At(static_cast<int>(std::lround(at[0])), static_cast<int>(std::lround(at[2]))) = kLevel - 0.5f;
      EXPECT_TRUE(view.Finds(land, view.Narrow(3.0f))) << x << " " << y;
      EXPECT_TRUE(view.Finds(land, view.Narrow(0.0f))) << x << " " << y;
    }
  }

  TEST(
    WaterInView,
    AWaveThatReachesIntoTheViewCounts
  )
  {
    // Seen flat, water just under the lower edge of the screen: its crests stand up into the picture.
    const View view({100.0f, kLevel, 60.0f}, 30.0f, 0.5f, 0.0f);
    Point at{};
    ASSERT_TRUE(view.OnWater(0.0f, -1.0f, at));
    const int row = static_cast<int>(std::floor(at[2])) - 1;
    ASSERT_FALSE(view.Shows({100.0f, kLevel, static_cast<float>(row)}));
    ASSERT_TRUE(view.Shows({100.0f, kLevel + 3.0f, static_cast<float>(row)}));
    Ground land(kLevel + 1.0f);
    land.Fill(90, row - 3, 110, row, kLevel - 2.0f);
    EXPECT_TRUE(view.Finds(land, view.Narrow(3.0f)));
  }

  TEST(
    WaterInView,
    WaterBehindAHillCounts
  )
  {
    // The check knows the ground's heights but not what hides what: it says yes.
    Ground land(kLevel + 1.0f);
    land.Fill(0, 70, 200, 74, kLevel + 40.0f);
    land.Fill(80, 80, 120, 100, kLevel - 2.0f);
    const View view({100.0f, kLevel, 70.0f}, 60.0f, 0.6f, 0.0f);
    EXPECT_TRUE(view.Finds(land, view.Narrow(3.0f)));
  }

  TEST(
    WaterInView,
    NoWaterThatAViewShowsIsMissed
  )
  {
    std::mt19937 random(11U);
    const auto pick = [&random](const float from, const float to) {
      return std::uniform_real_distribution<float>(from, to)(random);
    };
    int shown = 0;
    int narrowLeft = 0;
    int wideLeft = 0;
    for (int round = 0; round < 40; ++round) {
      Ground map(kLevel + pick(0.1f, 6.0f));
      for (int lake = 0; lake < 3; ++lake) {
        const int x = static_cast<int>(pick(0.0f, 190.0f));
        const int z = static_cast<int>(pick(0.0f, 126.0f));
        map.Fill(
          x,
          z,
          x + static_cast<int>(pick(0.0f, 14.0f)),
          z + static_cast<int>(pick(0.0f, 9.0f)),
          kLevel - pick(0.1f, 9.0f)
        );
      }
      for (int turn = 0; turn < 40; ++turn) {
        const View view(
          {pick(-10.0f, 210.0f), kLevel + pick(0.0f, 10.0f), pick(-10.0f, 146.0f)},
          pick(8.0f, 160.0f),
          pick(0.25f, 1.55f),
          pick(0.0f, 6.28f)
        );
        const float lift = pick(0.0f, 1.0f) < 0.3f ? 0.0f : pick(0.5f, 4.0f);
        // Seen: any point the lifted surface can take over a sample under water, or half a unit beside it.
        bool wet = false;
        for (int z = 0; z <= map.height && !wet; ++z) {
          for (int x = 0; x <= map.width && !wet; ++x) {
            for (int part = 0; part < 15 && !wet && map.At(x, z) < kLevel; ++part) {
              const float side = part % 5 == 1 ? 0.5f : part % 5 == 2 ? -0.5f : 0.0f;
              const float along = part % 5 == 3 ? 0.5f : part % 5 == 4 ? -0.5f : 0.0f;
              wet = view.Shows(
                {static_cast<float>(x) + side,
                 kLevel + lift * static_cast<float>(part / 5 - 1),
                 static_cast<float>(z) + along}
              );
            }
          }
        }
        const bool narrow = view.Finds(map, view.Narrow(lift));
        const bool wide = view.Finds(map, view.Wide());
        ASSERT_TRUE(narrow || !wet) << round << " " << turn;
        ASSERT_TRUE(wide || !narrow || !wet) << round << " " << turn;
        shown += wet ? 1 : 0;
        narrowLeft += narrow ? 0 : 1;
        wideLeft += wide ? 0 : 1;
      }
    }
    std::printf("1600 views: %d show water, left out %d (the wide check %d)\n", shown, narrowLeft, wideLeft);
    EXPECT_GT(shown, 300);
    EXPECT_GT(narrowLeft, 2 * wideLeft);
    EXPECT_GT(narrowLeft, 300);
  }

  TEST(
    WaterInView,
    AStepOfTheSurfaceGridStaysWithinTheSpread
  )
  {
    // From a vertex over water the drawn surface slopes down to the next one, which can stand ashore.
    constexpr int kCells = moho::water::kSurfaceGridCells;
    constexpr float kMargin = moho::water::kSurfaceGridMargin;
    int compared = 0;
    for (const float pitch : {0.2f, 0.35f, 0.6f, 1.0f, 1.5f}) {
      for (const float distance : {15.0f, 60.0f, 300.0f}) {
        const View view({1000.0f, kLevel, 1000.0f}, distance, pitch, 0.7f);
        const WaterSight sight = view.Narrow(3.0f);
        const auto vertex = [&](const int column, const int row, Point& at) {
          const float u = 2.0f * static_cast<float>(column) / static_cast<float>(kCells) - 1.0f;
          const float v = 2.0f * static_cast<float>(row) / static_cast<float>(kCells) - 1.0f;
          return view.OnWater(u * kMargin, v * 1.15f, at);
        };
        for (int row = 0; row < kCells; row += 3) {
          for (int column = 0; column < kCells; column += 7) {
            Point here{};
            Point next{};
            if (!vertex(column, row, here) || !vertex(column + 1, row + 1, next)) {
              continue;
            }
            const float step = std::max(std::fabs(next[0] - here[0]), std::fabs(next[2] - here[2]));
            EXPECT_LE(step, sight.SpreadOf(here[0], here[2], here[0], here[2]))
              << pitch << " " << distance << " " << column << " " << row;
            ++compared;
          }
        }
      }
    }
    EXPECT_GT(compared, 10000);
  }

  TEST(
    WaterInView,
    TheSwellIsNoHigherThanItsBound
  )
  {
    float height = 0.0f;
    for (const float length : moho::water::kSwellLengths) {
      float crest = 0.0f;
      for (int i = 0; i <= 1000; ++i) {
        const float h = -1.0f + 0.002f * static_cast<float>(i);
        crest = std::max(crest, std::fabs(h + 0.24f * (h * h - 0.5f)));
      }
      height += 0.020f * length * (0.2f + 1.5f) * crest; // ScfaOceanSwell: the sets at their strongest
    }
    EXPECT_LE(height, moho::water::SwellHeight() + 1.0e-4f);
    EXPECT_NEAR(height, moho::water::SwellHeight(), 0.01f);
  }

  /**
   * Frames of one large view, a sixtieth of a second each; how many of them moved the waves.
   */
  int Play(
    WaterRest& rest,
    const float seconds,
    const bool shows,
    const float speed = 1.0f
  )
  {
    int moved = 0;
    for (int frame = 0; frame < static_cast<int>(seconds * 60.0f); ++frame) {
      rest.BeginFrame();
      if (rest.Take(true, shows) && rest.Now() != WaterRest::Phase::Still) {
        rest.Pass(speed / 60.0f);
        ++moved;
      }
    }
    return moved;
  }

  TEST(
    WaterRest,
    WavesRunOnThenFadeThenStand
  )
  {
    WaterRest rest;
    EXPECT_EQ(Play(rest, 5.0f, true), 300);
    Play(rest, 1.5f, false);
    EXPECT_EQ(rest.Now(), WaterRest::Phase::Running); // a short look away changes nothing
    Play(rest, 2.0f, false);
    EXPECT_EQ(rest.Now(), WaterRest::Phase::Fading);
    Play(rest, 8.0f, false);
    EXPECT_EQ(rest.Now(), WaterRest::Phase::Still);
    EXPECT_EQ(Play(rest, 60.0f, false), 0);
  }

  TEST(
    WaterRest,
    TheFirstFrameThatShowsWaterMovesItAgain
  )
  {
    WaterRest rest;
    Play(rest, 60.0f, false);
    ASSERT_EQ(rest.Now(), WaterRest::Phase::Still);
    rest.BeginFrame();
    EXPECT_TRUE(rest.Take(true, true));
    EXPECT_EQ(rest.Now(), WaterRest::Phase::Running);
    // and the whole time runs again before it rests the next time
    EXPECT_NEAR(Play(rest, 60.0f, false), 600, 3);
  }

  TEST(
    WaterRest,
    APausedGameKeepsWhatIsLeft
  )
  {
    WaterRest rest;
    Play(rest, 1.0f, true);
    Play(rest, 1.0f, false);
    Play(rest, 600.0f, false, 0.0f); // the water's time stands
    EXPECT_EQ(rest.Now(), WaterRest::Phase::Running);
    EXPECT_TRUE(rest.Stands(true)); // no step for waves that neither move nor show
    EXPECT_FALSE(rest.Stands(false));
    Play(rest, 1.0f, true, 0.0f);
    EXPECT_FALSE(rest.Stands(true)); // seen, they are placed under the camera even then
  }

  TEST(
    WaterRest,
    TheViewThatShowsWaterTakesTheFrame
  )
  {
    WaterRest rest;
    int first = 0;
    int second = 0;
    for (int frame = 0; frame < 1200; ++frame) {
      rest.BeginFrame();
      first += rest.Take(true, false) ? 1 : 0;
      second += rest.Take(true, true) ? 1 : 0;
      ASSERT_EQ(rest.Now(), WaterRest::Phase::Running);
      rest.Pass(1.0f / 60.0f);
    }
    EXPECT_LE(first, 1);
    EXPECT_GE(second, 1199);
    // Where both show it, the first has it, and never both.
    rest.BeginFrame();
    EXPECT_TRUE(rest.Take(true, true));
    EXPECT_FALSE(rest.Take(true, true));
  }

  TEST(
    WaterRest,
    ASmallViewKeepsTheWavesOfALargeOneMoving
  )
  {
    WaterRest rest;
    int taken = 0;
    for (int frame = 0; frame < 1200; ++frame) {
      rest.BeginFrame();
      taken += rest.Take(true, false) ? 1 : 0;
      rest.Pass(1.0f / 60.0f);
      EXPECT_FALSE(rest.Take(false, true)); // its camera doesn't place the waves
      ASSERT_EQ(rest.Now(), WaterRest::Phase::Running);
    }
    EXPECT_EQ(taken, 1200);
  }
} // namespace
