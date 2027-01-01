// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Verify Windowed Menu & Lobby transitions (data/scfa/modules/lua/ui/windowedmenu.lua).

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaWindowedMenu : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../windowedmenu.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      moduleSource_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      LoadWithEnv(R"(
        cliArgs = {}
        prefsOverride = nil
        profileOptions = { windowed_menu = 1, primary_adapter = '1920,1080,60', secondary_adapter = 'disabled' }
        fallbackPrimaryAdapter = nil
        legacyWindowedLobby = nil
        prefs = {}
        executed = {}
        heads = 1
      )");
    }

    void LoadWithEnv(
      const std::string& envSetup
    )
    {
      Run(envSetup + R"(
        function HasCommandLineArg(flag) return cliArgs[flag] == true end
        function GetPreference(key)
          if key == 'options_overrides.primary_adapter.default' then return prefsOverride end
          return prefs[key]
        end
        function SetPreference(key, value) prefs[key] = value end
        function ConExecute(cmd) table.insert(executed, cmd) end
        function GetNumRootFrames() return heads end
        function import(path)
          if path == '/lua/user/prefs.lua' then
            return {
              GetFromCurrentProfile = function(key)
                if key == 'options' then return profileOptions end
                if key == 'WindowedLobby' then return legacyWindowedLobby end
                return nil
              end,
              SetToCurrentProfile = function(key, value)
                if key == 'options' then profileOptions = value end
                if key == 'WindowedLobby' then legacyWindowedLobby = value end
              end,
              GetOption = function(key)
                if key == 'primary_adapter' then return fallbackPrimaryAdapter end
                return nil
              end,
            }
          end
          return {}
        end
      )");
      Run(moduleSource_);
    }

    std::string moduleSource_;
  };

  TEST_F(
    LuaWindowedMenu,
    RestoreForGameWorksInFreshSessionLuaStateWhenEnabled
  )
  {
    Run("prefs.scfa_windowed_menu_active = true RestoreForGame()");
    EXPECT_EQ(Num("return table.getn(executed)"), 1);
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter 1920,1080,60");
    EXPECT_FALSE(Bool("return prefs.scfa_windowed_menu_active"));
  }

  TEST_F(
    LuaWindowedMenu,
    RestoreForGameAfterTheLobbyRestoredSwitchesNoMore
  )
  {
    Run("ApplyIfInMenu() Apply(false) RestoreForGame()");
    EXPECT_EQ(Num("return table.getn(executed)"), 2);
    EXPECT_EQ(Str("return executed[2]"), "SC_PrimaryAdapter 1920,1080,60");
  }

  TEST_F(
    LuaWindowedMenu,
    WindowTheEngineOpenedForTheMenuIsNotSwitchedAgain
  )
  {
    Run("prefs.scfa_windowed_menu_active = true ApplyIfInMenu()");
    EXPECT_EQ(Num("return table.getn(executed)"), 0);
  }

  TEST_F(
    LuaWindowedMenu,
    SecondMonitorKeepsItsHead
  )
  {
    Run("heads = 2 profileOptions.secondary_adapter = '1280,1024,60' ApplyIfInMenu()");
    EXPECT_EQ(Num("return table.getn(executed)"), 0);

    Run("profileOptions.primary_adapter = 'borderless' ApplyIfInMenu()");
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter windowed");
  }

  TEST_F(
    LuaWindowedMenu,
    AKeptSecondMonitorThatIsAwayLeavesNoMatchInTheMenusWindow
  )
  {
    // The engine made one head and opened the menu's window, as the second display wasn't there (#1043).
    Run(R"(
      profileOptions.secondary_adapter = '1280,1024,60'
      prefs.scfa_windowed_menu_active = true
      RestoreForGame()
    )");
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter 1920,1080,60");
    EXPECT_FALSE(Bool("return prefs.scfa_windowed_menu_active"));
  }

  TEST_F(
    LuaWindowedMenu,
    RestoreForGameIsNoOpWhenDisabled
  )
  {
    Run("profileOptions.windowed_menu = 0 RestoreForGame()");
    EXPECT_EQ(Num("return table.getn(executed)"), 0);
  }

  TEST_F(
    LuaWindowedMenu,
    FreshProfileFallsBackToDefaultBorderlessAndOptionLookup
  )
  {
    Run("profileOptions = { windowed_menu = 1 } ApplyIfInMenu()");
    EXPECT_EQ(Str("return GetTargetAdapter()"), "borderless");
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter windowed");

    Run("executed = {} fallbackPrimaryAdapter = 'windowed'");
    EXPECT_TRUE(Bool("return GetTargetAdapter() == nil"));
    Run("Apply(false)");
    EXPECT_EQ(Num("return table.getn(executed)"), 0);
  }

  TEST_F(
    LuaWindowedMenu,
    BorderlessCliArgOverridesAutomaticSwitching
  )
  {
    Run("cliArgs['/borderless'] = true ApplyIfInMenu()");
    EXPECT_TRUE(Bool("return GetTargetAdapter() == nil"));
    EXPECT_EQ(Num("return table.getn(executed)"), 0);
  }

  TEST_F(
    LuaWindowedMenu,
    ToggleAndPrimaryAdapterSyncAvoidDuplicateCommands
  )
  {
    Run("ApplyIfInMenu() ApplyIfInMenu()");
    EXPECT_EQ(Num("return table.getn(executed)"), 1);
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter windowed");

    Run("Apply(false) Apply(false)");
    EXPECT_EQ(Num("return table.getn(executed)"), 2);
    EXPECT_EQ(Str("return executed[2]"), "SC_PrimaryAdapter 1920,1080,60");

    Run("OnPrimaryAdapterChanged('windowed') Apply(false)");
    EXPECT_EQ(Num("return table.getn(executed)"), 3);
    EXPECT_EQ(Str("return executed[3]"), "SC_PrimaryAdapter 1920,1080,60");
  }

  TEST_F(
    LuaWindowedMenu,
    LobbyCheckboxChoiceIsTheStoredOne
  )
  {
    Run("legacyWindowedLobby = 'false' ApplyIfInMenu()");
    EXPECT_FALSE(Bool("return IsEnabled()"));
    EXPECT_EQ(Num("return table.getn(executed)"), 0);

    Run("SyncOption()");
    EXPECT_EQ(Num("return profileOptions.windowed_menu"), 0);

    Run("legacyWindowedLobby = nil profileOptions.windowed_menu = 1 SyncOption()");
    EXPECT_EQ(Str("return legacyWindowedLobby"), "true");
  }

  TEST_F(
    LuaWindowedMenu,
    StartupKeepsAChoiceFromBeforeTheOption
  )
  {
    Run("legacyWindowedLobby = 'true' profileOptions.windowed_menu = 0 OnOptionSet(0, true)");
    EXPECT_EQ(Str("return legacyWindowedLobby"), "true");
    EXPECT_EQ(Num("return profileOptions.windowed_menu"), 1);
    EXPECT_EQ(Num("return table.getn(executed)"), 0);
  }

  TEST_F(
    LuaWindowedMenu,
    PlayerChangeStoresAndApplies
  )
  {
    Run("legacyWindowedLobby = 'false' OnOptionSet(1, false)");
    EXPECT_EQ(Str("return legacyWindowedLobby"), "true");
    EXPECT_EQ(Str("return executed[1]"), "SC_PrimaryAdapter windowed");

    Run("OnOptionSet(0, false)");
    EXPECT_EQ(Str("return legacyWindowedLobby"), "false");
    EXPECT_EQ(Str("return executed[2]"), "SC_PrimaryAdapter 1920,1080,60");
  }
} // namespace
