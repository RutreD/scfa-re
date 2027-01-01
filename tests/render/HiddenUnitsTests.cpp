// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_HiddenUnits' decisions that need no device (src/moho/render/HiddenUnitsShader.h): which materials
// count as units, and the constants the pass hands its shader.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <random>
#include <vector>

#include "moho/render/HiddenUnitsCover.h"
#include "moho/render/HiddenUnitsShader.h"

namespace
{
  /**
   * A left-handed perspective projection's depth terms for a near plane at 1 and a far plane at 1000.
   */
  constexpr float kZScale = 1000.0f / 999.0f;
  constexpr float kZOffset = -1000.0f / 999.0f;

  constexpr int kGroundSize = 65; // samples, one a world unit

  // A map's ground: heights on a grid, straight between them, as the terrain draws them.
  struct Ground
  {
    std::vector<float> heights = std::vector<float>(kGroundSize * kGroundSize, 10.0f);

    float& At(
      const int x,
      const int z
    )
    {
      return heights[static_cast<std::size_t>(z * kGroundSize + x)];
    }
    [[nodiscard]] float Sample(
      const int x,
      const int z
    ) const
    {
      return heights[static_cast<std::size_t>(
        std::clamp(z, 0, kGroundSize - 1) * kGroundSize + std::clamp(x, 0, kGroundSize - 1)
      )];
    }
    [[nodiscard]] float Height(
      const float x,
      const float z
    ) const
    {
      const int x0 = static_cast<int>(std::floor(x));
      const int z0 = static_cast<int>(std::floor(z));
      const float fx = x - std::floor(x);
      const float fz = z - std::floor(z);
      return std::lerp(
        std::lerp(Sample(x0, z0), Sample(x0 + 1, z0), fx), std::lerp(Sample(x0, z0 + 1), Sample(x0 + 1, z0 + 1), fx), fz
      );
    }
    template <typename Pick>
    [[nodiscard]] float Over(
      const float x0,
      const float z0,
      const float x1,
      const float z1,
      const Pick& pick
    ) const
    {
      const auto last = [](const float at) {
        return static_cast<int>(std::floor(at)) + 1;
      };
      float found = Sample(static_cast<int>(std::floor(x0)), static_cast<int>(std::floor(z0)));
      for (int z = static_cast<int>(std::floor(z0)); z <= last(z1); ++z) {
        for (int x = static_cast<int>(std::floor(x0)); x <= last(x1); ++x) {
          found = pick(found, Sample(x, z));
        }
      }
      return found;
    }
    [[nodiscard]] float Lowest(
      const float x0,
      const float z0,
      const float x1,
      const float z1
    ) const
    {
      return Over(x0, z0, x1, z1, [](const float a, const float b) {
        return std::min(a, b);
      });
    }
    [[nodiscard]] float Highest(
      const float x0,
      const float z0,
      const float x1,
      const float z1
    ) const
    {
      return Over(x0, z0, x1, z1, [](const float a, const float b) {
        return std::max(a, b);
      });
    }
    [[nodiscard]] float Top() const
    {
      return *std::max_element(heights.begin(), heights.end());
    }
  };

  struct Eye
  {
    float x, y, z;
  };

  /**
   * Whether the ground covers this point of a unit for the eye, by more than `bias`: what the shader draws.
   */
  bool Covered(
    const Ground& ground,
    const float x,
    const float y,
    const float z,
    const Eye& eye,
    const float bias
  )
  {
    const float length = std::hypot(eye.x - x, eye.y - y, eye.z - z);
    for (float at = bias; at < length; at += 0.1f) {
      const float way = at / length;
      if (ground.Height(x + way * (eye.x - x), z + way * (eye.z - z)) > y + way * (eye.y - y)) {
        return true;
      }
    }
    return false;
  }

  bool MayBeHidden(
    const Ground& ground,
    const moho::HiddenUnitsBox& box,
    const Eye& eye
  )
  {
    return moho::IsBehindGround(box, eye.x, eye.y, eye.z, 1.0f, ground);
  }
} // namespace

