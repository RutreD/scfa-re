// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// SunDiscMath (src/moho/render/SunDiscMath.h): where in the sky the sun is drawn (ren_SunDisc), how it looks by its
// height, the hour and the weather, and whether the view sees it.

#include <algorithm>
#include <array>
#include <cmath>
#include <gtest/gtest.h>

#include "moho/render/SunDiscMath.h"

namespace
{
  using moho::sundisc::AirTint;
  using moho::sundisc::InView;
  using moho::sundisc::kRadians;
  using moho::sundisc::Look;
  using moho::sundisc::LookOf;
  using moho::sundisc::Lowered;
  using moho::sundisc::Source;
  using moho::sundisc::Triple;
  using moho::sundisc::Veil;

  constexpr float kLow = 8.0f; // ren_SunDiscLow

  [[nodiscard]] Triple Towards(
    const float height,
    const float compass
  )
  {
    const float h = height * kRadians;
    const float c = compass * kRadians;
    return {std::cos(h) * std::cos(c), std::sin(h), std::cos(h) * std::sin(c)};
  }

  [[nodiscard]] float HeightOf(
    const Triple& d
  )
  {
    return std::asin(d[1]) / kRadians;
  }

  /**
   * World to clip for an eye that looks along +z, turned down by `pitch` degrees, row by row.
   */
  [[nodiscard]] std::array<float, 16> View(
    const float pitch,
    const float halfWidth,
    const float halfHeight
  )
  {
    const float c = std::cos(pitch * kRadians);
    const float s = std::sin(pitch * kRadians);
    // right = x, up = (0, c, s), ahead = (0, -s, c)
    return {
      1.0f / halfWidth,
      0.0f,
      0.0f,
      0.0f, //
      0.0f,
      c / halfHeight,
      -s,
      -s, //
      0.0f,
      s / halfHeight,
      c,
      c, //
      0.0f,
      0.0f,
      -1.0f,
      0.0f
    };
  }
} // namespace

TEST(
  SunDiscMath,
  EverySunComesUnderTheLimitInItsOwnDirection
)
{
  for (const float compass : {0.0f, 48.0f, 135.0f, 290.0f}) {
    float last = 0.0f;
    for (float height = 1.0f; height < 89.0f; height += 1.0f) {
      const Triple from = Towards(height, compass);
      const Triple drawn = Lowered(from, kLow);
      const float length = std::sqrt(drawn[0] * drawn[0] + drawn[1] * drawn[1] + drawn[2] * drawn[2]);
      EXPECT_NEAR(length, 1.0f, 1.0e-5f);
      EXPECT_LE(HeightOf(drawn), kLow + 1.0e-3f);
      EXPECT_LE(HeightOf(drawn), height + 1.0e-3f);
      EXPECT_GE(HeightOf(drawn), last - 1.0e-4f) << height; // a higher sun never comes out lower
      last = HeightOf(drawn);
      EXPECT_NEAR(drawn[0] * from[2] - drawn[2] * from[0], 0.0f, 1.0e-5f);
      EXPECT_GT(drawn[0] * from[0] + drawn[2] * from[2], 0.0f);
    }
  }
}

TEST(
  SunDiscMath,
  TheHorizonStaysAndZeroLeavesTheSunWhereItIs
)
{
  EXPECT_NEAR(HeightOf(Lowered(Towards(0.2f, 30.0f), kLow)), 0.2f, 0.01f);
  const Triple under = Towards(-5.0f, 30.0f);
  EXPECT_EQ(Lowered(under, kLow), under);
  const Triple high = Towards(34.0f, 48.0f);
  EXPECT_EQ(Lowered(high, 0.0f), high);
  const Triple overhead{0.0f, 1.0f, 0.0f};
  EXPECT_EQ(Lowered(overhead, kLow), overhead);
}

/**
 * On a 16:9 screen the game's camera sees up to 12.3 degrees over the horizon far out, 14 near the ground.
 */
TEST(
  SunDiscMath,
  TheCameraSeesTheWholeDiscOnEveryMap
)
{
  for (const float height : {7.0f, 20.0f, 34.0f, 44.5f, 77.7f}) { // the lowest, a tenth, half, 3/4, the highest
    const float top = HeightOf(Lowered(Towards(height, 48.0f), kLow)) + 0.75f;
    EXPECT_LT(top, 12.3f) << height;
    EXPECT_GT(top, 4.0f) << height;
  }
}

TEST(
  SunDiscMath,
  ALowSunIsOrangeAndHasAWiderHalo
)
{
  const Triple low = AirTint(0.02f);
  const Triple high = AirTint(0.9f);
  EXPECT_FLOAT_EQ(low[0], 1.0f);
  EXPECT_LT(low[1], 0.65f);
  EXPECT_LT(low[2], 0.25f);
  EXPECT_GT(high[1], 0.9f);
  EXPECT_GT(high[2], 0.8f);

  const Look dusk = LookOf({.sine = 0.1f}, {});
  const Look noon = LookOf({.sine = 0.56f}, {});
  EXPECT_GT(dusk.reach, noon.reach);
  EXPECT_GT(dusk.halo, noon.halo);
  EXPECT_LT(dusk.haloTint[2], noon.haloTint[2]);
  EXPECT_FLOAT_EQ(noon.disc, 1.0f);
}

