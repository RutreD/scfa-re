// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Escape while a game loads (data/scfa/modules/lua/ui/game/leaveload.lua): asks once, leaves with Yes, goes on loading
// with No, and leaves the key to others when nothing loads or the menu's background game does.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLeaveLoad : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        loading, suppressed, battle = false, false, false
        exits, quits, asked, cursor, gpgnet = 0, 0, 0, 'hidden', false
        function HasCommandLineArg(name) return gpgnet and name == '/gpgnet' end
        function LOG() end
        function WorldIsLoading() return loading end
        function ExitGame() exits = exits + 1 end
        function GetFrame() return {} end
        function GetCursor()
          return { Show = function() cursor = 'shown' end, Hide = function() cursor = 'hidden' end }
        end
        function IsDestroyed(control) return control.gone == true end
        function import(path)
          if path == '/lua/ui/game/gamemain.lua' then
            return { supressExitDialog = suppressed }
          elseif path == '/scfa/modules/lua/ui/launcher/battle.lua' then
            return { Loading = function() return battle end, InBattle = function() return false end }
          elseif path == '/lua/ui/dialogs/eschandler.lua' then
            return { SafeQuit = function() quits = quits + 1 end }
          elseif path == '/lua/ui/uiutil.lua' then
            return { QuickDialog = function(parent, text, yes, onYes, no, onNo)
              asked = asked + 1
              dialog = { Yes = onYes, No = onNo }
              return dialog
            end }
          end
          error('unexpected import ' .. path)
        end
      )");
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../game/leaveload.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };
} // namespace

TEST_F(
  LuaLeaveLoad,
  AsksOnceAndLeavesWithYes
)
{
  Run("loading = true");
  EXPECT_TRUE(Bool("return OnEscape()"));
  EXPECT_TRUE(Bool("return OnEscape()"));
  EXPECT_EQ(Num("return asked"), 1.0);
  EXPECT_EQ(Str("return cursor"), "shown");
  EXPECT_EQ(Num("return exits"), 0.0);
  Run("dialog.Yes()");
  EXPECT_EQ(Num("return exits"), 1.0);
}

TEST_F(
  LuaLeaveLoad,
  AGameOfTheFafClientEndsTheProgram
)
{
  Run("loading = true gpgnet = true OnEscape() dialog.Yes()");
  EXPECT_EQ(Num("return quits"), 1.0);
  EXPECT_EQ(Num("return exits"), 0.0);
}

TEST_F(
  LuaLeaveLoad,
  NoGoesOnLoadingAndTheKeyAsksAgain
)
{
  // The simulation is being made: the world doesn't count as loading any more, and the loading screen is still up.
  Run("suppressed = true OnEscape() dialog.No()");
  EXPECT_EQ(Num("return exits"), 0.0);
  EXPECT_EQ(Str("return cursor"), "hidden");
  EXPECT_TRUE(Bool("return OnEscape()"));
  EXPECT_EQ(Num("return asked"), 2.0);
}

TEST_F(
  LuaLeaveLoad,
  LeavesTheKeyAloneWhenNothingOfThePlayersLoads
)
{
  EXPECT_FALSE(Bool("return OnEscape()"));
  Run("loading = true battle = true");
  EXPECT_FALSE(Bool("return OnEscape()"));
  EXPECT_EQ(Num("return asked"), 0.0);
}