// The pass runs only when a unit can be behind the ground: not on a plain, nor for a unit before a hill.
TEST(
  HiddenUnits,
  AUnitInPlainViewNeedsNoPass
)
{
  Ground ground;
  const moho::HiddenUnitsBox tank{31.0f, 9.8f, 31.0f, 33.0f, 11.0f, 33.0f};
  const Eye eye{32.0f, 50.0f, 0.0f};
  EXPECT_FALSE(MayBeHidden(ground, tank, eye));
  EXPECT_FALSE(MayBeHidden(ground, {28.0f, 5.0f, 28.0f, 36.0f, 16.0f, 36.0f}, eye)); // a factory's sunk foundation

  for (int x = 0; x < kGroundSize; ++x) {
    ground.At(x, 40) = 30.0f; // a ridge behind the tank, seen from the eye
  }
  EXPECT_FALSE(MayBeHidden(ground, tank, eye));
  EXPECT_TRUE(MayBeHidden(ground, tank, {32.0f, 30.0f, 64.0f})); // and before it, from the other side
  EXPECT_FALSE(MayBeHidden(ground, {31.0f, 60.0f, 31.0f, 33.0f, 61.0f, 33.0f}, {32.0f, 70.0f, 64.0f})); // a plane
  EXPECT_TRUE(MayBeHidden(ground, tank, {32.0f, 9.0f, 64.0f}));                                         // no guess
}

/**
 * A box or an eye whose place is no number, or far off the map, ends the search at once, and the pass runs.
 */
TEST(
  HiddenUnits,
  AUnitWithoutAPlaceIsNoGuess
)
{
  const Ground ground;
  const Eye eye{32.0f, 50.0f, 0.0f};
  const float none = std::numeric_limits<float>::quiet_NaN();
  for (const float bad : {none, std::numeric_limits<float>::infinity(), 1.0e9f}) {
    EXPECT_TRUE(MayBeHidden(ground, {bad, 9.8f, 31.0f, bad, 11.0f, 33.0f}, eye)) << bad;
    EXPECT_TRUE(MayBeHidden(ground, {31.0f, 9.8f, 31.0f, bad, 11.0f, 33.0f}, eye)) << bad;
    EXPECT_TRUE(MayBeHidden(ground, {31.0f, 9.8f, 31.0f, 33.0f, 11.0f, bad}, eye)) << bad;
    EXPECT_TRUE(MayBeHidden(ground, {31.0f, 9.8f, 31.0f, 33.0f, 11.0f, 33.0f}, {bad, 50.0f, 0.0f})) << bad;
    EXPECT_TRUE(MayBeHidden(ground, {31.0f, 9.8f, 31.0f, 33.0f, 11.0f, 33.0f}, {32.0f, bad, 0.0f})) << bad;
  }
}

/**
 * A gentle slope is no hill, however the unit stands on it.
 */
TEST(
  HiddenUnits,
  AUnitOnAGentleSlopeNeedsNoPass
)
{
  Ground ground;
  for (int z = 0; z < kGroundSize; ++z) {
    for (int x = 0; x < kGroundSize; ++x) {
      ground.At(x, z) = 10.0f + 0.2f * static_cast<float>(x);
    }
  }
  const moho::HiddenUnitsBox tank{31.0f, 16.0f, 31.0f, 33.0f, 17.8f, 33.0f};
  for (const Eye eye : {Eye{32.0f, 60.0f, 5.0f}, Eye{5.0f, 60.0f, 32.0f}, Eye{60.0f, 60.0f, 32.0f}}) {
    EXPECT_FALSE(MayBeHidden(ground, tank, eye)) << eye.x;
  }
}

/**
 * Over many hilly maps, units and eyes: where a line of sight from the unit is cut by the ground, the pass runs.
 */
