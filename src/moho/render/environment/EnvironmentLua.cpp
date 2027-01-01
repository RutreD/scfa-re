// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/environment/EnvironmentLua.h"

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <map>

#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/sim/Sim.h"

namespace moho::environment
{
  namespace
  {
    constexpr const char* kWeatherNames[4] = {"clear", "rain", "snow", "storm"};

    /**
     * Reads one environment table; every value it reads is popped again.
     */
    struct Reader
    {
      lua_State* L;
      std::string& problems;

      void Problem(
        const char* const where,
        const char* const key,
        const char* const what
      )
      {
        if (!problems.empty()) {
          problems += "; ";
        }
        problems += where;
        if (*where != '\0') {
          problems += '.';
        }
        problems += key;
        problems += ' ';
        problems += what;
      }

      /**
       * Pushes `table[key]`; false, with nothing pushed, when it is nil.
       */
      [[nodiscard]] bool Get(
        const int table,
        const char* const key
      )
      {
        lua_pushstring(L, key);
        lua_gettable(L, table);
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          return false;
        }
        return true;
      }

      bool Number(
        const int table,
        const char* const where,
        const char* const key,
        float& out
      )
      {
        if (!Get(table, key)) {
          return false;
        }
        const bool ok = lua_type(L, -1) == LUA_TNUMBER;
        if (ok) {
          out = static_cast<float>(lua_tonumber(L, -1));
        } else {
          Problem(where, key, "is not a number");
        }
        lua_pop(L, 1);
        return ok;
      }

      bool Flag(
        const int table,
        const char* const where,
        const char* const key,
        std::uint32_t& out
      )
      {
        if (!Get(table, key)) {
          return false;
        }
        const bool ok = lua_type(L, -1) == LUA_TBOOLEAN;
        if (ok) {
          out = lua_toboolean(L, -1) != 0 ? 1U : 0U;
        } else {
          Problem(where, key, "is not true or false");
        }
        lua_pop(L, 1);
        return ok;
      }

      /**
       * A colour as { r, g, b }.
       */
      bool Colour(
        const int table,
        const char* const where,
        const char* const key,
        float out[3]
      )
      {
        if (!Get(table, key)) {
          return false;
        }
        bool ok = lua_type(L, -1) == LUA_TTABLE;
        float rgb[3] = {0.0f, 0.0f, 0.0f};
        for (int k = 0; ok && k < 3; ++k) {
          lua_rawgeti(L, -1, k + 1);
          ok = lua_type(L, -1) == LUA_TNUMBER;
          rgb[k] = ok ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f;
          lua_pop(L, 1);
        }
        if (ok) {
          std::memcpy(out, rgb, sizeof(rgb));
        } else {
          Problem(where, key, "is not a colour { r, g, b }");
        }
        lua_pop(L, 1);
        return ok;
      }

      bool Kind(
        const int table,
        const char* const where,
        const char* const key,
        Weather& out
      )
      {
        if (!Get(table, key)) {
          return false;
        }
        bool ok = false;
        if (lua_type(L, -1) == LUA_TSTRING) {
          const char* const name = lua_tostring(L, -1);
          for (int k = 0; k < 4; ++k) {
            if (std::strcmp(name, kWeatherNames[k]) == 0) {
              out = static_cast<Weather>(k);
              ok = true;
            }
          }
          if (std::strcmp(name, "none") == 0) {
            out = Weather::Clear;
            ok = true;
          }
        }
        if (!ok) {
          Problem(where, key, "is not 'clear', 'rain', 'snow' or 'storm'");
        }
        lua_pop(L, 1);
        return ok;
      }

      /**
       * Names every string key of `table` that is not in `known`.
       */
      void Unknown(
        const int table,
        const char* const where,
        const std::initializer_list<const char*> known
      )
      {
        lua_pushnil(L);
        while (lua_next(L, table) != 0) {
          lua_pop(L, 1); // the value; the key stays for lua_next
          if (lua_type(L, -1) != LUA_TSTRING) {
            continue;
          }
          const char* const key = lua_tostring(L, -1);
          bool found = false;
          for (const char* const name : known) {
            found = found || std::strcmp(key, name) == 0;
          }
          if (!found) {
            Problem(where, key, "is not a setting");
          }
        }
      }

