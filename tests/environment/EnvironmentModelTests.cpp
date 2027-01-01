// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The map environment's arithmetic (src/moho/render/environment/EnvironmentModel): the hour from game time, the
// light at an hour, the weather programme, the fog at dawn and the exposure at night.

#include <cmath>

#include <gtest/gtest.h>

#include "moho/render/environment/EnvironmentModel.h"

namespace
{
  using namespace moho::environment;

  [[nodiscard]] Light MapLight()
  {
    Light map;
    map.direction[0] = 0.5f;
    map.direction[1] = 0.7071f;
    map.direction[2] = 0.5f;
    map.colour[0] = 1.2f;
    map.colour[1] = 1.1f;
    map.colour[2] = 0.9f;
    map.ambience[0] = 0.2f;
    map.ambience[1] = 0.25f;
    map.ambience[2] = 0.3f;
    map.shadowFill[0] = 0.3f;
    map.shadowFill[1] = 0.3f;
    map.shadowFill[2] = 0.35f;
    return map;
  }

  [[nodiscard]] float Length(
    const float v[3]
  )
  {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  }

  [[nodiscard]] float Brightness(
    const float rgb[3]
  )
  {
    return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
  }

  TEST(
    EnvironmentHour,
    RunsWithGameTimeAndWrapsAtMidnight
  )
  {
    Spec spec;
    spec.hour = 10.0f;
    spec.dayMinutes = 24.0f; // one hour of the day a minute
    EXPECT_NEAR(HourAt(spec, 0.0), 10.0f, 1.0e-3f);
    EXPECT_NEAR(HourAt(spec, 120.0), 12.0f, 1.0e-3f);
    EXPECT_NEAR(HourAt(spec, 15.0 * 60.0), 1.0f, 1.0e-3f);
    EXPECT_NEAR(HourAt(spec, 24.0 * 60.0 * 7.0 + 60.0), 11.0f, 1.0e-2f);
  }

  TEST(
    EnvironmentHour,
    StaysWhereItIsHeld
  )
  {
    Spec spec;
    spec.cycle = 0U;
    spec.hour = 21.5f;
    EXPECT_FLOAT_EQ(HourAt(spec, 0.0), 21.5f);
    EXPECT_FLOAT_EQ(HourAt(spec, 5000.0), 21.5f);
  }

  TEST(
    EnvironmentSky,
    NoonIsTheMapsOwnLight
  )
  {
    const Light map = MapLight();
    const Sky sky = SkyAt(Spec{}, map, 12.0f);
    for (int k = 0; k < 3; ++k) {
      EXPECT_NEAR(sky.light.direction[k], map.direction[k], 1.0e-3f);
      EXPECT_NEAR(sky.light.colour[k], map.colour[k], 1.0e-4f);
      EXPECT_NEAR(sky.light.ambience[k], map.ambience[k], 1.0e-4f);
      EXPECT_NEAR(sky.light.shadowFill[k], map.shadowFill[k], 1.0e-4f);
    }
    EXPECT_FLOAT_EQ(sky.daylight, 1.0f);
    EXPECT_FLOAT_EQ(sky.moon, 0.0f);
    EXPECT_NEAR(sky.strength, 1.0f, 1.0e-4f);
  }

  TEST(
    EnvironmentSky,
    NoonIsTheMapsOwnLightForALowSun
  )
  {
    Light map = MapLight();
    map.direction[0] = 0.7f;
    map.direction[1] = 0.1f;
    map.direction[2] = 0.7071f;
    const float length = Length(map.direction);
    for (float& v : map.direction) {
      v /= length;
    }
    const Sky sky = SkyAt(Spec{}, map, 12.0f);
    for (int k = 0; k < 3; ++k) {
      EXPECT_NEAR(sky.light.direction[k], map.direction[k], 1.0e-3f);
      EXPECT_NEAR(sky.light.colour[k], map.colour[k], 1.0e-4f);
    }
  }

  TEST(
    EnvironmentSky,
    TheLightIsAlwaysAUnitVectorOverTheHorizon
  )
  {
    const Light map = MapLight();
    for (int step = 0; step < 24 * 12; ++step) {
      const float hour = static_cast<float>(step) / 12.0f;
      const Sky sky = SkyAt(Spec{}, map, hour);
      EXPECT_NEAR(Length(sky.light.direction), 1.0f, 2.0e-3f) << hour;
      EXPECT_GT(sky.light.direction[1], 0.1f) << hour;
      for (int k = 0; k < 3; ++k) {
        EXPECT_TRUE(std::isfinite(sky.light.colour[k])) << hour;
        EXPECT_GE(sky.light.colour[k], 0.0f) << hour;
        EXPECT_GE(sky.light.ambience[k], 0.0f) << hour;
      }
    }
  }