TEST(
  HiddenUnits,
  NoHiddenUnitIsMissed
)
{
  std::mt19937 random(20261224U);
  const auto between = [&](const float low, const float high) {
    return std::uniform_real_distribution<float>(low, high)(random);
  };
  int hidden = 0;
  int plain = 0;
  int spared = 0;
  for (int round = 0; round < 600; ++round) {
    Ground ground;
    const int hills = static_cast<int>(between(0.0f, 5.0f));
    for (int hill = 0; hill < hills; ++hill) {
      const float cx = between(0.0f, 64.0f);
      const float cz = between(0.0f, 64.0f);
      const float width = between(2.0f, 12.0f);
      const float height = between(1.0f, 30.0f);
      for (int z = 0; z < kGroundSize; ++z) {
        for (int x = 0; x < kGroundSize; ++x) {
          const float away = std::hypot(static_cast<float>(x) - cx, static_cast<float>(z) - cz) / width;
          ground.At(x, z) += height * std::exp(-away * away);
        }
      }
    }
    const float x = between(8.0f, 56.0f);
    const float z = between(8.0f, 56.0f);
    const float half = between(0.5f, 4.0f);
    const float foot = ground.Height(x, z);
    const moho::HiddenUnitsBox box{x - half, foot - 1.0f, z - half, x + half, foot + between(1.0f, 6.0f), z + half};
    const Eye eye{between(-40.0f, 100.0f), foot + between(8.0f, 60.0f), between(-40.0f, 100.0f)};
    int points = 0; // of 125 of the unit
    for (int i = 0; i < 125; ++i) {
      const float px = std::lerp(box.lowX, box.highX, static_cast<float>(i % 5) / 4.0f);
      const float pz = std::lerp(box.lowZ, box.highZ, static_cast<float>(i / 5 % 5) / 4.0f);
      const float py = std::lerp(box.lowY, box.highY, static_cast<float>(i / 25) / 4.0f);
      points += py >= ground.Height(px, pz) && Covered(ground, px, py, pz, eye, 1.6f) ? 1 : 0;
    }
    const bool covered = points > 0;
    const bool may = MayBeHidden(ground, box, eye);
    if (points > 3) { // no sliver
      ASSERT_TRUE(may) << "round " << round << ", " << points << " points";
    }
    hidden += covered ? 1 : 0;
    plain += covered ? 0 : 1;
    spared += may ? 0 : 1;
  }
  EXPECT_GT(hidden, 50);
  EXPECT_GT(spared * 10, plain * 9); // and nine of ten units in plain view are told apart
}

/**
 * A large battle is asked in parts: no more units a frame than kUnitsPerFrame, each once a round, and the pass runs on
 * until a whole round has found none hidden.
 */
TEST(
  HiddenUnits,
  ManyUnitsAreAskedInTurn
)
{
  constexpr std::size_t kUnits = 200U;
  moho::HiddenUnitsRound view;
  std::vector<int> asked(kUnits, 0);
  const auto frame = [&](const std::size_t hiddenUnit) {
    bool hidden = false;
    std::size_t count = 0U;
    for (std::size_t unit = 0; unit < kUnits; ++unit) {
      if (view.Asks(unit)) {
        ++asked[unit];
        ++count;
        hidden = hidden || unit == hiddenUnit;
      }
    }
    EXPECT_LE(count, moho::HiddenUnitsRound::kUnitsPerFrame);
    return view.EndFrame(kUnits, hidden);
  };
  for (int i = 0; i < 4; ++i) {
    EXPECT_FALSE(frame(kUnits)); // none is hidden
  }
  EXPECT_EQ(std::ranges::count(asked, 1), static_cast<std::ptrdiff_t>(kUnits)); // a round of four frames
  // The last unit goes behind a hill: the pass runs from the frame that asks it on, without a gap.
  bool runs = false;
  int first = 0;
  for (int i = 1; i <= 40; ++i) {
    const bool now = frame(kUnits - 1U);
    EXPECT_TRUE(now || !runs) << "frame " << i;
    first = now && !runs ? i : first;
    runs = now;
  }
  EXPECT_EQ(first, 4);
  int after = 0;
  while (frame(kUnits)) {
    ASSERT_LT(++after, 12); // it comes out again: the pass ends
  }
}

TEST(
  HiddenUnits,
  AFewUnitsAreAskedEveryFrame
)
{
  moho::HiddenUnitsRound view;
  for (int i = 0; i < 3; ++i) {
    for (std::size_t unit = 0; unit < moho::HiddenUnitsRound::kUnitsPerFrame; ++unit) {
      EXPECT_TRUE(view.Asks(unit));
    }
    EXPECT_EQ(view.EndFrame(moho::HiddenUnitsRound::kUnitsPerFrame, i == 1), i > 0);
  }
}

TEST(
  HiddenUnits,
  OnlyUnitMaterialsCount
)
{
  EXPECT_TRUE(moho::IsUnitCartographicTechnique("CartographicUnit"));
  EXPECT_TRUE(moho::IsUnitCartographicTechnique("CartographicBuild"));
  // trees, rocks and wrecks; shield bubbles; order markers; the placement preview; a material with no strategic drawing
  EXPECT_FALSE(moho::IsUnitCartographicTechnique("CartographicFeature"));
  EXPECT_FALSE(moho::IsUnitCartographicTechnique("CartographicShield"));
  EXPECT_FALSE(moho::IsUnitCartographicTechnique("CartographicFeedback"));
  EXPECT_FALSE(moho::IsUnitCartographicTechnique("CartographicPlace"));
  EXPECT_FALSE(moho::IsUnitCartographicTechnique(""));
}