/**
 * What the glow adds to a bright sky stays under white (GpuBlend::Screen, in display values).
 */
TEST(
  SunDiscMath,
  TheSkyRoundTheSunDoesNotClip
)
{
  for (const float sine : {0.02f, 0.1f, 0.3f, 0.56f, 0.95f}) {
    const Look look = LookOf({.sine = sine}, {});
    const float light = std::min(look.corona * look.coronaTint[0] + look.halo * look.haloTint[0], 0.85f);
    constexpr float kSky = 0.8f;
    EXPECT_LT(light * (1.0f - kSky) + kSky, 0.98f) << sine;
    EXPECT_GT(light, 0.5f) << sine;
  }
}

TEST(
  SunDiscMath,
  WeatherTakesItAwayStepByStep
)
{
  const Source sun{.sine = 0.56f};
  const Look clear = LookOf(sun, {});
  const Look snow = LookOf(sun, {.overcast = 1.0f});
  const Look rain = LookOf(sun, {.overcast = 1.0f, .gloom = 1.0f});
  const Look storm = LookOf(sun, {.overcast = 1.0f, .gloom = 1.0f, .storm = 1.0f});
  EXPECT_GT(clear.disc, snow.disc);
  EXPECT_GT(snow.disc, 0.05f); // a pale disc
  EXPECT_FLOAT_EQ(rain.disc, 0.0f);
  EXPECT_FLOAT_EQ(rain.corona, 0.0f);
  EXPECT_GT(rain.halo, 0.3f * clear.halo); // a smear
  EXPECT_LT(rain.halo, clear.halo);
  EXPECT_LT(rain.haloTint[0] - rain.haloTint[2], 0.15f); // and a pale one
  EXPECT_FLOAT_EQ(storm.disc, 0.0f);
  EXPECT_FLOAT_EQ(storm.corona, 0.0f);
  EXPECT_FLOAT_EQ(storm.halo, 0.0f);

  // no jump on the way
  Look last = clear;
  for (int step = 1; step <= 300; ++step) {
    const float at = static_cast<float>(step) / 100.0f;
    const Look now = LookOf(
      sun,
      {.overcast = std::clamp(at, 0.0f, 1.0f),
       .gloom = std::clamp(at - 1.0f, 0.0f, 1.0f),
       .storm = std::clamp(at - 2.0f, 0.0f, 1.0f)}
    );
    EXPECT_LE(now.disc, last.disc + 1.0e-6f);
    EXPECT_LT(last.disc - now.disc, 0.03f);
    EXPECT_LT(std::fabs(last.halo - now.halo), 0.01f);
    last = now;
  }
}

TEST(
  SunDiscMath,
  TheMoonIsCoolAndBarelyGlowsAndBothAreGoneWhereTheyChangePlaces
)
{
  const Look moon = LookOf({.sine = 0.4f, .strength = 0.2f, .moon = true}, {});
  const Look sun = LookOf({.sine = 0.4f}, {});
  EXPECT_FLOAT_EQ(moon.disc, 1.0f);
  EXPECT_LT(moon.halo, 0.2f * sun.halo);
  EXPECT_LT(moon.corona, 0.3f * sun.corona);
  EXPECT_GT(moon.light[2], moon.light[0]);
  EXPECT_FLOAT_EQ(LookOf({.sine = 0.05f, .strength = 0.0f}, {}).disc, 0.0f);
  EXPECT_FLOAT_EQ(LookOf({.sine = 0.05f, .strength = 0.0f, .moon = true}, {}).halo, 0.0f);
}

TEST(
  SunDiscMath,
  AViewFromAboveDrawsNothing
)
{
  constexpr float kHalfWidth = 0.6f; // about 62 degrees across, 16:9
  constexpr float kHalfHeight = kHalfWidth * 9.0f / 16.0f;
  const Triple ahead = Lowered(Towards(34.0f, 90.0f), kLow); // along +z, where View looks
  const float glow = 11.0f * kRadians;
  const float disc = 0.75f * kRadians;
  EXPECT_TRUE(InView(View(5.8f, kHalfWidth, kHalfHeight).data(), ahead, disc));
  EXPECT_FALSE(InView(View(40.0f, kHalfWidth, kHalfHeight).data(), ahead, glow));
  EXPECT_FALSE(InView(View(89.0f, kHalfWidth, kHalfHeight).data(), ahead, glow));
  // behind the camera, and to its side: the glow reaches in where the disc no longer does
  EXPECT_FALSE(InView(View(5.8f, kHalfWidth, kHalfHeight).data(), Lowered(Towards(34.0f, 270.0f), kLow), glow));
  const Triple aside = Lowered(Towards(34.0f, 90.0f + 36.0f), kLow);
  EXPECT_FALSE(InView(View(5.8f, kHalfWidth, kHalfHeight).data(), aside, disc));
  EXPECT_TRUE(InView(View(5.8f, kHalfWidth, kHalfHeight).data(), aside, glow));
}