  TEST(
    EnvironmentSky,
    TheLightIsOutWhereSunAndMoonChangePlaces
  )
  {
    Spec spec;
    spec.dayShare = 0.5f; // sunrise at 6, sunset at 18
    const Light map = MapLight();
    EXPECT_LT(Brightness(SkyAt(spec, map, 18.0f).light.colour), 1.0e-3f);
    EXPECT_LT(Brightness(SkyAt(spec, map, 6.0f).light.colour), 1.0e-3f);
    EXPECT_FLOAT_EQ(SkyAt(spec, map, 17.5f).moon, 0.0f);
    EXPECT_FLOAT_EQ(SkyAt(spec, map, 18.5f).moon, 1.0f);
  }

  TEST(
    EnvironmentSky,
    MidnightIsDimmerThanNoonByTheNightLight
  )
  {
    Spec spec;
    spec.nightLight = 0.25f;
    const Light map = MapLight();
    const Sky noon = SkyAt(spec, map, 12.0f);
    const Sky midnight = SkyAt(spec, map, 0.0f);
    EXPECT_FLOAT_EQ(midnight.daylight, 0.0f);
    EXPECT_FLOAT_EQ(midnight.moon, 1.0f);
    EXPECT_LT(Brightness(midnight.light.colour), 0.3f * Brightness(noon.light.colour));
    EXPECT_GT(Brightness(midnight.light.colour), 0.1f * Brightness(noon.light.colour));
    EXPECT_LT(Brightness(midnight.light.ambience), Brightness(noon.light.ambience));
    // the moon stands where the map's sun stood at noon
    for (int k = 0; k < 3; ++k) {
      EXPECT_NEAR(midnight.light.direction[k], map.direction[k], 1.0e-3f);
    }
  }

  /**
   * A map lit nearly all by its sun must not go black when the sun is at the horizon: level ground keeps a set
   * share of noon's brightness at dusk and the night's share at midnight, light added up in linear terms.
   */
  TEST(
    EnvironmentSky,
    DuskAndNightKeepAShareOfTheDaysLight
  )
  {
    Light map = MapLight();
    for (float& v : map.ambience) {
      v = 0.02f;
    }
    Spec spec;
    spec.nightLight = 0.4f;
    const auto linear = [](const float colour) {
      return std::pow(colour, 2.2f);
    };
    const auto level = [&](const Sky& sky) {
      return linear(Brightness(sky.light.colour)) * sky.light.direction[1] + linear(Brightness(sky.light.ambience));
    };
    const float day = level(SkyAt(spec, map, 12.0f));
    const float sunset = 12.0f + 12.0f * spec.dayShare;
    EXPECT_GE(level(SkyAt(spec, map, sunset)), linear(0.5f) * day);
    EXPECT_LE(level(SkyAt(spec, map, sunset)), linear(0.62f) * day);
    EXPECT_NEAR(level(SkyAt(spec, map, 0.0f)), linear(0.4f) * day, 0.01f * day);
    // where the picture then passes the film curve, which darkens a dim picture more, more light is kept: the part
    // that shows as the same share of noon
    const float filmNight = level(SkyAt(spec, map, 0.0f, LightSums{2.2f, true}));
    EXPECT_NEAR(filmNight, LightShare(0.4f, 2.2f, true) * day, 0.01f * day);
    EXPECT_GT(filmNight, 1.3f * linear(0.4f) * day);
    EXPECT_NEAR(PictureShare(filmNight / day, 2.2f, true), 0.4f, 0.01f);
    // a lighting that counts the sun more than the ambience gets the share in its own sum, fill colour included
    LightSums weighed{2.2f, true, 1.4f, 0.55f, 0.55f};
    for (float& v : map.shadowFill) {
      v = 0.3f;
    }
    const float weighedDay = LevelLight(map, map.direction[1], weighed);
    const Sky weighedNight = SkyAt(spec, map, 0.0f, weighed);
    EXPECT_NEAR(
      LevelLight(weighedNight.light, weighedNight.light.direction[1], weighed),
      LightShare(0.4f, 2.2f, true) * weighedDay,
      0.01f * weighedDay
    );
    // and it falls steadily from noon through the evening to the night
    float last = day * 1.001f;
    for (float hour = 12.0f; hour < 24.0f; hour += 0.25f) {
      const float now = level(SkyAt(spec, map, hour));
      EXPECT_LE(now, last * 1.02f) << hour;
      last = now;
    }
    // the classic lighting adds colours up as they are: the same shares there
    const auto plain = [](const Sky& sky) {
      return Brightness(sky.light.colour) * sky.light.direction[1] + Brightness(sky.light.ambience);
    };
    const float plainDay = plain(SkyAt(spec, map, 12.0f, LightSums{1.0f}));
    EXPECT_NEAR(plain(SkyAt(spec, map, 0.0f, LightSums{1.0f})), 0.4f * plainDay, 0.01f * plainDay);
    EXPECT_GE(plain(SkyAt(spec, map, sunset, LightSums{1.0f})), 0.5f * plainDay);
    EXPECT_LE(plain(SkyAt(spec, map, sunset, LightSums{1.0f})), 0.62f * plainDay);
    for (float hour = 0.0f; hour < 24.0f; hour += 0.25f) {
      EXPECT_GE(level(SkyAt(spec, map, hour)), linear(0.39f) * day) << hour;
      EXPECT_LE(level(SkyAt(spec, map, hour)), 1.001f * day) << hour;
    }
  }