TEST(
  HiddenUnits,
  ConstantsCarryTheProjectionAndTheView
)
{
  const moho::HiddenUnitsConstants constants =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 2, 1.5f, 960, 0, 960, 1080);
  EXPECT_FLOAT_EQ(constants.depth[0], kZScale);
  EXPECT_FLOAT_EQ(constants.depth[1], kZOffset);
  EXPECT_FLOAT_EQ(constants.depth[2], 1.0f);
  EXPECT_FLOAT_EQ(constants.depth[3], 0.0f);
  EXPECT_FLOAT_EQ(constants.margin[0], 1.5f);
  // the last pixel of the view, not the one past it: the shader clamps its neighbour reads to these
  EXPECT_FLOAT_EQ(constants.view[0], 960.0f);
  EXPECT_FLOAT_EQ(constants.view[1], 0.0f);
  EXPECT_FLOAT_EQ(constants.view[2], 1919.0f);
  EXPECT_FLOAT_EQ(constants.view[3], 1079.0f);
}

TEST(
  HiddenUnits,
  ANegativeBiasIsNoMargin
)
{
  const moho::HiddenUnitsConstants constants =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 1, -3.0f, 0, 0, 64, 64);
  EXPECT_FLOAT_EQ(constants.margin[0], 0.0f);
}

TEST(
  HiddenUnits,
  OutlineHasNoFillAndSilhouetteHasBoth
)
{
  const moho::HiddenUnitsConstants outline =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 1, 1.0f, 0, 0, 64, 64);
  EXPECT_FLOAT_EQ(outline.look[1], 0.0f);
  EXPECT_GT(outline.look[2], 0.5f);
  const moho::HiddenUnitsConstants silhouette =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 2, 1.0f, 0, 0, 64, 64);
  EXPECT_GT(silhouette.look[1], 0.0f);
  EXPECT_LT(silhouette.look[1], silhouette.look[2]);
  // a level past the last one draws as the last one
  const moho::HiddenUnitsConstants beyond =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 7, 1.0f, 0, 0, 64, 64);
  EXPECT_FLOAT_EQ(beyond.look[1], silhouette.look[1]);
}

/**
 * Without the ground's heights the shader skips its ground test; with them it gets the way back to the world.
 */
TEST(
  HiddenUnits,
  TheGroundTestIsOffUntilItsHeightsAreSet
)
{
  moho::HiddenUnitsConstants constants =
    moho::MakeHiddenUnitsConstants(kZScale, kZOffset, 1.0f, 0.0f, 2, 1.0f, 0, 0, 64, 64);
  EXPECT_FLOAT_EQ(constants.field[0], 0.0f);
  float toWorld[16];
  for (int i = 0; i < 16; ++i) {
    toWorld[i] = static_cast<float>(i + 1);
  }
  const float eye[3] = {10.0f, 20.0f, 30.0f};
  moho::SetHiddenUnitsGround(constants, toWorld, eye, 257, 513, 0);
  EXPECT_FLOAT_EQ(constants.field[0], 257.0f);
  EXPECT_FLOAT_EQ(constants.field[1], 513.0f);
  EXPECT_FLOAT_EQ(constants.field[2], 1.0f); // a stride of 0 would divide by zero in the shader
  EXPECT_FLOAT_EQ(constants.eye[1], 20.0f);
  EXPECT_FLOAT_EQ(constants.inverseViewProjection[0], 1.0f);
  EXPECT_FLOAT_EQ(constants.inverseViewProjection[15], 16.0f);
}

/**
 * The option starts on, as the shape with its outline.
 */
TEST(
  HiddenUnits,
  TheDefaultLevelIsTheSilhouette
)
{
  EXPECT_EQ(moho::kHiddenUnitsDefaultLevel, 2);
  const moho::HiddenUnitsLook look = moho::HiddenUnitsLookFor(moho::kHiddenUnitsDefaultLevel);
  EXPECT_GT(look.fillAlpha, 0.0f);
  EXPECT_GT(look.lineAlpha, look.fillAlpha);
}

TEST(
  HiddenUnits,
  TheLineWidensWithTheViewsHeight
)
{
  EXPECT_EQ(moho::HiddenUnitsLineReach(8), 1);
  EXPECT_EQ(moho::HiddenUnitsLineReach(720), 1);
  EXPECT_EQ(moho::HiddenUnitsLineReach(1080), 1);
  EXPECT_EQ(moho::HiddenUnitsLineReach(1440), 1);
  EXPECT_EQ(moho::HiddenUnitsLineReach(2160), 2);
}
