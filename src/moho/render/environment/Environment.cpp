// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/environment/Environment.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/environment/EnvironmentLua.h"
#include "moho/render/lighting/ModernLighting.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"

namespace moho
{
  int ren_DayNight = 0;
  float ren_DayNightHour = -1.0f;
  float ren_DayNightMinutes = 0.0f;
  float ren_DayNightStep = 0.25f;
  int ren_WeatherHold = -1;
  float ren_WeatherChangeSeconds = 25.0f;
  int ren_MapEnvironment = 1;
  int ren_LobbyEnvironment = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_DayNight(
      "ren_DayNight",
      "Day and night (docs/modding/MAP_ENVIRONMENT.md): 0 (the default) the map's own sun all game; 1 the hours the "
      "map's environment file or its scripts give, and the map's own sun where they give none; 2 every map gets a "
      "day, the map's when it has one. The hour follows game time, so every player and replay sees the same.",
      &ren_DayNight
    );
    TConVar<float> gTConVar_ren_DayNightHour(
      "ren_DayNightHour",
      "Day and night: holds the hour of the day at this value, 0 to 24 (12 is noon, the map's own sun), whatever "
      "ren_DayNight says; -1 (the default) lets it run.",
      &ren_DayNightHour
    );
    TConVar<float> gTConVar_ren_DayNightMinutes(
      "ren_DayNightMinutes",
      "Day and night: minutes of game time a whole day and night take, 2 to 1440; 0 (the default) takes the map's, "
      "or 30.",
      &ren_DayNightMinutes
    );
    TConVar<float> gTConVar_ren_DayNightStep(
      "ren_DayNightStep",
      "Day and night: the sun's direction moves in steps of this many degrees (0.25 the default, 0.02 to 5), since "
      "the fog's shafts and the hills' shadows are worked out again for each new direction; its colour changes "
      "every frame.",
      &ren_DayNightStep
    );
    TConVar<int> gTConVar_ren_WeatherHold(
      "ren_WeatherHold",
      "Weather: holds it at 0 none, 1 rain, 2 snow or 3 storm, whatever ren_Weather, the map or the lobby's host say; "
      "-1 (the default) leaves it to them.",
      &ren_WeatherHold
    );
    TConVar<float> gTConVar_ren_WeatherChangeSeconds(
      "ren_WeatherChangeSeconds",
      "Weather and the map environment: seconds of real time for a storm to come out of a clear sky or to go, 25 the "
      "default; rain and snow take about 0.7 of it. Fog, haze and exposure that a map or a script asks for change over "
      "the same time. 0 at once.",
      &ren_WeatherChangeSeconds
    );
    TConVar<int> gTConVar_ren_MapEnvironment(
      "ren_MapEnvironment",
      "1 (the default) takes the fog and the exposure a map's environment file or its scripts ask for "
      "(docs/modding/MAP_ENVIRONMENT.md), where ren_Atmosphere and ren_Hdr are on; 0 keeps the player's own.",
      &ren_MapEnvironment
    );
    TConVar<int> gTConVar_ren_LobbyEnvironment(
      "ren_LobbyEnvironment",
      "1 (the default) shows the weather and the time of day the lobby's host picked for everyone "
      "(docs/playing/LOBBY_WEATHER.md), whatever ren_Weather and ren_DayNight say; 0 keeps the player's own.",
      &ren_LobbyEnvironment
    );

    /**
     * A game option's text, as the lobby sent it; empty when the game has none.
     */
    [[nodiscard]] std::string OptionText(
      const LuaPlus::LuaObject& options,
      const char* const key
    )
    {
      const LuaPlus::LuaObject value = options[key];
      return value.IsString() ? std::string(value.GetString()) : std::string();
    }

    /**
     * What the terrain's getters read: the terrain whose light is replaced, and the light. Written by BeginFrame.
     */
    std::atomic<const IWldTerrainRes*> gTarget{nullptr};
    std::atomic<const environment::Sky*> gSky{nullptr};
    thread_local int tOwnLight = 0;