  /**
   * What lights in the dark may take the ground up to, and how much brighter the lamps shine on it: nothing by day,
   * more with every minute of dusk, and the two in step, however the lighting in use adds a map's light up.
   */
  TEST(
    EnvironmentSky,
    TheNightsRoomForLightsRisesThroughDusk
  )
  {
    const Light map = MapLight();
    Spec spec;
    for (const LightSums& sums :
         {LightSums{1.0f, false}, LightSums{1.0f, true}, LightSums{2.2f, true, 1.4f, 0.55f, 0.55f}}) {
      for (const float night : {0.2f, 0.5f}) {
        spec.nightLight = night;
        const auto look = [&](const float hour) {
          return HourLookAt(map, SkyAt(spec, map, hour, sums).light, sums, 1.5f);
        };
        const HourLook noon = look(12.0f);
        // while the ground is brighter than its noon look times the night's share, a light may add nothing more to it
        for (float hour = 8.0f; hour <= 16.0f; hour += 0.5f) {
          const HourLook day = look(hour);
          EXPECT_LT(day.nightShare, Brightness(day.displayTint)) << hour;
          EXPECT_LT(NoonGain(Brightness(day.displayTint)), 0.25f) << hour;
        }
        EXPECT_NEAR(noon.nightShare, 0.0f, 1.0e-3f);
        for (int k = 0; k < 3; ++k) {
          EXPECT_NEAR(noon.nightGround[k], 0.0f, 1.0e-3f);
          EXPECT_NEAR(NoonGain(noon.displayTint[k]), 0.0f, 1.0e-3f);
        }
        const HourLook midnight = look(24.0f);
        const float light = map.colour[1] * map.direction[1] / Length(map.direction) + map.ambience[1];
        EXPECT_NEAR(midnight.nightShare, 1.0f, 0.05f);
        EXPECT_NEAR(midnight.nightGround[1], 1.5f * light + map.shadowFill[1] * (1.0f - light), 0.05f);
        EXPECT_NEAR(NoonGain(Brightness(midnight.displayTint)), 1.0f / night - 1.0f, 0.12f / night);
        float share = 0.0f;
        float gain = 0.0f;
        for (float hour = 12.0f; hour <= 24.0f; hour += 0.1f) {
          const HourLook now = look(hour);
          const float shone = NoonGain(Brightness(now.displayTint));
          EXPECT_GE(now.nightShare, share - 0.02f) << hour;
          EXPECT_GE(shone, gain - 0.02f) << hour;
          EXPECT_LE(now.nightShare - share, 0.12f) << hour; // no step anywhere
          // the room and the gain start together, give or take a step of this walk
          EXPECT_TRUE(now.nightShare > 0.01f || shone < 0.01f) << hour;
          EXPECT_TRUE(now.nightShare < 0.02f || shone > 0.005f) << hour;
          share = now.nightShare;
          gain = shone;
        }
      }
    }
  }

  TEST(
    EnvironmentSky,
    TheDayTakesItsShareOfTheHours
  )
  {
    Spec spec;
    spec.dayShare = 0.75f; // the sun is up from 3 to 21
    const Light map = MapLight();
    EXPECT_GT(SkyAt(spec, map, 4.0f).sunHeight, 0.0f);
    EXPECT_GT(SkyAt(spec, map, 20.0f).sunHeight, 0.0f);
    EXPECT_LT(SkyAt(spec, map, 2.0f).sunHeight, 0.0f);
    EXPECT_LT(SkyAt(spec, map, 22.0f).sunHeight, 0.0f);
  }

