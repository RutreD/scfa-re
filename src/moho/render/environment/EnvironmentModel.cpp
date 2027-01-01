// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/environment/EnvironmentModel.h"

#include <algorithm>
#include <cmath>

namespace moho::environment
{
  namespace
  {
    constexpr float kPi = 3.14159265358979f;
    /**
     * A light is fading out under this height, taken against the sun's height at noon.
     */
    constexpr float kHorizonBand = 0.3f;
    /**
     * The lowest the light's direction goes, as a sine: lower and shadows run across the whole map.
     */
    constexpr float kLowestLight = 0.17f;
    /**
     * How bright level ground stays against noon, as the eye sees it: with the sun at the horizon, and with the
     * sun a good way up. The sky makes up what the sun loses down to these.
     */
    constexpr float kDuskLight = 0.6f;
    constexpr float kLowSunLight = 0.85f;
    /**
     * How much of the hour's colour that made-up sky light carries: the rest is white, as a sky's light is paler
     * than the low sun's or the moon's.
     */
    constexpr float kSkyTint = 0.6f;

    [[nodiscard]] float Smooth(
      const float from,
      const float to,
      const float x
    ) noexcept
    {
      const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
      return t * t * (3.0f - 2.0f * t);
    }

    [[nodiscard]] float Mix(
      const float a,
      const float b,
      const float t
    ) noexcept
    {
      return a + (b - a) * t;
    }

    [[nodiscard]] float Luminance(
      const float rgb[3]
    ) noexcept
    {
      return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
    }

    [[nodiscard]] std::uint32_t Hash(
      std::uint32_t x
    ) noexcept
    {
      x ^= x >> 16U;
      x *= 0x7feb352dU;
      x ^= x >> 15U;
      x *= 0x846ca68bU;
      x ^= x >> 16U;
      return x;
    }

    /**
     * 0 to 1 from a hash.
     */
    [[nodiscard]] float Unit(
      const std::uint32_t x
    ) noexcept
    {
      return static_cast<float>(Hash(x) >> 8U) * (1.0f / 16777216.0f);
    }
  } // namespace

  float HourAt(
    const Spec& spec,
    const double gameSeconds
  ) noexcept
  {
    if (spec.cycle == 0U) {
      return WrapHour(spec.hour);
    }
    const double daySeconds = static_cast<double>(std::max(spec.dayMinutes, 2.0f)) * 60.0;
    const double days = std::max(gameSeconds, 0.0) / daySeconds;
    const double hour = static_cast<double>(spec.hour) + (days - std::floor(days)) * 24.0;
    return WrapHour(static_cast<float>(hour));
  }

  namespace
  {
    /**
     * The film curve of the HDR pass (HdrShader.h), and the level its shares are worked out at: the brightness
     * automatic exposure brings a frame to (ren_HdrAutoKey).
     */
    constexpr float kFilmLevel = 0.065f;

    [[nodiscard]] float Film(
      const float x
    ) noexcept
    {
      return std::min(x * (8.7364f * x + 0.6491f) / (x * (8.4619f * x + 2.0395f) + 1.0f), 1.0f);
    }
  } // namespace

  float LightShare(
    const float shareIn,
    const float lightPower,
    const bool film
  ) noexcept
  {
    const float share = std::clamp(shareIn, 0.0f, 2.0f);
    const float power = std::clamp(lightPower, 1.0f, 3.0f);
    float linear = std::pow(share, 2.2f);
    if (film) {
      // the level the curve maps to that part of what it makes of the reference level: one root of a quadratic
      const float target = std::min(Film(kFilmLevel) * linear, 0.98f);
      const float a = 8.7364f - 8.4619f * target;
      const float b = 0.6491f - 2.0395f * target;
      const float c = -target;
      linear = (-b + std::sqrt(std::max(b * b - 4.0f * a * c, 0.0f))) / (2.0f * a) / kFilmLevel;
    }
    return std::pow(linear, power / 2.2f);
  }

  float PictureShare(
    const float ratio,
    const float lightPower,
    const bool film
  ) noexcept
  {
    const float power = std::clamp(lightPower, 1.0f, 3.0f);
    const float linear = std::pow(std::max(ratio, 0.0f), 2.2f / power);
    return std::pow(film ? Film(kFilmLevel * linear) / Film(kFilmLevel) : linear, 1.0f / 2.2f);
  }

