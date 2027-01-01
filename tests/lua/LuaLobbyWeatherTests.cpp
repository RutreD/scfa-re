// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby's weather and time of day (docs/playing/LOBBY_WEATHER.md): the options and their words
// (data/scfa/lua/ui/lobby/lobbyoptions.lua, modules/lua/ui/lobby/lobbyweather.lua) name the same keys, the host hears
// once whose game can't show it, nobody holds up a launch for it, and a launch carries a number of its own.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyWeather : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    const char* BeforeHook() const override
    {
      return R"(
        launches, sent, chat, peers, warned = 0, {}, {}, {}, {}
        WARN = function(...) table.insert(warned, arg[1]) end
        function TryLaunch(skip) launches = launches + 1 skipped = skip end
        function SetGameOptions(options)
          for key, value in options do gameInfo.GameOptions[key] = value sent[key] = value end
        end
        function AddChatText(text) table.insert(chat, text) end
        lobbyComm = { GetPeers = function() return peers end }
      )";
    }

    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      Run("globalOpts = {}");
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/lobby/lobbyoptions.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      LoadModule("weather", std::string(SCFA_HOOK_LUA_DIR) + "/../modules/lua/ui/lobby/lobbyweather.lua");
      Run(R"(
        function Option(key)
          for _, option in globalOpts do if option.key == key then return option end end
        end
        -- The small lobby here lacks parts of FAF's that other additions of the hook look for, and they say so.
        for _, text in warned do assert(not string.find(text, 'eather'), text) end
        warned = {}
      )");
    }

    void TearDown() override
    {
      EXPECT_EQ(Num("return table.getn(warned)"), 0.0) << Str("return tostring(warned[1])");
      LuaLobbyHookFixture::TearDown();
    }
  };

  TEST_F(
    LuaLobbyWeather,
    EveryoneKeepsTheirOwnUnlessTheHostPicks
  )
  {
    EXPECT_EQ(Str("local o = Option('ScfaWeather') return o.values[o.default].key"), "own");
    EXPECT_EQ(Str("local o = Option('ScfaTimeOfDay') return o.values[o.default].key"), "own");
    EXPECT_EQ(Str("local o = Option('ScfaWeatherMinutes') return o.values[o.default].key"), "5");
    EXPECT_EQ(Str("local o = Option('ScfaDayMinutes') return o.values[o.default].key"), "30");
    EXPECT_FALSE(Bool("return weather.Choice(nil).set"));
    EXPECT_FALSE(Bool("return weather.Choice({ ScfaWeather = 'hail', ScfaTimeOfDay = 7 }).set"));
    EXPECT_EQ(Str("return weather.Short({})"), "Players' own weather");
    EXPECT_EQ(Str("return weather.Short({}, true)"), "Set weather and time")
      << "the host's line says what a click does";
  }

  TEST_F(
    LuaLobbyWeather,
    ThePageOffersEveryValueOfTheOptions
  )
  {
    EXPECT_TRUE(Bool(R"(
      local function Keys(lists)
        local keys, count = {}, 0
        for _, list in lists do
          for _, entry in list do
            if not keys[entry[1]] then keys[entry[1]] = true count = count + 1 end
          end
        end
        return keys, count
      end
      for option, lists in {
        ScfaWeather = { weather.Weathers, weather.Mixes }, ScfaWeatherMinutes = { weather.WeatherMinutes },
        ScfaTimeOfDay = { weather.Times }, ScfaDayMinutes = { weather.DayMinutes },
      } do
        local keys, count = Keys(lists)
        local values = Option(option).values
        if table.getn(values) ~= count then error(option .. ' has other values than the page') end
        for _, value in values do
          if not keys[value.key] then error(option .. ' ' .. value.key .. ' is not on the page') end
          if not value.text or not value.help then error(option .. ' ' .. value.key .. ' has no words') end
          -- each has a sentence and a word for the room
          local picked = { [option] = value.key }
          if weather.Describe(picked) == '' or weather.Short(picked) == '' then error(value.key) end
        end
      end
      return true
    )"));
  }

  TEST_F(
    LuaLobbyWeather,
    TheRoomSaysItInWords
  )
  {
    EXPECT_EQ(Str("return weather.Short({ ScfaWeather = 'storm' })"), "Thunderstorm");
    EXPECT_EQ(Str("return weather.Short({ ScfaTimeOfDay = 'noon' }, true)"), "Time: noon");
    EXPECT_EQ(Str("return weather.Short({ ScfaWeather = 'clear', ScfaTimeOfDay = 'night' })"), "Clear sky, night");
    // the map's card has room for about 23 letters, whatever is picked
    EXPECT_LE(
      Num(R"(
        local longest = 0
        for _, sky in Option('ScfaWeather').values do
          for _, time in Option('ScfaTimeOfDay').values do
            longest = math.max(longest, string.len(weather.Short({ ScfaWeather = sky.key, ScfaTimeOfDay = time.key }, true)))
          end
        end
        return longest
      )"),
      24.0
    );
    EXPECT_EQ(
      Str("return weather.Describe({ ScfaWeather = 'changing', ScfaWeatherMinutes = '10', ScfaTimeOfDay = 'noon' })"),
      "The sky starts clear. Rain, thunderstorms and clear sky then take turns, a new one every 10 minutes. The map's "
      "own sun shines all game."
    );
    EXPECT_EQ(
      Str("return weather.Describe({ ScfaWeather = 'rain', ScfaTimeOfDay = 'cycle', ScfaDayMinutes = '20' })"),
      "It rains all game. The game starts in the morning, and a day and night last 20 minutes."
    );
  }

  TEST_F(
    LuaLobbyWeather,
    HowOftenCountsOnlyWhileItChanges
  )
  {
    EXPECT_EQ(Str("return tostring(weather.Idle('ScfaWeatherMinutes', { ScfaWeather = 'storm' }))"), "true");
    EXPECT_EQ(Str("return tostring(weather.Idle('ScfaWeatherMinutes', { ScfaWeather = 'changing_all' }))"), "false");
    EXPECT_EQ(Str("return tostring(weather.Idle('ScfaDayMinutes', { ScfaTimeOfDay = 'night' }))"), "true");
    EXPECT_EQ(Str("return tostring(weather.Idle('ScfaDayMinutes', { ScfaTimeOfDay = 'cycle' }))"), "false");
    EXPECT_EQ(Str("return tostring(weather.Idle('ScfaWeather', {}))"), "false")
      << "every other option counts as before";
  }

  TEST_F(
    LuaLobbyWeather,
    TheHostHearsOnceWhoseGameCantShowIt
  )
  {
    Run(R"(
      peers = {
        { id = '2', name = 'Ours', status = 'Established', features = { LobbyWeather = true } },
        { id = '3', name = 'Older', status = 'Established', features = { LobbyConnectionTest = true } },
        { id = '4', name = 'Retail', status = 'Established' },
        { id = '5', name = 'Leaving', status = 'Disconnected' },
      }
      SetGameOptions({ Victory = 'demoralization' })
      SetGameOptions({ ScfaWeather = 'own' })
    )");
    EXPECT_EQ(Num("return table.getn(chat)"), 0.0);
    Run("SetGameOptions({ ScfaWeather = 'storm' }) SetGameOptions({ ScfaTimeOfDay = 'night' })");
    EXPECT_EQ(Num("return table.getn(chat)"), 1.0);
    EXPECT_EQ(
      Str("return chat[1]"),
      "These players' games can't show the weather and time of day you picked. They play on as always: Older, Retail"
    );
    EXPECT_EQ(Str("return sent.ScfaWeather .. sent.ScfaTimeOfDay"), "stormnight");
    EXPECT_EQ(Num("return table.getn(ScfaLobbyApi.PlayersWithoutWeather())"), 2.0);
  }

  TEST_F(
    LuaLobbyWeather,
    TheHostHearsOfAPlayerWhoJoinsLater
  )
  {
    // The storm is there from the start (a saved choice, a lobby that fills up); the room asks once a refresh.
    Run(R"(
      now = 100
      function GetSystemTimeSeconds() return now end
      SetGameOptions({ ScfaWeather = 'storm' })
      peers = {
        { id = '2', name = 'Ours', status = 'Established' },
        { id = '4', name = 'Retail', status = 'Established' },
      }
      ScfaLobbyApi.TellWithoutWeather()
      peers[1].features = { LobbyWeather = true } -- its game says so a moment after it connects
      now = 103
      ScfaLobbyApi.TellWithoutWeather()
    )");
    EXPECT_EQ(Num("return table.getn(chat)"), 0.0);
    Run("now = 106 ScfaLobbyApi.TellWithoutWeather() now = 120 ScfaLobbyApi.TellWithoutWeather()");
    EXPECT_EQ(Num("return table.getn(chat)"), 1.0);
    EXPECT_TRUE(Bool("return string.find(chat[1], 'always: Retail') ~= nil and not string.find(chat[1], 'Ours')"));
    // one who comes back is told of again; with no weather picked nobody is
    Run(R"(
      local retail = peers
      peers = {}
      ScfaLobbyApi.TellWithoutWeather()
      peers = retail
      ScfaLobbyApi.TellWithoutWeather()
      now = 130
      ScfaLobbyApi.TellWithoutWeather()
    )");
    EXPECT_EQ(Num("return table.getn(chat)"), 2.0);
  }

  TEST_F(
    LuaLobbyWeather,
    NobodyIsNamedWhileEachPlayerHasTheirOwn
  )
  {
    Run(R"(
      now = 100
      function GetSystemTimeSeconds() return now end
      peers = { { id = '4', name = 'Retail', status = 'Established' } }
      ScfaLobbyApi.TellWithoutWeather()
      now = 200
      ScfaLobbyApi.TellWithoutWeather()
    )");
    EXPECT_EQ(Num("return table.getn(chat)"), 0.0);
  }

  TEST_F(
    LuaLobbyWeather,
    NobodyHoldsUpTheLaunchAndItCarriesANumber
  )
  {
    Run(R"(
      peers = { { id = '4', name = 'Retail', status = 'Established' } }
      TryLaunch(true)
    )");
    EXPECT_EQ(Num("return launches"), 1.0);
    EXPECT_TRUE(Bool("return skipped and gameInfo.GameOptions.ScfaWeatherSeed == nil"));
    Run("clock = 1000 function GetSystemTimeSeconds() return clock end gameInfo.GameOptions.ScfaWeather = 'changing'");
    Run("TryLaunch() first = gameInfo.GameOptions.ScfaWeatherSeed clock = 1234.567 TryLaunch()");
    EXPECT_EQ(Num("return launches"), 3.0);
    EXPECT_TRUE(Bool(R"(
      local seed = gameInfo.GameOptions.ScfaWeatherSeed
      return type(seed) == 'string' and tonumber(seed) >= 1 and tonumber(seed) == math.floor(tonumber(seed))
        and not string.find(seed, '[^0-9]') and seed ~= first
    )"));
  }
} // namespace