      /**
       * Pushes the table `table[key]`; false, with nothing pushed, when it is absent or no table.
       */
      [[nodiscard]] bool Section(
        const int table,
        const char* const key
      )
      {
        if (!Get(table, key)) {
          return false;
        }
        if (lua_type(L, -1) != LUA_TTABLE) {
          Problem("", key, "is not a table");
          lua_pop(L, 1);
          return false;
        }
        return true;
      }
    };

    void SetNumber(
      lua_State* const L,
      const char* const key,
      const double value
    )
    {
      lua_pushstring(L, key);
      lua_pushnumber(L, static_cast<lua_Number>(value));
      lua_settable(L, -3);
    }

    void SetBoolean(
      lua_State* const L,
      const char* const key,
      const bool value
    )
    {
      lua_pushstring(L, key);
      lua_pushboolean(L, value ? 1 : 0);
      lua_settable(L, -3);
    }

    void SetString(
      lua_State* const L,
      const char* const key,
      const char* const value
    )
    {
      lua_pushstring(L, key);
      lua_pushstring(L, value);
      lua_settable(L, -3);
    }

    void SetColour(
      lua_State* const L,
      const char* const key,
      const float rgb[3]
    )
    {
      lua_pushstring(L, key);
      lua_newtable(L);
      for (int k = 0; k < 3; ++k) {
        lua_pushnumber(L, static_cast<lua_Number>(k + 1));
        lua_pushnumber(L, static_cast<lua_Number>(rgb[k]));
        lua_settable(L, -3);
      }
      lua_settable(L, -3);
    }

    [[nodiscard]] const char* WeatherName(
      const Weather kind
    ) noexcept
    {
      return kWeatherNames[std::min<std::uint8_t>(static_cast<std::uint8_t>(kind), 3U)];
    }

    /**
     * What each sim's scripts asked, and a number that is new for every change in the process.
     */
    struct SimAsked
    {
      Spec spec;
      std::uint32_t serial = 0U;
    };

    [[nodiscard]] std::map<Sim*, SimAsked>& Asked()
    {
      static std::map<Sim*, SimAsked> asked;
      return asked;
    }