  float LevelLight(
    const Light& light,
    const float height,
    const LightSums& sums
  ) noexcept
  {
    const float power = std::clamp(sums.power, 1.0f, 3.0f);
    const auto linear = [power](const float colour) {
      return std::pow(std::max(colour, 0.0f), power);
    };
    return sums.sun * linear(Luminance(light.colour)) * std::max(height, 0.0f) +
      sums.ambience * linear(Luminance(light.ambience)) + sums.fill * linear(Luminance(light.shadowFill));
  }

  HourLook HourLookAt(
    const Light& map,
    const Light& now,
    const LightSums& sums,
    const float strength
  ) noexcept
  {
    HourLook look;
    const auto linear = [&sums](const float colour) {
      return std::pow(std::max(colour, 0.0f), sums.power);
    };
    // Open level ground under the hour's light against the same under the map's own, added up the same way.
    const auto level = [&](const Light& light, const float height, const int k) {
      return sums.sun * linear(light.colour[k]) * height + sums.ambience * linear(light.ambience[k]) +
        sums.fill * linear(light.shadowFill[k]);
    };
    const float mapLength = std::sqrt(
      map.direction[0] * map.direction[0] + map.direction[1] * map.direction[1] + map.direction[2] * map.direction[2]
    );
    const float mapHeight = mapLength > 1.0e-4f ? std::max(map.direction[1] / mapLength, 0.0f) : 1.0f;
    const float hourHeight = std::max(now.direction[1], 0.0f);
    for (int k = 0; k < 3; ++k) {
      const float noon = level(map, mapHeight, k);
      look.groundShare[k] = std::clamp(level(now, hourHeight, k) / std::max(noon, 1.0e-4f), 0.02f, 4.0f);
      look.displayTint[k] = std::clamp(PictureShare(look.groundShare[k], sums.power, sums.film), 0.02f, 1.5f);
    }
    // A surface that takes this as its whole light would show the hour's colour harder than lit ground does.
    const float grey = Luminance(look.displayTint);
    for (int k = 0; k < 3; ++k) {
      look.displayTint[k] = grey + (look.displayTint[k] - grey) * 0.7f;
      look.lightTint[k] = LightShare(look.displayTint[k], 2.2f, sums.film);
    }
    look.nightShare = std::clamp(2.0f - 2.0f * grey, 0.0f, 1.0f);
    for (int k = 0; k < 3; ++k) {
      const float light = map.colour[k] * mapHeight + map.ambience[k];
      look.nightGround[k] = std::max(strength * light + map.shadowFill[k] * (1.0f - light), 0.0f) * look.nightShare;
    }
    return look;
  }

  float NoonGain(
    const float displayTint
  ) noexcept
  {
    return std::max(1.0f / std::clamp(displayTint, 0.1f, 1.0f) - 1.0f, 0.0f);
  }

