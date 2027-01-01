// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Closing the window in a game (data/scfa/lua/ui/dialogs/eschandler.lua): its Yes, and the quick-exit option, quit to
// the desktop (ScfaQuitToDesktop for the engine's ExitApplication), also in a game the in-game launcher started; in a
// lobby, and for the Esc key, FAF's own handler stays.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  /**
   * FAF's eschandler.lua, cut to the names the hook reads: HandleEsc records its calls, SafeQuit whether the flag was
   * set when it ran, QuickDialog the buttons it was given.
   */
  constexpr const char* kPrelude = R"(
    UIUtil = { QuickDialog = function(parent, text, yes, onYes, no, onNo, third, onThird)
      dialog = { text = text, onYes = onYes, onNo = onNo, Destroy = function() end }
      return dialog
    end }
    lobbyPrefs = {}
    Prefs = { GetOption = function(key) return lobbyPrefs[key] end }
    quickDialog = false
    fafCalls = {}
    function HandleEsc(quit_game) table.insert(fafCalls, tostring(quit_game)) end
    quits = {}
    function SafeQuit() table.insert(quits, tostring(rawget(_G, 'ScfaQuitToDesktop'))) end
    inGame = true
    function SessionIsActive() return inGame end
    function SessionCanRestart() return false end
    function GetCursor() return { Show = function() end } end
    function GetFrame() return {} end
    function import() return { InBattle = function() return false end } end
  )";

  class LuaEscQuit : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run(kPrelude);
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/dialogs/eschandler.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  TEST_F(
    LuaEscQuit,
    ClosingTheWindowInAGameQuitsToTheDesktop
  )
  {
    Run("HandleEsc(true)");
    EXPECT_EQ(Num("return table.getn(fafCalls)"), 0.0);
    EXPECT_EQ(Str("return dialog.text"), "<LOC EXITDLG_0000>Are you sure you'd like to quit?");
    EXPECT_EQ(Num("return table.getn(quits)"), 0.0);
    // No: nothing quits, and the next close asks again.
    Run("dialog.onNo() HandleEsc(true)");
    EXPECT_EQ(Num("return table.getn(quits)"), 0.0);
    EXPECT_EQ(Str("return tostring(rawget(_G, 'ScfaQuitToDesktop'))"), "nil");
    Run("dialog.onYes()");
    EXPECT_EQ(Str("return quits[1]"), "true");
  }

  TEST_F(
    LuaEscQuit,
    TheQuickExitOptionQuitsAtOnce
  )
  {
    Run("lobbyPrefs.quick_exit = 'true' HandleEsc(true)");
    EXPECT_EQ(Str("return quits[1]"), "true");
  }

  TEST_F(
    LuaEscQuit,
    InALobbyAndForTheEscKeyFafsHandlerStays
  )
  {
    Run("HandleEsc() inGame = false HandleEsc(true)");
    EXPECT_EQ(Str("return fafCalls[1]"), "nil");
    EXPECT_EQ(Str("return fafCalls[2]"), "true");
    EXPECT_EQ(Num("return table.getn(quits)"), 0.0);
    EXPECT_EQ(Str("return tostring(rawget(_G, 'ScfaQuitToDesktop'))"), "nil");
  }
  TEST_F(
    LuaEscQuit,
    LauncherMenuSeparatesReturnFromDesktopQuit
  )
  {
    Run(R"(
      actions = {}
      controls = {}
      menus = {main = {singlePlayer = {{action = 'ExitSPGame'}}, gpgnet = {{action = 'ExitMPGame'}}}}
      EscapeHandler = { SafeQuit = SafeQuit }
      function HasCommandLineArg(arg) return arg == '/gpgnet' and multiplayer end
      function SessionIsMultiplayer() return false end
      GameMain = {GetReplayState = function() return false end}
      function GetEngineInfo() return {CanReturnToLauncher = canReturn} end
      function import(path)
        return {Current = function() return false end, OnAndroid = function() return false end, On = function() return true end,
                Open = function(list) entries = list end}
      end
    )");
    std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/tabs.lua", std::ios::binary);
    ASSERT_TRUE(in.good());
    Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    Run("BuildContent('main')");
    EXPECT_EQ(Str("return entries[1].action"), "ExitSPGame");
    Run("canReturn = true BuildContent('main')");
    EXPECT_EQ(Str("return entries[1].action"), "ScfaExitToMenu");
    Run("multiplayer = true BuildContent('main')");
    EXPECT_EQ(Str("return entries[2].action"), "ExitMPGame");
    Run("actions[entries[1].action]()");
    EXPECT_EQ(Num("return table.getn(quits)"), 0.0);
    Run("canReturn = false dialog.onYes()");
    EXPECT_EQ(Num("return table.getn(quits)"), 0.0);
    Run("canReturn = true actions.ScfaExitToMenu() dialog.onYes()");
    EXPECT_EQ(Str("return quits[1]"), "nil");
    Run("actions.ExitMPGame() dialog.onYes()");
    EXPECT_EQ(Str("return quits[2]"), "true");
  }
} // namespace