    [[nodiscard]] std::uint32_t NextSerial() noexcept
    {
      static std::atomic<std::uint32_t> serial{0U};
      return serial.fetch_add(1U, std::memory_order_relaxed) + 1U;
    }
  } // namespace

  bool ReadSpec(
    lua_State* const L,
    const int index,
    Spec& out,
    std::string& problems
  )
  {
    out = Spec{};
    if (L == nullptr || lua_type(L, index) != LUA_TTABLE) {
      return false;
    }
    Reader read{L, problems};
    const auto given = [&out](const bool was, const std::uint32_t field) {
      if (was) {
        out.given |= field;
      }
    };
    read.Unknown(index, "", {"time", "weather", "fog", "exposure"});

    if (read.Section(index, "time")) {
      const int t = lua_gettop(L);
      read.Unknown(t, "time", {"cycle", "hour", "dayMinutes", "dayShare", "nightLight", "nightColor", "duskColor"});
      given(read.Flag(t, "time", "cycle", out.cycle), kCycle);
      given(read.Number(t, "time", "hour", out.hour), kHour);
      given(read.Number(t, "time", "dayMinutes", out.dayMinutes), kDayMinutes);
      given(read.Number(t, "time", "dayShare", out.dayShare), kDayShare);
      given(read.Number(t, "time", "nightLight", out.nightLight), kNightLight);
      given(read.Colour(t, "time", "nightColor", out.nightColour), kNightColour);
      given(read.Colour(t, "time", "duskColor", out.duskColour), kDuskColour);
      lua_pop(L, 1);
    }

    if (read.Section(index, "weather")) {
      const int t = lua_gettop(L);
      read.Unknown(t, "weather", {"kind", "amount", "ramp", "programme", "loopMinutes"});
      given(read.Kind(t, "weather", "kind", out.weather), kWeather);
      given(read.Number(t, "weather", "amount", out.weatherAmount), kWeatherAmount);
      given(read.Number(t, "weather", "ramp", out.weatherRamp), kWeatherRamp);
      if (read.Section(t, "programme")) {
        const int list = lua_gettop(L);
        out.given |= kProgramme;
        (void)read.Number(t, "weather", "loopMinutes", out.loopMinutes);
        for (int row = 1;; ++row) {
          lua_rawgeti(L, list, row);
          if (lua_type(L, -1) != LUA_TTABLE) {
            if (!lua_isnil(L, -1)) {
              read.Problem("weather", "programme", "has a row that is not a table");
            }
            lua_pop(L, 1);
            break;
          }
          const int step = lua_gettop(L);
          read.Unknown(step, "weather.programme", {"minute", "kind", "amount"});
          WeatherStep next;
          (void)read.Number(step, "weather.programme", "minute", next.minute);
          (void)read.Kind(step, "weather.programme", "kind", next.kind);
          (void)read.Number(step, "weather.programme", "amount", next.amount);
          lua_pop(L, 1);
          if (out.stepCount >= kMaxWeatherSteps) {
            read.Problem("weather", "programme", "has more than 16 rows; the rest are left out");
            break;
          }
          out.steps[out.stepCount++] = next;
        }
        lua_pop(L, 1);
      }
      lua_pop(L, 1);
    }

    if (read.Section(index, "fog")) {
      const int t = lua_gettop(L);
      read.Unknown(t, "fog", {"density", "height", "color", "dawn", "haze"});
      given(read.Number(t, "fog", "density", out.fogDensity), kFogDensity);
      given(read.Number(t, "fog", "height", out.fogHeight), kFogHeight);
      given(read.Colour(t, "fog", "color", out.fogColour), kFogColour);
      given(read.Number(t, "fog", "dawn", out.fogDawn), kFogDawn);
      given(read.Number(t, "fog", "haze", out.haze), kHaze);
      lua_pop(L, 1);
    }

    if (read.Section(index, "exposure")) {
      const int t = lua_gettop(L);
      read.Unknown(t, "exposure", {"bias", "key"});
      given(read.Number(t, "exposure", "bias", out.exposureBias), kExposureBias);
      given(read.Number(t, "exposure", "key", out.exposureKey), kExposureKey);
      lua_pop(L, 1);
    }

    Tidy(out);
    return true;
  }

  void PushSpec(
    lua_State* const L,
    const Spec& spec
  )
  {
    const std::uint32_t given = spec.given;
    lua_newtable(L);
    if ((given & kTimeFields) != 0U) {
      lua_pushstring(L, "time");
      lua_newtable(L);
      if ((given & kCycle) != 0U) {
        SetBoolean(L, "cycle", spec.cycle != 0U);
      }
      if ((given & kHour) != 0U) {
        SetNumber(L, "hour", spec.hour);
      }
      if ((given & kDayMinutes) != 0U) {
        SetNumber(L, "dayMinutes", spec.dayMinutes);
      }
      if ((given & kDayShare) != 0U) {
        SetNumber(L, "dayShare", spec.dayShare);
      }
      if ((given & kNightLight) != 0U) {
        SetNumber(L, "nightLight", spec.nightLight);
      }
      if ((given & kNightColour) != 0U) {
        SetColour(L, "nightColor", spec.nightColour);
      }
      if ((given & kDuskColour) != 0U) {
        SetColour(L, "duskColor", spec.duskColour);
      }
      lua_settable(L, -3);
    }
    if ((given & kWeatherFields) != 0U) {
      lua_pushstring(L, "weather");
      lua_newtable(L);
      if ((given & kWeather) != 0U) {
        SetString(L, "kind", WeatherName(spec.weather));
      }
      if ((given & kWeatherAmount) != 0U) {
        SetNumber(L, "amount", spec.weatherAmount);
      }
      if ((given & kWeatherRamp) != 0U) {
        SetNumber(L, "ramp", spec.weatherRamp);
      }
      if ((given & kProgramme) != 0U) {
        SetNumber(L, "loopMinutes", spec.loopMinutes);
        lua_pushstring(L, "programme");
        lua_newtable(L);
        for (std::uint32_t k = 0; k < spec.stepCount; ++k) {
          lua_pushnumber(L, static_cast<lua_Number>(k + 1U));
          lua_newtable(L);
          SetNumber(L, "minute", spec.steps[k].minute);
          SetString(L, "kind", WeatherName(spec.steps[k].kind));
          SetNumber(L, "amount", spec.steps[k].amount);
          lua_settable(L, -3);
        }
        lua_settable(L, -3);
      }
      lua_settable(L, -3);
    }
    if ((given & kFogFields) != 0U) {
      lua_pushstring(L, "fog");
      lua_newtable(L);
      if ((given & kFogDensity) != 0U) {
        SetNumber(L, "density", spec.fogDensity);
      }
      if ((given & kFogHeight) != 0U) {
        SetNumber(L, "height", spec.fogHeight);
      }
      if ((given & kFogColour) != 0U) {
        SetColour(L, "color", spec.fogColour);
      }
      if ((given & kFogDawn) != 0U) {
        SetNumber(L, "dawn", spec.fogDawn);
      }
      if ((given & kHaze) != 0U) {
        SetNumber(L, "haze", spec.haze);
      }
      lua_settable(L, -3);
    }
    if ((given & kExposureFields) != 0U) {
      lua_pushstring(L, "exposure");
      lua_newtable(L);
      if ((given & kExposureBias) != 0U) {
        SetNumber(L, "bias", spec.exposureBias);
      }
      if ((given & kExposureKey) != 0U) {
        SetNumber(L, "key", spec.exposureKey);
      }
      lua_settable(L, -3);
    }
  }

  bool ReadSpecArgument(
    lua_State* const L,
    const char* const side,
    Spec& spec
  )
  {
    std::string problems;
    if (lua_gettop(L) < 1 || !ReadSpec(L, 1, spec, problems)) {
      scfa::Warnf("SetEnvironment (%s): expected a table", side);
      return false;
    }
    if (!problems.empty()) {
      scfa::Warnf("SetEnvironment (%s): %s", side, problems.c_str());
    }
    return true;
  }

  void SimSet(
    Sim* const sim,
    const Spec& spec
  )
  {
    if (sim == nullptr) {
      return;
    }
    SimAsked& asked = Asked()[sim];
    asked.spec = Merge(asked.spec, spec);
    asked.serial = NextSerial();
  }

  void SimReset(
    Sim* const sim
  )
  {
    const auto found = Asked().find(sim);
    if (found == Asked().end()) {
      return;
    }
    found->second.spec = Spec{};
    found->second.serial = NextSerial();
  }

  void SimTick(
    Sim* const sim
  )
  {
    const auto found = Asked().find(sim);
    if (sim == nullptr || found == Asked().end()) {
      return;
    }
    SWorldEnvironment record;
    record.spec = found->second.spec;
    record.serial = found->second.serial;
    sim->GetParticleBuffer()->mEnvironment.push_back(record);
  }

  void SimOnDestroyed(
    Sim* const sim
  )
  {
    Asked().erase(sim);
  }
} // namespace moho::environment

