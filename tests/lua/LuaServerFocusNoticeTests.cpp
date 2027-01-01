// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The notices of a game on a game server (uimain.lua): the server keeps the player on their own army (issue #796), and
// the two hosts of a carried player differ (issue #721).

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaServerFocusNotice : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        -- The hook's other blocks step aside for names the module already has.
        UpdateRejoinScreen = true
        OnDisplayScaleChanged = true
        OnServerGameQuiet = true
        function DiskGetFileInfo() return true end
        function EscapeHandler() end
        cheats = 'true'
        function SessionGetScenarioInfo() return {Options = {CheatsEnabled = cheats}} end
        printed = {}
        announced = {}
        now = 100
        function LOG() end
        function GetSystemTimeSeconds() return now end
        function LOCF(text, a, b)
          local plain = string.gsub(text, '^<LOC [^>]*>', '')
          return string.format(plain, a, b)
        end
        function GetArmiesTable()
          return {armiesTable = {{nickname = 'Player 2'}, {nickname = 'Player 3'}, {name = 'ARMY_3'},
            {name = 'NEUTRAL_CIVILIAN'}, {name = 'ARMY_5'}}}
        end
        function import(path)
          if path == '/lua/ui/game/textdisplay.lua' then
            return {PrintToScreen = function(data) table.insert(printed, data) end}
          end
          if path == '/lua/ui/game/announcement.lua' then
            return {CreateAnnouncement = function(title, goal, body)
              table.insert(announced, {title = title, goal = goal, body = body})
            end}
          end
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then
            return {T = function(text, ...) return string.format(text, unpack(arg)) end}
          end
          error('unexpected import ' .. path)
        end
      )");
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../../../../lua/ui/uimain.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };
} // namespace

TEST_F(
  LuaServerFocusNotice,
  NamesTheArmyThePlayerWasKeptFrom
)
{
  Run("OnServerFocusRefused(5, 2)");
  ASSERT_EQ(Num("return table.getn(printed)"), 1.0);
  const std::string text = Str("return printed[1].text");
  EXPECT_TRUE(scfa_lua_tests::Contains(text, "keeps you on your own army")) << text;
  EXPECT_TRUE(scfa_lua_tests::Contains(text, "Units spawned for ARMY_5 belong to ARMY_5")) << text;
  EXPECT_EQ(Str("return printed[1].location"), "centertop");

  // A player's army goes by their nickname.
  Run("now = now + 10 OnServerFocusRefused(1, 2)");
  EXPECT_TRUE(scfa_lua_tests::Contains(Str("return printed[2].text"), "Player 2")) << Str("return printed[2].text");
}

TEST_F(
  LuaServerFocusNotice,
  ShowsAtMostOnceInFiveSeconds
)
{
  // FAF's spawn menu asks again with every army clicked: one notice covers a burst of them.
  Run("OnServerFocusRefused(4, 2) now = now + 2 OnServerFocusRefused(5, 2)");
  EXPECT_EQ(Num("return table.getn(printed)"), 1.0);
  Run("now = now + 4 OnServerFocusRefused(5, 2)");
  EXPECT_EQ(Num("return table.getn(printed)"), 2.0);
}

TEST_F(
  LuaServerFocusNotice,
  SaysNothingWithoutCheatsOrToAnObserver
)
{
  // Without cheats a player can't ask for another army (only after the game, when the spawn menu is gone).
  Run("cheats = 'false' OnServerFocusRefused(5, 2)");
  EXPECT_EQ(Num("return table.getn(printed)"), 0.0);
  // An observer is kept on no army (0 here), whatever they ask.
  Run("cheats = 'true' OnServerFocusRefused(5, 0)");
  EXPECT_EQ(Num("return table.getn(printed)"), 0.0);
}

TEST_F(
  LuaServerFocusNotice,
  NamesTheTwoHostsThatDiffer
)
{
  Run("OnServerHostsDiffer('Player 2', 'Player 3')");
  ASSERT_EQ(Num("return table.getn(printed)"), 1.0);
  const std::string text = Str("return printed[1].text");
  EXPECT_TRUE(scfa_lua_tests::Contains(text, "the game of Player 2's PC")) << text;
  EXPECT_TRUE(scfa_lua_tests::Contains(text, "The one on Player 3's PC differs")) << text;
  EXPECT_FALSE(scfa_lua_tests::Contains(text, "LOC")) << text;
  EXPECT_EQ(Str("return printed[1].location"), "centertop");
}

TEST_F(
  LuaServerFocusNotice,
  AnAnnouncementSaysWhatHappensToAPlayerWhoFellOut
)
{
  Run(R"(
    OnServerPlayerAway('Dostya', 'lost', 285)
    OnServerPlayerAway('Dostya', 'returning', 0)
    OnServerPlayerAway('Dostya', 'back', 0)
    OnServerPlayerAway('100% Dostya', 'gone', 0)
    OnServerPlayerAway('The host', 'lost', 0)
  )");
  ASSERT_EQ(Num("return table.getn(announced)"), 5.0);
  EXPECT_EQ(Str("return announced[1].title"), "Dostya lost the connection.");
  EXPECT_EQ(Str("return announced[1].body"), "The match goes on, and the seat is kept for 4:45.");
  EXPECT_EQ(Str("return announced[2].title"), "Dostya is on the way back.");
  EXPECT_EQ(Str("return tostring(announced[2].body)"), "nil");
  EXPECT_EQ(Str("return announced[3].title"), "Dostya is back in the game!");
  EXPECT_EQ(Str("return tostring(announced[3].body)"), "nil");
  EXPECT_EQ(Str("return announced[4].title"), "100% Dostya didn't come back in time.");
  EXPECT_EQ(Str("return announced[4].body"), "The match goes on without them.");
  EXPECT_EQ(Str("return announced[5].title"), "The host lost the connection.");
  EXPECT_EQ(Str("return announced[5].body"), "The match goes on without them.");
}