  Sky SkyAt(
    const Spec& spec,
    const Light& map,
    const float hourIn,
    const LightSums& sums
  ) noexcept
  {
    const float hour = WrapHour(hourIn);
    const float dayHours = 24.0f * std::clamp(spec.dayShare, 0.3f, 0.9f);
    const float nightHours = 24.0f - dayHours;
    // The angle along the sun's circle: 0 at noon, a quarter turn at sunset and at sunrise, half a turn at midnight.
    // The day takes its share of the hours and the night the rest, so the sun is quicker through the short one.
    const float fromNoon = hour >= 12.0f ? hour - 12.0f : hour + 12.0f; // hours since the last noon
    float angle;
    if (fromNoon <= 0.5f * dayHours) {
      angle = fromNoon / (0.5f * dayHours) * (0.5f * kPi);
    } else if (fromNoon < 0.5f * dayHours + nightHours) {
      angle = 0.5f * kPi + (fromNoon - 0.5f * dayHours) / nightHours * kPi;
    } else {
      angle = 1.5f * kPi + (fromNoon - 0.5f * dayHours - nightHours) / (0.5f * dayHours) * (0.5f * kPi);
    }

    // The map's sun, and the level direction a quarter turn from it: the two span the sun's circle.
    float noon[3] = {map.direction[0], map.direction[1], map.direction[2]};
    float length = std::sqrt(noon[0] * noon[0] + noon[1] * noon[1] + noon[2] * noon[2]);
    if (!(length > 1.0e-4f)) {
      noon[0] = 0.0f;
      noon[1] = 1.0f;
      noon[2] = 0.0f;
      length = 1.0f;
    }
    for (float& v : noon) {
      v /= length;
    }
    if (noon[1] < 0.05f) {
      // a map whose sun lies on the horizon, or under it, still gets a day
      const float flat = std::sqrt(noon[0] * noon[0] + noon[2] * noon[2]);
      const float keep = flat > 1.0e-4f ? std::sqrt(1.0f - 0.05f * 0.05f) / flat : 0.0f;
      noon[0] *= keep;
      noon[2] *= keep;
      noon[1] = 0.05f;
    }
    float level[3] = {noon[2], 0.0f, -noon[0]}; // up crossed with noon
    const float levelLength = std::sqrt(level[0] * level[0] + level[2] * level[2]);
    if (levelLength > 1.0e-4f) {
      level[0] /= levelLength;
      level[2] /= levelLength;
    } else {
      level[0] = 1.0f; // the sun is straight overhead: any level direction does
      level[2] = 0.0f;
    }
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    const float sun[3] = {noon[0] * c + level[0] * s, noon[1] * c, noon[2] * c + level[2] * s};

    Sky sky;
    // Everything below goes by the sun's height against its height at noon, so that noon gives the map's own light
    // back exactly, however low the map put its sun.
    const float height = sun[1] / noon[1];
    sky.sunHeight = height;
    sky.daylight = Smooth(-0.25f, 0.35f, height);
    const bool night = height < 0.0f;
    sky.moon = night ? 1.0f : 0.0f;

    // The light's direction: the sun, or the moon opposite it, never lower than a floor over the horizon.
    float direction[3] = {night ? -sun[0] : sun[0], std::fabs(sun[1]), night ? -sun[2] : sun[2]};
    const float lowest = std::min(kLowestLight, noon[1]);
    if (direction[1] < lowest) {
      const float flat = std::sqrt(direction[0] * direction[0] + direction[2] * direction[2]);
      const float keep = flat > 1.0e-4f ? std::sqrt(1.0f - lowest * lowest) / flat : 0.0f;
      direction[0] *= keep;
      direction[2] *= keep;
      direction[1] = lowest;
    }
    std::copy(direction, direction + 3, sky.light.direction);

    // Its strength falls to nothing at the horizon, where sun and moon change places.
    const float strength = Smooth(0.0f, kHorizonBand, std::fabs(height));
    const float nightLight = std::clamp(spec.nightLight, 0.05f, 1.0f);
    const float mapSun = Luminance(map.colour);
    // A low sun is warm: the dusk colour comes in under about half of the way up.
    const float warm = Smooth(0.6f, 0.1f, height) * (1.0f - sky.moon);
    for (int k = 0; k < 3; ++k) {
      const float day = map.colour[k] * Mix(1.0f, spec.duskColour[k], warm);
      const float moonlight = mapSun * spec.nightColour[k] * nightLight;
      sky.light.colour[k] = (night ? moonlight : day) * strength;
    }
    sky.strength = mapSun > 1.0e-4f ? Luminance(sky.light.colour) / mapSun : strength;

    // The light of the sky itself: the map's by day, dimmer and in the night's colour by night, warm in between.
    const float nightSky = std::clamp(0.25f + 0.75f * nightLight, 0.0f, 1.0f);
    const float dusk = Smooth(-0.25f, 0.1f, height) * Smooth(0.6f, 0.2f, height) * 0.35f;
    const auto shade = [&](const float from[3], float to[3]) {
      const float grey = Luminance(from);
      for (int k = 0; k < 3; ++k) {
        const float day = from[k] * Mix(1.0f, spec.duskColour[k] * 1.15f, dusk);
        const float dark = grey * spec.nightColour[k] * nightSky;
        to[k] = Mix(dark, day, sky.daylight);
      }
    };
    shade(map.ambience, sky.light.ambience);
    shade(map.shadowFill, sky.light.shadowFill);

    // Level ground keeps a set share of noon's brightness through the evening, at dusk and by night, however the
    // map splits its light between sun and sky: the sky's light makes up the rest, in the hour's colour. Light
    // adds up as the lighting in use adds it; the shares are as the eye sees them in the picture.
    const float power = std::clamp(sums.power, 1.0f, 3.0f);
    const float dayLight = LevelLight(map, noon[1], sums);
    float share = Mix(nightLight, std::max(kDuskLight, nightLight), Smooth(-0.25f, 0.1f, height));
    share = Mix(share, std::max(kLowSunLight, share), Smooth(0.1f, 0.6f, height));
    // what the hour's sun or moon and the fill colour give, and the ambience that brings the sum to the share
    Light other = sky.light;
    std::fill(other.ambience, other.ambience + 3, 0.0f);
    const float given = LevelLight(other, direction[1], sums);
    const float skyNow = Luminance(sky.light.ambience);
    const float skyWanted = std::pow(
      std::max(dayLight * LightShare(share, power, sums.film) - given, 0.0f) / std::max(sums.ambience, 1.0e-3f),
      1.0f / power
    );
    if (skyNow < skyWanted) {
      float tint[3];
      for (int k = 0; k < 3; ++k) {
        const float day = (mapSun > 1.0e-4f ? map.colour[k] / mapSun : 1.0f) * Mix(1.0f, spec.duskColour[k], warm);
        tint[k] = Mix(1.0f, Mix(spec.nightColour[k], day, sky.daylight), kSkyTint);
      }
      const float more = (skyWanted - skyNow) / std::max(Luminance(tint), 1.0e-4f);
      for (int k = 0; k < 3; ++k) {
        sky.light.ambience[k] += more * tint[k];
      }
    }
    return sky;
  }

