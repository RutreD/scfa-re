// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine hook on /lua/userInit.lua (data/scfa/lua/userInit.lua) keeps the Android app and the game in one
// language: the first start and a pick on the setup screen change the game, every other start changes the app.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaAndroidLanguage : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(SCFA_USER_INIT_LUA, std::ios::binary);
      ASSERT_TRUE(in.good()) << SCFA_USER_INIT_LUA;
      mSource.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      // Stand-ins: the preferences, FAF's prefs.lua and language(), the installed languages as FAF's userInit.lua
      // lists them (its release: no Korean), and the app's side, whose language SetAppLanguage changes.
      Run(R"(
        saved, app, picked, pushed = {}, 'US', false, {}
        __installedlanguages = {}
        for _, code in { 'DE', 'RU', 'US' } do
          table.insert(__installedlanguages, { text = code, key = code })
        end
        function GetPreference(key, default)
          if saved[key] == nil then return default end
          return saved[key]
        end
        function SetPreference(key, value) saved[key] = value end
        function SavePreferences() end
        local Prefs = {
          GetFromCurrentProfile = function(key) return saved.profileOptions end,
          SetToCurrentProfile = function(key, value) saved.profileOptions = value end,
        }
        function import(path)
          assert(path == '/lua/user/prefs.lua', path)
          return Prefs
        end
        function language(code) __language = string.lower(code) end
        function ScfaAndroid_StartupLanguage()
          local forced = picked
          picked = false
          return app, forced
        end
        function ScfaAndroid_SetAppLanguage(code)
          table.insert(pushed, code)
          app = string.upper(code)
          return true
        end
        function Result()
          return 'game ' .. string.lower(__language) .. ' | app ' .. app .. ' | pushed ' .. table.getn(pushed)
        end)");
    }

    /**
     * One start of the game: FAF's userInit.lua reads the saved language, then the hook runs.
     */
    void Start()
    {
      Run(R"(
        local options = saved.profileOptions
        __language = options and options.selectedlanguage or GetPreference('options_overrides.language', '')
      )");
      Run(mSource);
    }

    std::string mSource;
  };

  TEST_F(
    LuaAndroidLanguage,
    TheFirstStartTakesTheAppsLanguage
  )
  {
    Run("app = 'DE'");
    Start();
    EXPECT_EQ(Str("return Result()"), "game de | app DE | pushed 0");
    Start();
    EXPECT_EQ(Str("return Result()"), "game de | app DE | pushed 1");
  }

  TEST_F(
    LuaAndroidLanguage,
    APickOnTheSetupScreenWinsOnceOverTheSavedLanguage
  )
  {
    Run("saved.profileOptions = { selectedlanguage = 'RU', other = 1 } app, picked = 'DE', true");
    Start();
    EXPECT_EQ(Str("return Result()"), "game de | app DE | pushed 0");
    EXPECT_EQ(Str("return saved.profileOptions.selectedlanguage"), "de");
    EXPECT_EQ(Num("return saved.profileOptions.other"), 1);
  }

  TEST_F(
    LuaAndroidLanguage,
    TheGamesOwnChoiceReachesTheApp
  )
  {
    Run("saved.profileOptions = { selectedlanguage = 'RU' } app = 'DE'");
    Start();
    EXPECT_EQ(Str("return Result()"), "game ru | app RU | pushed 1");
  }

  /**
   * The game falls back to English and saves that; the next starts must not turn the app to English with it.
   */
  TEST_F(
    LuaAndroidLanguage,
    ALanguageTheGameLacksStaysInTheApp
  )
  {
    Run("app = 'KO'");
    Start();
    EXPECT_EQ(Str("return Result()"), "game us | app KO | pushed 0");
    Start();
    EXPECT_EQ(Str("return Result()"), "game us | app KO | pushed 0");

    Run("picked = true"); // picked again on the setup screen: the same
    Start();
    Start();
    EXPECT_EQ(Str("return Result()"), "game us | app KO | pushed 0");
  }

  TEST_F(
    LuaAndroidLanguage,
    ALanguageTheGameGetsLaterIsTakenUpOnce
  )
  {
    Run("app = 'KO'");
    Start();
    Start();
    Run("table.insert(__installedlanguages, { text = 'KO', key = 'KO' })");
    Start();
    EXPECT_EQ(Str("return Result()"), "game ko | app KO | pushed 0");
    Run("saved['options_overrides.language'] = 'de'"); // the player's own choice from here on
    Start();
    EXPECT_EQ(Str("return Result()"), "game de | app DE | pushed 1");
  }

  /**
   * The player chose English in the game (language.lua told the app): that choice isn't the fall-back's.
   */
  TEST_F(
    LuaAndroidLanguage,
    AnEnglishChosenInTheGameStaysWhenTheLanguageArrives
  )
  {
    Run("app = 'KO'");
    Start();
    Run("ScfaAndroid_SetAppLanguage('us') table.insert(__installedlanguages, { text = 'KO', key = 'KO' })");
    Start();
    EXPECT_EQ(Str("return Result()"), "game us | app US | pushed 2");
  }

  TEST_F(
    LuaAndroidLanguage,
    NothingIsReadOrSavedOffAndroid
  )
  {
    Run("ScfaAndroid_StartupLanguage, ScfaAndroid_SetAppLanguage, app = nil, nil, 'DE'");
    Start();
    EXPECT_TRUE(Bool("return saved['options_overrides.language'] == nil and __language == ''"));
  }
} // namespace
