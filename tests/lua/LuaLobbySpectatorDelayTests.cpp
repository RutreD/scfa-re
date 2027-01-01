// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby option Spectator Delay (data/scfa/lua/ui/lobby/lobbyoptions.lua): 10 minutes unless the host picks another,
// in the list of a lobby on a game server before the lobby opens there (FAF's lobby sets the host's options from the
// list as it opens), and not in any other lobby's.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbySpectatorDelay : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    const char* BeforeHook() const override
    {
      return R"(
        opened = {}
        function OptionAt()
          for index, option in globalOpts do
            if option.key == 'ScfaSpectatorDelay' then return index end
          end
          return 0
        end
        function InitLobbyComm(protocol, port) table.insert(opened, OptionAt() > 0) with = protocol .. port end
      )";
    }

    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      Run("globalOpts = { { key = 'FAFs own' } }");
      LoadOptions();
      Run("lobbyImports['/lua/ui/lobby/lobbyoptions.lua'] = { ScfaSpectatorDelayOption = ScfaSpectatorDelayOption }");
      Run("warned = {} WARN = function(...) table.insert(warned, arg[1]) end");
    }

    void TearDown() override
    {
      EXPECT_EQ(Num("return table.getn(warned)"), 0.0); // the hook reports its errors as warnings
      LuaLobbyHookFixture::TearDown();
    }

    /**
     * scfa-re's options, as the engine appends them to FAF's.
     */
    void LoadOptions()
    {
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/lobby/lobbyoptions.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  TEST_F(
    LuaLobbySpectatorDelay,
    OnlyALobbyOnAGameServerHasIt
  )
  {
    EXPECT_EQ(Num("return OptionAt()"), 0.0);
    Run("InitLobbyComm('UDP', 6112)");
    EXPECT_EQ(Str("return with"), "UDP6112");
    Run("ServerLobbySession = true InitLobbyComm('UDP', 1) InitLobbyComm('UDP', 1)");
    EXPECT_EQ(
      Num("local n = 0 for _, o in globalOpts do if o.key == 'ScfaSpectatorDelay' then n = n + 1 end end return n"), 1.0
    );
    Run("ServerLobbySession = nil InitLobbyComm('UDP', 1)");
    EXPECT_EQ(Num("return OptionAt()"), 0.0);
    EXPECT_TRUE(Bool("return not opened[1] and opened[2] and opened[3] and not opened[4]"));
    EXPECT_EQ(Str("return globalOpts[1].key"), "FAFs own");
  }

  TEST_F(
    LuaLobbySpectatorDelay,
    TenMinutesUnlessTheHostPicksAnother
  )
  {
    Run("ScfaSpectatorDelayOption(true) option = globalOpts[OptionAt()]");
    EXPECT_EQ(Str("return option.values[option.default].key"), "600");
    EXPECT_EQ(Str("return option.values[option.default].text"), "10 minutes");
    EXPECT_EQ(Str("return option.values[1].key"), "0");
    // Seconds as text, each once: what the server reads and the dashboard sends.
    EXPECT_TRUE(Bool(R"(
      local seen = {}
      for _, value in option.values do
        if type(value.key) ~= 'string' or not tonumber(value.key) or seen[value.key] or not value.help then
          return false
        end
        seen[value.key] = true
      end
      return true
    )"));
  }

  TEST_F(
    LuaLobbySpectatorDelay,
    TheOptionsFollowALanguageChange
  )
  {
    Run(R"(
      globalOpts, tongue = {}, 'de '
      lobbyImports['/scfa/modules/lua/ui/launcher/lang.lua'] = {
        T = function(text, ...) return tongue .. string.format(text, unpack(arg)) end,
        N = function(count) return tongue .. count end,
      }
    )");
    LoadOptions();
    // The words stay English with a <LOC> key, for LOC to look up where they show.
    EXPECT_TRUE(Bool(R"(
      local function Keyed(text) return string.find(text, '^<LOC scfa_lobopt_%d+>%u') ~= nil end
      for _, option in globalOpts do
        if not Keyed(option.label) or not Keyed(option.help) then return false end
        local minutes = option.key == 'ScfaWeatherMinutes' or option.key == 'ScfaDayMinutes'
        local wait = option.key == 'ScfaRejoinWait' -- in seconds, and "Off" is no number of minutes
        for _, value in option.values do
          if minutes then
            if value.text ~= 'de ' .. value.key or string.sub(value.help, 1, 3) ~= 'de ' then return false end
          elseif wait and value.key ~= '0' then
            if value.text ~= 'de ' .. tonumber(value.key) / 60 or string.sub(value.help, 1, 3) ~= 'de ' then return false end
          elseif not Keyed(value.text) or not Keyed(value.help) then
            return false
          end
        end
      end
      return table.getn(globalOpts) == 10
    )"));
    // A key stands for one text: FAF's own table of strings goes by the key alone.
    EXPECT_TRUE(Bool(R"(
      local texts, one = {}, true
      local function Note(text)
        local _, _, key, english = string.find(text, '^<LOC ([%w_]+)>(.*)$')
        if key then
          one = one and (texts[key] or english) == english
          texts[key] = english
        end
      end
      for _, option in globalOpts do
        Note(option.label)
        Note(option.help)
        for _, value in option.values do
          Note(value.text)
          Note(value.help)
        end
      end
      return one
    )"));
    // The minutes are named again for every lobby.
    Run("ScfaSpectatorDelayOption(true) value = globalOpts[OptionAt()].values[2]");
    EXPECT_EQ(Str("return value.text"), "de 1");
    Run("tongue = 'fr ' ScfaSpectatorDelayOption(true)");
    EXPECT_EQ(Str("return value.text"), "fr 1");
    EXPECT_EQ(Str("return string.sub(value.help, 1, 29)"), "fr Spectators see the game fr");
  }

  TEST_F(
    LuaLobbySpectatorDelay,
    TheServersListOfSettingsHasIt
  )
  {
    Run("globalOpts = {} ServerProgramSettings = true");
    LoadOptions();
    EXPECT_GT(Num("return OptionAt()"), 0.0);
  }
} // namespace
