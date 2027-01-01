// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The arithmetic of the map environment (docs/modding/MAP_ENVIRONMENT.md): what a map or a script asks for (`Spec`),
// and what that makes of the sun, the weather, the fog and the exposure at a moment of game time. Plain values in,
// plain values out: nothing here knows the session, the renderer or Lua, so the tests can run it.

#include <array>
#include <cstddef>
#include <cstdint>

namespace moho::environment
{
  enum class Weather : std::uint8_t
  {
    Clear = 0,
    Rain = 1,
    Snow = 2,
    Storm = 3,
  };

  /**
   * From this minute of game time on, this weather.
   */
  struct WeatherStep
  {
    float minute = 0.0f;
    Weather kind = Weather::Clear;
    float amount = 1.0f; // how much falls, 0.1 to 3
  };

  constexpr std::size_t kMaxWeatherSteps = 16U;

  /**
   * The fields of a `Spec` that were given; the others keep what an earlier layer or the default says.
   */
  enum Field : std::uint32_t
  {
    kCycle = 1U << 0U,
    kHour = 1U << 1U,
    kDayMinutes = 1U << 2U,
    kDayShare = 1U << 3U,
    kNightLight = 1U << 4U,
    kNightColour = 1U << 5U,
    kDuskColour = 1U << 6U,
    kWeather = 1U << 7U,
    kWeatherAmount = 1U << 8U,
    kWeatherRamp = 1U << 9U,
    kProgramme = 1U << 10U,
    kFogDensity = 1U << 11U,
    kFogHeight = 1U << 12U,
    kFogColour = 1U << 13U,
    kFogDawn = 1U << 14U,
    kHaze = 1U << 15U,
    kExposureBias = 1U << 16U,
    kExposureKey = 1U << 17U,
    kTimeFields = kCycle | kHour | kDayMinutes | kDayShare | kNightLight | kNightColour | kDuskColour,
    kWeatherFields = kWeather | kWeatherAmount | kWeatherRamp | kProgramme,
    kFogFields = kFogDensity | kFogHeight | kFogColour | kFogDawn | kHaze,
    kExposureFields = kExposureBias | kExposureKey,
  };

  /**
   * What a map file or a script asks of the environment. Only the fields named in `given` count. Trivially copyable:
   * the sim hands it to the renderer as a record of the tick.
   */
  struct Spec
  {
    std::uint32_t given = 0U;

    /**
     * Time of day.
     */
    std::uint32_t cycle = 1U; // 1: the hour runs with game time from `hour`; 0: it stays at `hour`
    float hour = 10.0f;       // 0 to 24; 12 is noon, when the sun stands where the map put it
    float dayMinutes = 30.0f; // minutes of game time a whole day and night take
    float dayShare = 0.65f;   // the part of that the sun is up, 0.3 to 0.9
    float nightLight = 0.5f;  // the moon's light against the sun's, 0.2 to 1
    float nightColour[3] = {0.62f, 0.74f, 1.0f};
    float duskColour[3] = {1.0f, 0.56f, 0.32f};

    /**
     * Weather: one kind, or a programme of steps (the programme wins while it has steps).
     */
    Weather weather = Weather::Clear;
    float weatherAmount = 1.0f;
    float weatherRamp = 60.0f; // seconds for the ground to get wet or snowed over
    float loopMinutes = 0.0f;  // the programme starts again after this many minutes; 0 plays it once
    std::uint32_t stepCount = 0U;
    std::array<WeatherStep, kMaxWeatherSteps> steps{};

    /**
     * Fog (the height fog and haze of ren_Atmosphere).
     */
    float fogDensity = 1.0f;                 // times the player's density, 0 to 4
    float fogHeight = 0.0f;                  // world units the fog stands over the low ground; 0 keeps the player's
    float fogColour[3] = {1.0f, 1.0f, 1.0f}; // tints the fog's own colour
    float fogDawn = 1.0f;                    // how many times denser the fog is round sunrise, 1 to 4
    float haze = 1.0f;                       // times the distance haze, 0 to 4

    // Exposure (ren_Hdr).
    float exposureBias = 0.0f; // stops: +1 doubles the light, -1 halves it; -1.5 to 1.5
    float exposureKey = 1.0f;  // times the brightness automatic exposure aims for, 0.5 to 2
  };

  /**
   * Brings every given field of `spec` into its range and puts the programme's steps in order of time.
   */
  void Tidy(Spec& spec) noexcept;

  /**
   * `over`'s given fields laid over `base`.
   */
  [[nodiscard]] Spec Merge(const Spec& base, const Spec& over) noexcept;

  /**
   * An hour brought into 0 to 24; 12 for one that is no number.
   */
  [[nodiscard]] float WrapHour(float hour) noexcept;

  /**
   * The hour of the day, 0 to 24, after `gameSeconds` of game time.
   */
  [[nodiscard]] float HourAt(const Spec& spec, double gameSeconds) noexcept;