    /**
     * The sun's way to an hour that was picked, in seconds, and the steps it goes in: at most so many a second, of at
     * least so many degrees, since the fog's shafts and the computed sky are worked out again at each.
     */
    constexpr float kTravelSeconds = 6.0f;
    constexpr float kTravelStepDegrees = 0.5f;
    constexpr float kTravelStepsASecond = 30.0f;
    /**
     * After a start or a jump in the game's time the scripts ask anew within so many seconds, and all of it counts at
     * once; a game's own first seconds too.
     */
    constexpr float kAtOnceSeconds = 1.0f;
    constexpr double kFirstSeconds = 1.0;
    constexpr double kLeapSeconds = 20.0; // more game time than the fastest replay plays in a frame

    [[nodiscard]] float Dot(
      const float a[3],
      const float b[3]
    ) noexcept
    {
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }

    void Copy3(
      const moho::math::Vector3f& from,
      float to[3]
    ) noexcept
    {
      to[0] = from.x;
      to[1] = from.y;
      to[2] = from.z;
    }

    [[nodiscard]] bool EndsWith(
      const std::string& text,
      const char* const tail
    ) noexcept
    {
      const std::size_t length = std::char_traits<char>::length(tail);
      if (text.size() < length) {
        return false;
      }
      for (std::size_t k = 0; k < length; ++k) {
        char c = text[text.size() - length + k];
        if (c >= 'A' && c <= 'Z') {
          c = static_cast<char>(c - 'A' + 'a');
        }
        if (c != tail[k]) {
          return false;
        }
      }
      return true;
    }
  } // namespace

  Environment& Environment::Get()
  {
    static Environment instance;
    return instance;
  }

  const environment::Sky* Environment::SkyNow(
    const IWldTerrainRes* const terrain
  ) noexcept
  {
    if (tOwnLight != 0 || gTarget.load(std::memory_order_acquire) != terrain) {
      return nullptr;
    }
    return gSky.load(std::memory_order_acquire);
  }

  Environment::OwnLightScope::OwnLightScope() noexcept
  {
    ++tOwnLight;
  }

  Environment::OwnLightScope::~OwnLightScope()
  {
    --tOwnLight;
  }

  void Environment::Publish(
    const IWldTerrainRes* const terrain,
    const environment::Sky* const sky
  ) noexcept
  {
    if (terrain == nullptr || sky == nullptr) {
      gTarget.store(nullptr, std::memory_order_release);
      gSky.store(nullptr, std::memory_order_release);
      mSkyValid = false;
      return;
    }
    gSky.store(sky, std::memory_order_release);
    gTarget.store(terrain, std::memory_order_release);
  }

  void Environment::SetUserSpec(
    const environment::Spec& spec
  )
  {
    // A request made while a game starts is that game's, though no frame of it was drawn yet.
    const CWldSession* const session = WLD_GetActiveSession();
    if (session != mUserOf) {
      mUser = environment::Spec{};
      mUserOf = session;
    }
    mUser = environment::Merge(mUser, spec);
  }

  void Environment::ResetUserSpec()
  {
    mUser = environment::Spec{};
  }

  void Environment::TakeSimSpec(
    const environment::Spec& spec,
    const std::uint32_t serial
  )
  {
    if (mSimSeen && serial == mSimSerial) {
      return;
    }
    mSimSeen = true;
    mSimSerial = serial;
    mSim = spec;
    environment::Tidy(mSim);
  }

  void Environment::EndSession(
    const CWldSession* const session
  ) noexcept
  {
    if (session == mUserOf) {
      mUser = environment::Spec{};
      mUserOf = nullptr;
    }
    if (session != mSession) {
      return;
    }
    mSession = nullptr;
    mMapName.clear();
    SimReplaced();
    Publish(nullptr, nullptr);
  }

  void Environment::SimReplaced() noexcept
  {
    mSim = environment::Spec{};
    mSimSeen = false;
    mAtOnceLeft = kAtOnceSeconds;
  }

  void Environment::FollowTime() noexcept
  {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    mStep = mLastFrame < 0.0 ? 0.0f : static_cast<float>(std::clamp(now - mLastFrame, 0.0, 0.25));
    mLastFrame = now;
    if (mGameSeconds < mLastGameSeconds - 1.0 || mGameSeconds > mLastGameSeconds + kLeapSeconds) {
      mAtOnceLeft = kAtOnceSeconds;
    }
    mLastGameSeconds = mGameSeconds;
    mAtOnce = mAtOnceLeft > 0.0f || mGameSeconds < kFirstSeconds;
    mAtOnceLeft = std::max(mAtOnceLeft - mStep, 0.0f);
  }

  void Environment::GlideWishes(
    environment::Spec& spec,
    const float seconds
  ) noexcept
  {
    std::size_t next = 0U;
    const auto follow = [&](float& wish) {
      wish = mGlides[next++].To(wish, mStep, seconds);
    };
    for (float* const wish :
         {&spec.fogDensity,
          &spec.fogDawn,
          &spec.haze,
          &spec.exposureBias,
          &spec.exposureKey,
          &spec.nightLight,
          &spec.dayShare}) {
      follow(*wish);
    }
    for (std::size_t k = 0U; k < 3U; ++k) {
      follow(spec.fogColour[k]);
      follow(spec.nightColour[k]);
      follow(spec.duskColour[k]);
    }
    // A height of 0 is the player's own, which only the fog's pass knows: how far the map's goes before it glides, and
    // the map's height starts where it is asked for.
    mFogHeightShare = mFogHeightGiven.To(spec.fogHeight > 0.0f ? 1.0f : 0.0f, mStep, seconds);
    if (spec.fogHeight > 0.0f) {
      mFogHeight = mFogHeightGlide.To(spec.fogHeight, mStep, mFogHeightWas ? seconds : 0.0f);
    }
    mFogHeightWas = mFogHeightShare > 0.0f;
  }

  float Environment::HourToShow(
    const environment::Spec& day,
    const bool held,
    const bool wanted
  ) noexcept
  {
    const float hour = !wanted ? 12.0f
      : held                   ? environment::WrapHour(std::fmod(std::max(ren_DayNightHour, 0.0f), 24.0f))
                               : environment::HourAt(day, mGameSeconds);
    // What the hour comes from: a change of any of it is a pick, and else the day just goes on.
    const std::array<float, 4> source = {
      !wanted  ? -2.0f
        : held ? ren_DayNightHour
               : -1.0f,
      wanted && !held ? day.hour : 0.0f,
      wanted && !held ? day.dayMinutes : 0.0f,
      wanted && !held ? static_cast<float>(day.cycle) : 0.0f
    };
    const bool picked = source != mHourSource;
    mHourSource = source;
    const float seconds = mAtOnce || ren_WeatherChangeSeconds <= 0.0f ? 0.0f : kTravelSeconds;
    return mHourTravel.To(hour, picked, mStep, seconds);
  }

  void Environment::LoadMapFile(
    CWldSession& session
  )
  {
    mHasMap = false;
    mMap = environment::Spec{};
    if (session.mState == nullptr || !EndsWith(mMapName, ".scmap")) {
      return;
    }
    const std::string path = mMapName.substr(0, mMapName.size() - 6U) + "_environment.lua";
    // The game path to where the file is, on disk or in an archive; empty when no mounted folder has it.
    fa::string found{};
    if (FWaitHandleSet* const files = FILE_GetWaitHandleSet(); files != nullptr && files->mHandle != nullptr) {
      (void)files->mHandle->FindFile(&found, path.c_str(), nullptr);
    }
    if (found.empty() || DISK_MemoryMapFile(found.c_str()).mBegin == nullptr) {
      scfa::Logf("Environment: the map has no environment file (%s)", path.c_str());
      return;
    }
    // The file runs with an empty table for its globals: it is data, and reads nothing of the interface's state.
    LuaPlus::LuaState* const state = session.mState;
    LuaPlus::LuaObject globals;
    globals.AssignNewTable(state, 0, 0);
    if (!SCR_LuaDoFile(state, found.c_str(), &globals)) {
      return;
    }
    const LuaPlus::LuaObject table = globals["Environment"];
    if (!table.IsTable()) {
      scfa::Warnf("Environment: %s sets no table named Environment", path.c_str());
      return;
    }
    lua_State* const raw = state->m_state;
    const int top = lua_gettop(raw);
    table.PushStack(state);
    std::string problems;
    mHasMap = environment::ReadSpec(raw, lua_gettop(raw), mMap, problems);
    lua_settop(raw, top);
    if (!problems.empty()) {
      scfa::Warnf("Environment: %s: %s", path.c_str(), problems.c_str());
    }
    const std::uint32_t given = mMap.given;
    scfa::Logf(
      "Environment: %s gives%s%s%s%s%s",
      path.c_str(),
      (given & environment::kTimeFields) != 0U ? " the time of day," : "",
      (given & environment::kWeatherFields) != 0U ? " the weather," : "",
      (given & environment::kFogFields) != 0U ? " the fog," : "",
      (given & environment::kExposureFields) != 0U ? " the exposure," : "",
      given == 0U ? " nothing" : " as the player's options allow"
    );
  }

  void Environment::ReadLobby(
    const CWldSession& session
  )
  {
    mLobby = environment::LobbyLook{};
    const LuaPlus::LuaObject scenario = session.GetScenarioInfo();
    if (!scenario.IsTable()) {
      return;
    }
    const LuaPlus::LuaObject options = scenario["Options"];
    if (!options.IsTable()) {
      return;
    }
    const std::string weather = OptionText(options, "ScfaWeather");
    const std::string weatherMinutes = OptionText(options, "ScfaWeatherMinutes");
    const std::string time = OptionText(options, "ScfaTimeOfDay");
    const std::string dayMinutes = OptionText(options, "ScfaDayMinutes");
    const std::string seed = OptionText(options, "ScfaWeatherSeed");
    mLobby = environment::ReadLobbyLook({weather, weatherMinutes, time, dayMinutes, seed});
    if (mLobby.weather != environment::LobbyWeather::Own || mLobby.time != environment::LobbyTime::Own) {
      scfa::Logf(
        "Environment: the lobby's host picked weather '%.32s' (every %.0f minutes) and time of day '%.32s' (a day "
        "takes %.0f)%s",
        weather.c_str(),
        mLobby.weatherMinutes,
        time.c_str(),
        mLobby.dayMinutes,
        ren_LobbyEnvironment != 0 ? "" : "; this player keeps their own"
      );
    }
  }

  void Environment::StartSession(
    CWldSession& session
  )
  {
    mSession = &session;
    mMapName = session.mMapName.c_str();
    mSeed = environment::SeedOf(mMapName.c_str());
    SimReplaced();
    if (mUserOf != &session) {
      mUser = environment::Spec{};
      mUserOf = nullptr;
    }
    mSkyValid = false;
    ReadLobby(session);
    LoadMapFile(session);
  }

  void Environment::BeginFrame()
  {
    CWldSession* const session = WLD_GetActiveSession();
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (session == nullptr || terrain == nullptr) {
      mSession = nullptr;
      mMapName.clear();
      mTimeOn = false;
      mHour = 12.0f;
      mFogDensity = 1.0f;
      mFogHeightShare = 0.0f;
      std::fill(mFogColour, mFogColour + 3, 1.0f);
      mHaze = 1.0f;
      mExposureGain = 1.0f;
      mExposureKey = 1.0f;
      mLook = {};
      mMapWeather = environment::WeatherNow{};
      mChangingWeather = environment::WeatherNow{};
      mWeatherAsked = false;
      mHostWeather = environment::LobbyWeather::Own;
      mHostNow = environment::WeatherNow{};
      mLobby = environment::LobbyLook{};
      Publish(nullptr, nullptr);
      return;
    }
    if (session != mSession || mMapName != session->mMapName.c_str()) {
      StartSession(*session);
    }
    mGameSeconds =
      (static_cast<double>(session->mGameTick) + static_cast<double>(MeshInstance::sCurrentInterpolant)) * 0.1;

    FollowTime();

    environment::Spec asked;
    if (mHasMap) {
      asked = environment::Merge(asked, mMap);
    }
    asked = environment::Merge(asked, mSim);
    asked = environment::Merge(asked, mUser);
    mAsked = asked;

    // What the lobby's host picked goes before the player's options, the map and the sim's scripts.
    const environment::LobbyLook lobby = ren_LobbyEnvironment != 0 ? mLobby : environment::LobbyLook{};
    const bool hostTime = lobby.time == environment::LobbyTime::Held || lobby.time == environment::LobbyTime::Cycle;
    const int dayNight = hostTime ? 2 : lobby.time == environment::LobbyTime::Map ? 1 : ren_DayNight;

    // The time of day: the player's option decides whether it runs, the map and scripts how.
    const bool held = ren_DayNightHour >= 0.0f;
    const bool timeAsked = (asked.given & environment::kTimeFields) != 0U;
    const bool wanted = held || dayNight >= 2 || (dayNight == 1 && timeAsked);
    environment::Spec day = asked;
    if (hostTime) {
      // The host's hours, with the map's own colours of dusk and night.
      day.cycle = lobby.time == environment::LobbyTime::Cycle ? 1U : 0U;
      day.hour = lobby.hour;
      day.dayMinutes = lobby.dayMinutes;
      day.dayShare = environment::Spec{}.dayShare;
      day = environment::Merge(day, mUser);
    }
    if ((asked.given & environment::kFogDawn) == 0U && dayNight >= 2) {
      day.fogDawn = 2.5f; // a day nobody wrote has some mist at sunrise
    }
    if (ren_DayNightMinutes > 0.0f && !hostTime) {
      day.dayMinutes = std::clamp(ren_DayNightMinutes, 2.0f, 1440.0f);
    }
    if (ren_MapEnvironment == 0) {
      const environment::Spec own;
      day.fogDensity = own.fogDensity;
      day.fogHeight = own.fogHeight;
      std::copy(own.fogColour, own.fogColour + 3, day.fogColour);
      day.haze = own.haze;
      day.exposureBias = own.exposureBias;
      day.exposureKey = own.exposureKey;
    }
    if (!wanted) {
      day.fogDawn = 1.0f; // no sunrise, no mist
    }
    GlideWishes(day, mAtOnce ? 0.0f : ren_WeatherChangeSeconds);
    // A day that is switched off goes to noon, which is the map's own light, and ends there.
    mHour = HourToShow(day, held, wanted);
    mTimeOn = wanted || mHourTravel.Travels();
    const int mode = wanted ? (held ? 3 : hostTime ? 4 : dayNight) : 0;
    if (mode != mLoggedMode) {
      mLoggedMode = mode;
      scfa::Logf(
        "Environment: day and night %s (hour %.1f, a day takes %.0f minutes of game time)",
        mode == 0     ? "off"
          : mode == 3 ? "held at an hour"
          : mode == 4 ? "as the lobby's host picked"
          : mode == 1 ? "as the map gives it"
                      : "on every map",
        mHour,
        day.dayMinutes
      );
    }

    if (mTimeOn) {
      environment::Light map;
      {
        const OwnLightScope own;
        Copy3(terrain->GetSunDirection(), map.direction);
        Copy3(terrain->GetSunColor(), map.colour);
        Copy3(terrain->GetSunAmbience(), map.ambience);
        Copy3(terrain->GetShadowFillColor(), map.shadowFill);
      }
      // the modern lighting adds the map's colours up in linear light, the classic one as they are; the picture
      // passes the film curve under the modern lighting and wherever the HDR pass maps it with one
      const bool modern = lighting::ModernLightingWanted();
      environment::LightSums sums;
      sums.power = modern ? 2.2f : 1.0f;
      sums.film = modern || (HdrRenderer::Get().InView() && ren_HdrCurve != 0);
      if (modern) {
        const OwnLightScope own;
        lighting::ModernGroundLightWeights(*terrain, sums.sun, sums.ambience, sums.fill);
      }
      environment::Sky sky = environment::SkyAt(day, map, mHour, sums);
      // The direction moves in steps: the passes that work something out per direction do it once a step.
      const environment::Sky& last = mSky[mPublished];
      const bool travels = mHourTravel.Travels();
      const float degrees = std::clamp(ren_DayNightStep, 0.02f, 5.0f);
      const float step = (travels ? std::max(degrees, kTravelStepDegrees) : degrees) * 0.0174532925f;
      mSinceSunMoved += mStep;
      const bool soon = travels && mSinceSunMoved * kTravelStepsASecond < 0.99f;
      if (
        mSkyValid && last.moon == sky.moon && (soon || Dot(last.light.direction, sky.light.direction) > std::cos(step))
      ) {
        std::copy(last.light.direction, last.light.direction + 3, sky.light.direction);
      } else {
        mSinceSunMoved = 0.0f;
      }
      const int next = 1 - mPublished;
      mSky[next] = sky;
      mPublished = next;
      mSkyValid = true;
      Publish(terrain, &mSky[next]);
      mLook = environment::HourLookAt(map, sky.light, sums, terrain->GetLightingMultiplier());
      const float mapLength = std::sqrt(Dot(map.direction, map.direction));
      for (int k = 0; k < 3; ++k) {
        mMapSun[k] = mapLength > 1.0e-4f ? map.direction[k] / mapLength : (k == 1 ? 1.0f : 0.0f);
        mHourSun[k] = mSky[next].light.direction[k];
        mSunScale[k] = std::clamp(sky.light.colour[k] / std::max(map.colour[k], 1.0e-3f), 0.0f, 1.5f);
      }
    } else {
      Publish(nullptr, nullptr);
      mLook = {};
    }

    // The weather, for the player's "from the map" and "changing" choices (Weather asks which applies).
    mWeatherAsked = (asked.given & environment::kWeatherFields) != 0U;
    mMapWeather = mWeatherAsked ? environment::WeatherAt(asked, mGameSeconds) : environment::WeatherNow{};
    mChangingWeather = environment::ChangingWeatherAt(mSeed, mGameSeconds);
    mWeatherRamp = asked.weatherRamp;
    mHostWeather = lobby.weather;
    if (lobby.weather == environment::LobbyWeather::Fixed || lobby.weather == environment::LobbyWeather::Changing) {
      const bool scripted = (mUser.given & (environment::kWeather | environment::kProgramme)) != 0U;
      mHostNow = scripted ? environment::WeatherAt(mUser, mGameSeconds)
        : lobby.weather == environment::LobbyWeather::Fixed
        ? environment::WeatherNow{lobby.kind, 1.0f}
        : environment::TurnsAt(WeatherSeed(), lobby.turns, lobby.weatherMinutes, mGameSeconds);
    }

    // The fog and the exposure.
    mFogDensity = mTimeOn ? environment::FogDensityAt(day, mHour) : day.fogDensity;
    std::copy(day.fogColour, day.fogColour + 3, mFogColour);
    mHaze = day.haze;
    mExposureGain = environment::ExposureGain(day);
    const float hourLight = 0.2126f * mLook.lightTint[0] + 0.7152f * mLook.lightTint[1] + 0.0722f * mLook.lightTint[2];
    mExposureKey = mTimeOn ? environment::ExposureKeyAt(day, hourLight) : day.exposureKey;
  }

  void Environment::WaterSun(
    float direction[3],
    float colour[3]
  ) const noexcept
  {
    if (!mTimeOn || !mSkyValid) {
      return;
    }
    for (int k = 0; k < 3; ++k) {
      colour[k] *= mSunScale[k];
    }
    // The turn that takes the map's sun to the hour's, about the axis square to both, applied to the water's.
    const float axis[3] = {
      mMapSun[1] * mHourSun[2] - mMapSun[2] * mHourSun[1],
      mMapSun[2] * mHourSun[0] - mMapSun[0] * mHourSun[2],
      mMapSun[0] * mHourSun[1] - mMapSun[1] * mHourSun[0],
    };
    const float sine = std::sqrt(Dot(axis, axis));
    const float cosine = Dot(mMapSun, mHourSun);
    if (sine < 1.0e-5f) {
      return;
    }
    const float unit[3] = {axis[0] / sine, axis[1] / sine, axis[2] / sine};
    const float along = Dot(unit, direction) * (1.0f - cosine);
    const float turned[3] = {
      direction[0] * cosine + (unit[1] * direction[2] - unit[2] * direction[1]) * sine + unit[0] * along,
      direction[1] * cosine + (unit[2] * direction[0] - unit[0] * direction[2]) * sine + unit[1] * along,
      direction[2] * cosine + (unit[0] * direction[1] - unit[1] * direction[0]) * sine + unit[2] * along,
    };
    std::copy(turned, turned + 3, direction);
  }

  int Environment::WeatherOption(
    const int option
  ) const noexcept
  {
    return mHostWeather == environment::LobbyWeather::Map ? kWeatherFromMap : option;
  }

  int Environment::WeatherKind(
    const int own
  ) const noexcept
  {
    if (ren_WeatherHold >= 0) {
      return std::min(ren_WeatherHold, kWeatherFromMap - 1);
    }
    if (mHostWeather == environment::LobbyWeather::Fixed || mHostWeather == environment::LobbyWeather::Changing) {
      return static_cast<int>(mHostNow.kind);
    }
    const int option = WeatherOption(own);
    if (option <= 0) {
      return 0;
    }
    if (option < kWeatherFromMap) {
      return option;
    }
    if (mWeatherAsked) {
      return static_cast<int>(mMapWeather.kind);
    }
    return option >= kWeatherChanging ? static_cast<int>(mChangingWeather.kind) : 0;
  }

  bool Environment::WeatherMayCome(
    const int own
  ) const noexcept
  {
    if (mHostWeather == environment::LobbyWeather::Fixed || mHostWeather == environment::LobbyWeather::Changing) {
      return mHostWeather == environment::LobbyWeather::Changing;
    }
    const int option = WeatherOption(own);
    return option >= kWeatherChanging || (option >= kWeatherFromMap && mWeatherAsked);
  }

  float Environment::WeatherAmount(
    const int own
  ) const noexcept
  {
    if (ren_WeatherHold >= 0) {
      return 1.0f;
    }
    if (mHostWeather == environment::LobbyWeather::Fixed || mHostWeather == environment::LobbyWeather::Changing) {
      return mHostNow.amount;
    }
    const int option = WeatherOption(own);
    if (option < kWeatherFromMap) {
      return 1.0f;
    }
    if (mWeatherAsked) {
      return mMapWeather.amount;
    }
    return option >= kWeatherChanging ? mChangingWeather.amount : 1.0f;
  }

  float Environment::WeatherRamp(
    const int option,
    const float own
  ) const noexcept
  {
    // A host's own weather comes and goes at the player's pace, the map's at the map's.
    const bool maps = mHostWeather == environment::LobbyWeather::Map ||
      (mHostWeather == environment::LobbyWeather::Own && option >= kWeatherFromMap);
    return maps && mWeatherAsked && (mAsked.given & environment::kWeatherRamp) != 0U ? mWeatherRamp : own;
  }
} // namespace moho
