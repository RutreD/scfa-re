// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The map environment (docs/modding/MAP_ENVIRONMENT.md): the hour of the day, the weather, the fog and the exposure
// of the game being played, as its map's environment file, its scripts and the player's options give them. Drawn by the
// client only and worked out from game time, so every player and every replay sees the same hour and weather while
// nothing of it is in the sim. What a lobby's host picked for everyone (LobbyEnvironment.h) goes before all of them but
// the interface's scripts. The passes read it here: the terrain's light (CWldTerrainRes), Weather, Atmosphere and
// HdrRenderer. Everything is off by default. What a map or a script asks anew, and an hour that is picked, come slowly
// (Glide.h).

#include <array>
#include <cstdint>
#include <string>

#include "moho/render/environment/EnvironmentModel.h"
#include "moho/render/environment/Glide.h"
#include "moho/render/environment/LobbyEnvironment.h"

namespace moho
{
  class IWldTerrainRes;
  class CWldSession;

  extern int ren_DayNight;
  extern float ren_DayNightHour;
  extern int ren_WeatherHold;
  extern float ren_WeatherChangeSeconds;
  extern float ren_DayNightMinutes;
  extern float ren_DayNightStep;
  extern int ren_MapEnvironment;
  extern int ren_LobbyEnvironment;

  /**
   * `ren_Weather` values past the three kinds: the map's or a script's weather, and weather that changes by itself.
   */
  constexpr int kWeatherFromMap = 4;
  constexpr int kWeatherChanging = 5;

  class Environment
  {
  public:
    [[nodiscard]] static Environment& Get();

    /**
     * Once a frame on the main thread, before anything draws: this frame's hour, light, weather, fog and exposure.
     */
    void BeginFrame();

    /**
     * The light `terrain` gives this frame in place of its map's own, or null while it gives its own.
     */
    [[nodiscard]] static const environment::Sky* SkyNow(const IWldTerrainRes* terrain) noexcept;

    /**
     * While one lives on a thread, that thread reads every terrain's own light (the map editor saving a map).
     */
    class OwnLightScope
    {
    public:
      OwnLightScope() noexcept;
      ~OwnLightScope();
      OwnLightScope(const OwnLightScope&) = delete;
      OwnLightScope& operator=(const OwnLightScope&) = delete;
    };

    /**
     * The weather to draw: the lobby host's, or the player's `ren_Weather`: 0 none, 1 rain, 2 snow, 3 storm.
     */
    [[nodiscard]] int WeatherKind(int option) const noexcept;
    /**
     * How much of it falls, as a factor on the player's amount.
     */
    [[nodiscard]] float WeatherAmount(int option) const noexcept;
    /**
     * Seconds for the ground to get wet or snowed over: the map's while its weather plays, else `own`.
     */
    [[nodiscard]] float WeatherRamp(int option, float own) const noexcept;

    /**
     * Whether weather that is not there now can come later in this game, with the player's `ren_Weather`.
     */
    [[nodiscard]] bool WeatherMayCome(int own) const noexcept;
    /**
     * Seconds of game time, with the part of the tick that is drawn now.
     */
    [[nodiscard]] double GameSeconds() const noexcept
    {
      return mGameSeconds;
    }
    /**
     * What the weather's chance comes from: the map, and the number the lobby drew for this game.
     */
    [[nodiscard]] std::uint32_t WeatherSeed() const noexcept
    {
      return mSeed ^ (mLobby.seed * 0x9e3779b9U);
    }

    /**
     * Factors on the fog's density and the distance haze, and its height (`own` unless the map gives one).
     */
    [[nodiscard]] float FogDensity() const noexcept
    {
      return mFogDensity;
    }
    [[nodiscard]] float Haze() const noexcept
    {
      return mHaze;
    }
    [[nodiscard]] float FogHeight(
      float own
    ) const noexcept
    {
      return own + (mFogHeight - own) * mFogHeightShare;
    }
    [[nodiscard]] const float* FogColour() const noexcept
    {
      return mFogColour;
    }

    /**
     * Factors on the exposure and on the brightness automatic exposure aims for.
     */
    [[nodiscard]] float ExposureGain() const noexcept
    {
      return mExposureGain;
    }
    /**
     * The hour's light on open level ground against the map's own, a colour in the map's colour units: what a
     * surface drawn as a display colour (lying snow) or lit by the map's sky texture is multiplied by to take
     * part in the day. 1, 1, 1 while no day runs.
     */
    [[nodiscard]] const float* DisplayTint() const noexcept
    {
      return mLook.displayTint;
    }
    /**
     * Level ground's light now against the map's own, per colour, as the lighting in use adds it; 1 by day.
     */
    [[nodiscard]] const float* GroundShare() const noexcept
    {
      return mLook.groundShare;
    }

    /**
     * The same in linear light, for what adds the map's sky texture's light up that way.
     */
    [[nodiscard]] const float* LightTint() const noexcept
    {
      return mLook.lightTint;
    }
    /**
     * Noon's light on open level ground, per colour, by how far the night has come: what a light in the dark may show
     * the ground by, times the ground's own colour. 0, 0, 0 by day.
     */
    [[nodiscard]] const float* NightGround() const noexcept
    {
      return mLook.nightGround;
    }
    /**
     * How far the night has come in that: 0 by day, 1 once the ground shows half of noon's brightness or less.
     */
    [[nodiscard]] float NightShare() const noexcept
    {
      return mLook.nightShare;
    }
    /**
     * The water's own sun at this hour: `direction` turned as the hour turned the map's sun, `colour` dimmed and
     * tinted as it did the map's. Both stay as given while no day runs.
     */
    void WaterSun(float direction[3], float colour[3]) const noexcept;
    [[nodiscard]] float ExposureKey() const noexcept
    {
      return mExposureKey;
    }