  /**
   * The map's own light, as its file gives it; `direction` points at the sun.
   */
  struct Light
  {
    float direction[3] = {0.0f, 1.0f, 0.0f};
    float colour[3] = {1.0f, 1.0f, 1.0f};
    float ambience[3] = {0.0f, 0.0f, 0.0f};
    float shadowFill[3] = {0.0f, 0.0f, 0.0f};
  };

  /**
   * The light at an hour, with what the other passes need to know about it.
   */
  struct Sky
  {
    Light light;            // the sun by day, the moon by night
    float daylight = 1.0f;  // 1 in full day, 0 in full night, between through dusk and dawn
    float moon = 0.0f;      // 1 while the light is the moon's
    float sunHeight = 1.0f; // the sun's height against its height at noon; below 0 when it is under the horizon
    float strength = 1.0f;  // the light's brightness against the map's own sun, for what shines by it
  };

  /**
   * How the lighting in use adds a map's light up on open level ground, and what the picture then passes.
   */
  struct LightSums
  {
    float power = 2.2f; // what colours are raised to before they are added: 2.2 the modern lighting, 1 the classic
    bool film = false;  // the picture then passes the film curve
    // how much the sun's colour, the ambience and the shadows' fill colour each count
    float sun = 1.0f;
    float ambience = 1.0f;
    float fill = 0.0f;
  };

  /**
   * The light at `hour` on a day that has the map's own light at noon. The sun travels a circle through the place the
   * map put it, level with the horizon there, so noon looks as the map's author saw it; the moon stands opposite.
   * Either light fades to nothing as it meets the horizon, where the other takes over.
   * The share of noon's brightness that level ground keeps at dusk and by night is met in `sums`' terms.
   */
  [[nodiscard]] Sky SkyAt(const Spec& spec, const Light& map, float hour, const LightSums& sums = {}) noexcept;

  /**
   * `light` on open level ground under a sun `height` up (its direction's upward part), added up as `sums` says.
   */
  [[nodiscard]] float LevelLight(const Light& light, float height, const LightSums& sums) noexcept;

  /**
   * The part of noon's light, in the units a lighting with `lightPower` adds up, that shows as `share` of noon's
   * brightness in the picture. The film curve darkens a dim picture more than a bright one, so with `film` it is
   * the part that gives the share for ground at the brightness automatic exposure aims for.
   */
  [[nodiscard]] float LightShare(float share, float lightPower, bool film) noexcept;

  /**
   * The other way round: the share of noon's brightness in the picture for `ratio` of noon's light.
   */
  [[nodiscard]] float PictureShare(float ratio, float lightPower, bool film) noexcept;

  /**
   * How open level ground looks at an hour against its look at noon, per colour.
   */
  struct HourLook
  {
    float groundShare[3] = {1.0f, 1.0f, 1.0f}; // of noon's light, as the lighting in use adds it up
    float displayTint[3] = {1.0f, 1.0f, 1.0f}; // of noon's brightness in the picture
    float lightTint[3] = {1.0f, 1.0f, 1.0f};   // the light that shows as displayTint
    float nightShare = 0.0f;                   // how far the night has come: 1 from half of noon's brightness down
    float nightGround[3] = {0.0f, 0.0f, 0.0f}; // noon's light as the terrain shaders add it up, times nightShare
  };

  /**
   * The look under `now`, SkyAt's light for the hour; `strength` is the map's lighting multiplier.
   */
  [[nodiscard]] HourLook HourLookAt(const Light& map, const Light& now, const LightSums& sums, float strength) noexcept;

  /**
   * How much more light ground that shows as `displayTint` of its noon look has at noon: 0 by day.
   */
  [[nodiscard]] float NoonGain(float displayTint) noexcept;

  struct WeatherNow
  {
    Weather kind = Weather::Clear;
    float amount = 1.0f;
  };

  /**
   * The spec's weather after `gameSeconds`: its programme's step at that time, or its one kind.
   */
  [[nodiscard]] WeatherNow WeatherAt(const Spec& spec, double gameSeconds) noexcept;

  /**
   * Weather nobody wrote: clear spells, rain and now and then a storm, in slots of four minutes drawn from `seed`
   * (the same on every client for the same map). The first slot is clear.
   */
  [[nodiscard]] WeatherNow ChangingWeatherAt(std::uint32_t seed, double gameSeconds) noexcept;

  /**
   * How many times denser the fog is at `hour`: the spec's density, more round sunrise by its dawn value.
   */
  [[nodiscard]] float FogDensityAt(const Spec& spec, float hour) noexcept;

  /**
   * What automatic exposure's aim is multiplied by: the spec's key times `light`, the hour's light against noon's
   * as the exposure meters it, so the meter leaves the hour as dark as its light made it.
   */
  [[nodiscard]] float ExposureKeyAt(const Spec& spec, float light) noexcept;

  /**
   * The factor the spec's exposure bias multiplies light by (2 to the power of its stops).
   */
  [[nodiscard]] float ExposureGain(const Spec& spec) noexcept;

  /**
   * A number for a map's name, the same on every system.
   */
  [[nodiscard]] std::uint32_t SeedOf(const char* text) noexcept;
} // namespace moho::environment
