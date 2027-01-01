// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The weather and time window of a game (data/scfa/modules/lua/ui/game/skyglass.lua): what its picks tell the engine,
// and that a new game starts without them.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaSkyWindow : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(SCFA_GAME_UI_LUA_DIR "/skyglass.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      lua_pushlstring(L(), source.data(), source.size());
      lua_setglobal(L(), "source");
      Run(R"(
        sent, prefs, threads, own = {}, {}, {}, 'clear'
        local hold = -1
        function ConExecute(line)
          table.insert(sent, line)
          local _, _, kind = string.find(line, '^ren_WeatherHold (.+)$')
          hold = kind and tonumber(kind) or hold
        end
        function GetPreference(key) return prefs[key] end
        function SetPreference(key, value) prefs[key] = value end
        function GetEnvironment()
          return { hour = 12, weather = ({ [0] = 'clear', 'rain', 'snow', 'storm' })[hold] or own }
        end
        function ForkThread(f) table.insert(threads, f) end
        function WaitSeconds() end
        function RunThreads() local now = threads threads = {} for _, f in now do f() end end
        function Sent() local text = table.concat(sent, ', ') sent = {} return text end
        local any = setmetatable({}, { __index = function() return function(text) return text end end })
        function import(path) return string.find(path, 'vector.lua') and { Parts = any } or any end
        function New()
          local env = setmetatable({}, { __index = _G })
          local module = assert(loadstring(source))
          setfenv(module, env)
          module()
          return env
        end
        Sky = New()
      )");
    }
  };

  TEST_F(
    LuaSkyWindow,
    TheButtonHidesTheWeatherAndShowsItAgain
  )
  {
    Run(R"(
      own = 'snow'
      Sky.Toggle() RunThreads()
      assert(GetEnvironment().weather == 'clear' and Sky.Picked() == 0)
      Sky.Toggle() RunThreads()
      assert(GetEnvironment().weather == 'snow' and Sky.Picked() == -1)
      assert(Sent() == 'ren_WeatherHold 0, ren_WeatherHold -1')
    )");
  }

  TEST_F(
    LuaSkyWindow,
    WithoutAnyWeatherTheButtonMakesItRain
  )
  {
    Run(R"(
      Sky.Toggle() RunThreads()
      assert(GetEnvironment().weather == 'rain')
      Sky.Toggle() RunThreads()
      assert(GetEnvironment().weather == 'clear')
    )");
  }

  TEST_F(
    LuaSkyWindow,
    ANewGameStartsWithoutThePicks
  )
  {
    Run(R"(
      Sky.Reset()
      assert(Sent() == '', 'nothing was picked: what the console holds stays')
      Sky.SetWeather(3) Sky.SetHour(8.25)
      assert(Sent() == 'ren_WeatherHold 3, ren_DayNightHour 8.25')
      Sky = New() -- the next game has a Lua state of its own
      Sky.Reset()
      assert(Sent() == 'ren_WeatherHold -1, ren_DayNightHour -1')
      Sky.Reset()
      assert(Sent() == '')
    )");
  }
} // namespace