    /**
     * The hour of the day, 0 to 24; 12 while the day does not run.
     */
    [[nodiscard]] float Hour() const noexcept
    {
      return mHour;
    }
    [[nodiscard]] bool TimeRuns() const noexcept
    {
      return mTimeOn;
    }
    /**
     * 1 in full day, 0 in full night.
     */
    [[nodiscard]] float Daylight() const noexcept
    {
      return mTimeOn ? mSky[mPublished].daylight : 1.0f;
    }
    /**
     * The game starts, or goes on at another moment: what is asked now counts at once, as if it had been so before.
     */
    [[nodiscard]] bool AtOnce() const noexcept
    {
      return mAtOnce;
    }
    /**
     * What the map's file, the sim's scripts and the interface's scripts ask for together.
     */
    [[nodiscard]] const environment::Spec& Asked() const noexcept
    {
      return mAsked;
    }
    [[nodiscard]] bool HasMapFile() const noexcept
    {
      return mHasMap;
    }

    /**
     * The interface's scripts lay `spec` over what they asked before (SetEnvironment in user Lua).
     */
    void SetUserSpec(const environment::Spec& spec);
    /**
     * Forgets what the interface's scripts asked (ResetEnvironment in user Lua).
     */
    void ResetUserSpec();
    /**
     * A beat's record of what the sim's scripts ask; `serial` changes when they asked something new.
     */
    void TakeSimSpec(const environment::Spec& spec, std::uint32_t serial);
    /**
     * `session` is going: the next game starts afresh, also when it is built at the same address.
     */
    void EndSession(const CWldSession* session) noexcept;
    /**
     * The game's sim was replaced (a jump on the replay's timeline): what the old one's scripts asked goes.
     */
    void SimReplaced() noexcept;

  private:
    /**
     * A new game or map: forgets the scripts' layers and reads the map's environment file.
     */
    void StartSession(CWldSession& session);
    void LoadMapFile(CWldSession& session);
    /**
     * What the lobby's host picked for this game, from the options it was launched with.
     */
    void ReadLobby(const CWldSession& session);
    /**
     * The player's `ren_Weather`, or "from the map" where the host picked the map's own.
     */
    [[nodiscard]] int WeatherOption(int option) const noexcept;
    void Publish(const IWldTerrainRes* terrain, const environment::Sky* sky) noexcept;
    /**
     * This frame's real time, and whether the game's own made a jump.
     */
    void FollowTime() noexcept;
    /**
     * Puts in place of `spec`'s fog, exposure and night what they have come to on their way there.
     */
    void GlideWishes(environment::Spec& spec, float seconds) noexcept;
    /**
     * The hour the player holds, or `day`'s, or noon while no day is wanted; on its way there when it was picked.
     */
    [[nodiscard]] float HourToShow(const environment::Spec& day, bool held, bool wanted) noexcept;

    const CWldSession* mSession = nullptr;
    std::string mMapName;
    std::uint32_t mSeed = 0U;
    bool mHasMap = false;
    environment::Spec mMap;
    environment::Spec mSim;
    environment::Spec mUser;
    environment::LobbyLook mLobby;
    const CWldSession* mUserOf = nullptr; // the game whose interface asked for mUser
    std::uint32_t mSimSerial = 0U;
    bool mSimSeen = false;
    environment::Spec mAsked; // the three layers over the defaults

    // This frame, for the passes.
    double mGameSeconds = 0.0;
    bool mTimeOn = false;
    float mHour = 12.0f;
    float mFogDensity = 1.0f;
    float mFogHeight = 0.0f;      // the map's or a script's
    float mFogHeightShare = 0.0f; // how far it goes before the player's own
    float mFogColour[3] = {1.0f, 1.0f, 1.0f};
    float mHaze = 1.0f;
    float mExposureGain = 1.0f;
    float mExposureKey = 1.0f;
    environment::HourLook mLook;
    /**
     * The map's own sun and the hour's, both of length 1, and the hour's colour against the map's.
     */
    float mMapSun[3]{0.0f, 1.0f, 0.0f};
    float mHourSun[3]{0.0f, 1.0f, 0.0f};
    float mSunScale[3]{1.0f, 1.0f, 1.0f};
    environment::WeatherNow mMapWeather;      // the map's or the scripts' weather now
    environment::WeatherNow mChangingWeather; // the weather that changes by itself, now
    bool mWeatherAsked = false;
    environment::LobbyWeather mHostWeather = environment::LobbyWeather::Own; // who says what falls, this frame
    environment::WeatherNow mHostNow; // the host's weather now, for a kind the host picked or kinds that take turns
    float mWeatherRamp = 60.0f;

    /**
     * What is on its way to a new wish.
     */
    double mLastFrame = -1.0; // the wall clock
    double mLastGameSeconds = 0.0;
    float mStep = 0.0f; // seconds of real time since the last frame
    float mAtOnceLeft = 0.0f;
    bool mAtOnce = true;
    std::array<environment::Glide, 16> mGlides; // GlideWishes' numbers, in its order
    environment::Glide mFogHeightGiven;
    environment::Glide mFogHeightGlide;
    bool mFogHeightWas = false;
    environment::HourTravel mHourTravel;
    std::array<float, 4> mHourSource{};
    float mSinceSunMoved = 0.0f;

    /**
     * The light: two copies, so a thread that is still reading last frame's is not written under.
     */
    environment::Sky mSky[2];
    int mPublished = 0;
    bool mSkyValid = false;
    int mLoggedMode = -1;
  };
} // namespace moho