  TEST(
    EnvironmentSky,
    ALowSunIsWarmerThanTheMapsSun
  )
  {
    Spec spec;
    spec.dayShare = 0.5f;
    const Light map = MapLight();
    const Sky evening = SkyAt(spec, map, 16.5f);
    ASSERT_GT(Brightness(evening.light.colour), 0.0f);
    EXPECT_GT(evening.light.colour[0] / evening.light.colour[2], map.colour[0] / map.colour[2]);
  }

  TEST(
    EnvironmentWeather,
    OneKindWithoutAProgramme
  )
  {
    Spec spec;
    spec.weather = Weather::Snow;
    spec.weatherAmount = 0.5f;
    const WeatherNow now = WeatherAt(spec, 999.0);
    EXPECT_EQ(now.kind, Weather::Snow);
    EXPECT_FLOAT_EQ(now.amount, 0.5f);
  }

  TEST(
    EnvironmentWeather,
    AProgrammePlaysItsStepsInOrderOfTime
  )
  {
    Spec spec;
    spec.stepCount = 3U;
    spec.steps[0] = {8.0f, Weather::Storm, 1.5f};
    spec.steps[1] = {0.0f, Weather::Clear, 1.0f};
    spec.steps[2] = {3.0f, Weather::Rain, 0.6f};
    Tidy(spec);
    EXPECT_EQ(WeatherAt(spec, 60.0).kind, Weather::Clear);
    EXPECT_EQ(WeatherAt(spec, 4.0 * 60.0).kind, Weather::Rain);
    EXPECT_FLOAT_EQ(WeatherAt(spec, 4.0 * 60.0).amount, 0.6f);
    EXPECT_EQ(WeatherAt(spec, 9.0 * 60.0).kind, Weather::Storm);
    EXPECT_EQ(WeatherAt(spec, 500.0 * 60.0).kind, Weather::Storm); // played once: the last step stays
  }

  TEST(
    EnvironmentWeather,
    ALoopedProgrammeStartsAgain
  )
  {
    Spec spec;
    spec.loopMinutes = 10.0f;
    spec.stepCount = 2U;
    spec.steps[0] = {2.0f, Weather::Rain, 1.0f};
    spec.steps[1] = {6.0f, Weather::Clear, 1.0f};
    Tidy(spec);
    EXPECT_EQ(WeatherAt(spec, 3.0 * 60.0).kind, Weather::Rain);
    EXPECT_EQ(WeatherAt(spec, 7.0 * 60.0).kind, Weather::Clear);
    EXPECT_EQ(WeatherAt(spec, 13.0 * 60.0).kind, Weather::Rain);
    // before the first step of a round the last step of the round before still runs
    EXPECT_EQ(WeatherAt(spec, 11.0 * 60.0).kind, Weather::Clear);
  }

  TEST(
    EnvironmentWeather,
    ChangingWeatherStartsClearAndIsTheSameForTheSameSeed
  )
  {
    const std::uint32_t seed = SeedOf("/maps/Example/Example.scmap");
    EXPECT_EQ(seed, SeedOf("/maps/example/example.scmap"));
    EXPECT_EQ(ChangingWeatherAt(seed, 30.0).kind, Weather::Clear);
    int wet = 0;
    for (int slot = 0; slot < 400; ++slot) {
      const double at = slot * 240.0 + 5.0;
      const WeatherNow a = ChangingWeatherAt(seed, at);
      const WeatherNow b = ChangingWeatherAt(seed, at + 200.0);
      EXPECT_EQ(a.kind, b.kind);
      EXPECT_NE(a.kind, Weather::Snow);
      EXPECT_GE(a.amount, 0.5f);
      EXPECT_LE(a.amount, 1.3f);
      wet += a.kind != Weather::Clear ? 1 : 0;
    }
    EXPECT_GT(wet, 100);
    EXPECT_LT(wet, 260);
  }

  TEST(
    EnvironmentSpec,
    MergeTakesOnlyTheGivenFields
  )
  {
    Spec base;
    base.given = kHour | kFogDensity;
    base.hour = 8.0f;
    base.fogDensity = 2.0f;
    Spec over;
    over.given = kHour | kExposureBias;
    over.hour = 20.0f;
    over.fogDensity = 7.0f; // not given: must not be taken
    over.exposureBias = -1.0f;
    const Spec merged = Merge(base, over);
    EXPECT_FLOAT_EQ(merged.hour, 20.0f);
    EXPECT_FLOAT_EQ(merged.fogDensity, 2.0f);
    EXPECT_FLOAT_EQ(merged.exposureBias, -1.0f);
    EXPECT_EQ(merged.given, kHour | kFogDensity | kExposureBias);
  }