namespace
{
  namespace environment = moho::environment;

  [[nodiscard]] moho::Sim* SimOf(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext != nullptr && luaContext->l_G != nullptr ? luaContext->l_G->globalUserData : nullptr;
  }

  int SimSetBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    environment::Spec spec;
    if (environment::ReadSpecArgument(state->m_state, "sim", spec)) {
      environment::SimSet(SimOf(state->m_state), spec);
    }
    return 0;
  }

  int SimResetBinding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state != nullptr && state->m_state != nullptr) {
      environment::SimReset(SimOf(state->m_state));
    }
    return 0;
  }

  struct EnvironmentSimLuaBootstrap
  {
    EnvironmentSimLuaBootstrap()
    {
      static moho::CScrLuaBinder simSet(
        moho::SCR_SimLuaInitSet(),
        "SetEnvironment",
        &SimSetBinding,
        nullptr,
        "<global>",
        environment::kSetEnvironmentHelp
      );
      static moho::CScrLuaBinder simReset(
        moho::SCR_SimLuaInitSet(),
        "ResetEnvironment",
        &SimResetBinding,
        nullptr,
        "<global>",
        environment::kResetEnvironmentHelp
      );
    }
  };

  EnvironmentSimLuaBootstrap gEnvironmentSimLuaBootstrap;
} // namespace