  WeatherNow WeatherAt(
    const Spec& spec,
    const double gameSeconds
  ) noexcept
  {
    WeatherNow now;
    if (spec.stepCount == 0U) {
      now.kind = spec.weather;
      now.amount = spec.weatherAmount;
      return now;
    }
    double minute = std::max(gameSeconds, 0.0) / 60.0;
    if (spec.loopMinutes > 0.0f) {
      minute = std::fmod(minute, static_cast<double>(spec.loopMinutes));
    }
    // The last step at or before this minute; before the first step of a looped programme, the last one still runs.
    const WeatherStep* at = nullptr;
    for (std::uint32_t k = 0; k < spec.stepCount; ++k) {
      if (static_cast<double>(spec.steps[k].minute) <= minute) {
        at = &spec.steps[k];
      }
    }
    if (at == nullptr && spec.loopMinutes > 0.0f) {
      at = &spec.steps[spec.stepCount - 1U];
    }
    if (at != nullptr) {
      now.kind = at->kind;
      now.amount = at->amount;
    }
    return now;
  }

  WeatherNow ChangingWeatherAt(
    const std::uint32_t seed,
    const double gameSeconds
  ) noexcept
  {
    WeatherNow now;
    const auto slot = static_cast<std::uint32_t>(std::max(gameSeconds, 0.0) / 240.0);
    if (slot == 0U) {
      return now;
    }
    const float pick = Unit(seed ^ (slot * 0x9e3779b9U));
    const float amount = Unit(seed + slot * 0x85ebca6bU);
    if (pick < 0.55f) {
      return now;
    }
    now.kind = pick < 0.87f ? Weather::Rain : Weather::Storm;
    now.amount = 0.5f + 0.8f * amount;
    return now;
  }

  float FogDensityAt(
    const Spec& spec,
    const float hourIn
  ) noexcept
  {
    const float hour = WrapHour(hourIn);
    const float sunrise = 12.0f - 12.0f * std::clamp(spec.dayShare, 0.3f, 0.9f);
    // Mist gathers in the hour before sunrise, is thickest half an hour after it and has burnt off two hours later.
    const float mist = Smooth(sunrise - 1.0f, sunrise + 0.5f, hour) * Smooth(sunrise + 2.5f, sunrise + 0.5f, hour);
    return spec.fogDensity * Mix(1.0f, std::max(spec.fogDawn, 1.0f), mist);
  }

  float ExposureKeyAt(
    const Spec& spec,
    const float light
  ) noexcept
  {
    return spec.exposureKey * std::clamp(light, 0.02f, 1.5f);
  }

  float ExposureGain(
    const Spec& spec
  ) noexcept
  {
    return std::exp2(std::clamp(spec.exposureBias, -3.0f, 3.0f));
  }

  std::uint32_t SeedOf(
    const char* text
  ) noexcept
  {
    std::uint32_t seed = 2166136261U;
    for (; text != nullptr && *text != '\0'; ++text) {
      char c = *text;
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      seed = (seed ^ static_cast<std::uint8_t>(c)) * 16777619U;
    }
    return seed;
  }
} // namespace moho::environment