  TEST(
    EnvironmentSpec,
    AKindAskedLaterEndsAnEarlierProgramme
  )
  {
    Spec base;
    base.given = kProgramme;
    base.stepCount = 1U;
    base.steps[0] = {0.0f, Weather::Storm, 1.0f};
    Spec over;
    over.given = kWeather;
    over.weather = Weather::Clear;
    const Spec merged = Merge(base, over);
    EXPECT_EQ(merged.stepCount, 0U);
    EXPECT_EQ(WeatherAt(merged, 100.0).kind, Weather::Clear);
  }

  TEST(
    EnvironmentSpec,
    TidyBringsValuesIntoRange
  )
  {
    Spec spec;
    spec.hour = -3.0f;
    spec.dayMinutes = 0.0f;
    spec.dayShare = 5.0f;
    spec.nightLight = std::nanf("");
    spec.fogDensity = 100.0f;
    spec.haze = 100.0f;
    spec.exposureBias = -9.0f;
    spec.exposureKey = 0.01f;
    spec.stepCount = 99U;
    Tidy(spec);
    EXPECT_FLOAT_EQ(spec.hour, 21.0f);
    EXPECT_FLOAT_EQ(spec.dayMinutes, 2.0f);
    EXPECT_FLOAT_EQ(spec.dayShare, 0.9f);
    EXPECT_FLOAT_EQ(spec.nightLight, 0.5f);
    // what a map or a script asks stays readable
    EXPECT_FLOAT_EQ(spec.fogDensity, 4.0f);
    EXPECT_FLOAT_EQ(spec.haze, 4.0f);
    EXPECT_FLOAT_EQ(spec.exposureBias, -1.5f);
    EXPECT_FLOAT_EQ(spec.exposureKey, 0.5f);
    spec.nightLight = 0.01f;
    Tidy(spec);
    EXPECT_FLOAT_EQ(spec.nightLight, 0.2f);
    EXPECT_EQ(spec.stepCount, kMaxWeatherSteps);
  }

  TEST(
    EnvironmentFog,
    IsThickestJustAfterSunrise
  )
  {
    Spec spec;
    spec.dayShare = 0.5f; // sunrise at 6
    spec.fogDensity = 1.5f;
    spec.fogDawn = 3.0f;
    EXPECT_NEAR(FogDensityAt(spec, 6.5f), 4.5f, 1.0e-3f);
    EXPECT_NEAR(FogDensityAt(spec, 12.0f), 1.5f, 1.0e-3f);
    EXPECT_NEAR(FogDensityAt(spec, 0.0f), 1.5f, 1.0e-3f);
    EXPECT_GT(FogDensityAt(spec, 7.5f), 1.5f);
  }

  TEST(
    EnvironmentExposure,
    TheNightKeepsItsDark
  )
  {
    Spec spec;
    // the meter's aim falls with the hour's light, so it does not lift the night back up to a day
    EXPECT_FLOAT_EQ(ExposureKeyAt(spec, 1.0f), 1.0f);
    EXPECT_FLOAT_EQ(ExposureKeyAt(spec, 0.37f), 0.37f);
    EXPECT_FLOAT_EQ(ExposureKeyAt(spec, 0.0f), 0.02f);
    spec.exposureKey = 2.0f;
    EXPECT_FLOAT_EQ(ExposureKeyAt(spec, 0.5f), 1.0f);
    spec.exposureKey = 1.0f;
    // a share of the picture's brightness and the part of the light that gives it are each other's inverse
    for (const bool film : {false, true}) {
      for (const float power : {1.0f, 2.2f}) {
        EXPECT_NEAR(LightShare(1.0f, power, film), 1.0f, 1.0e-4f);
        float last = 0.0f;
        for (float share = 0.1f; share < 1.05f; share += 0.1f) {
          const float light = LightShare(share, power, film);
          EXPECT_GT(light, last);
          EXPECT_NEAR(PictureShare(light, power, film), share, 1.0e-3f) << share;
          last = light;
        }
      }
    }
    EXPECT_NEAR(LightShare(0.5f, 1.0f, false), 0.5f, 1.0e-4f);
    EXPECT_NEAR(LightShare(0.5f, 2.2f, false), std::pow(0.5f, 2.2f), 1.0e-4f);
    EXPECT_NEAR(LightShare(0.5f, 2.2f, true), 0.290f, 0.005f);
    spec.exposureBias = 1.0f;
    EXPECT_FLOAT_EQ(ExposureGain(spec), 2.0f);
    spec.exposureBias = -1.0f;
    EXPECT_FLOAT_EQ(ExposureGain(spec), 0.5f);
  }
} // namespace
