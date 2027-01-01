// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the player of a game on a game server reads once that server is gone for good (uimain.lua, OnServerGameLost).

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaServerGameLost : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        -- The hook's other blocks step aside for names the module already has.
        UpdateRejoinScreen = true
        OnDisplayScaleChanged = true
        OnServerFocusRefused = true
        OnServerPlayerAway = true
        function DiskGetFileInfo() return true end
        function EscapeHandler() end
        function LOG() end
        function GetFrame() return 'frame' end
        function ForkThread(body) body() end
        function WaitSeconds() end
        function GetFocusArmy() return 1 end
        function GetArmiesTable() return {armiesTable = {{outOfGame = false}}} end
        clients = {{connected = true, ['local'] = true}, {connected = true, ['local'] = false}}
        function GetSessionClients() return clients end
        exits, connectivityClosed, dialogs = 0, 0, {}
        function ExitGame() exits = exits + 1 end
        hotstats = {}
        score = {scoreScreenActive = false, opened = 0}
        function score.CreateDialog(victory) score.opened = score.opened + 1 score.victory = victory end
        results = {}
        modules = {
          ['/lua/ui/game/gameresult.lua'] = { ScfaResultOf = function(army) return results[army] end },
          ['/lua/ui/dialogs/hotstats.lua'] = hotstats,
          ['/lua/ui/dialogs/score.lua'] = score,
          ['/lua/ui/dialogs/disconnect.lua'] = {
            DestroyDialog = function() connectivityClosed = connectivityClosed + 1 end,
          },
          ['/lua/ui/uiutil.lua'] = {
            QuickDialog = function(parent, text, button, onButton)
              local dialog = {text = text, button = button, onButton = onButton}
              function dialog:Destroy() self.gone = true end
              table.insert(dialogs, dialog)
              return dialog
            end,
          },
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = {
            T = function(text, ...) return arg.n > 0 and string.format(text, unpack(arg)) or text end,
          },
        }
        function import(path) return modules[path] or error('unexpected import ' .. path) end
      )");
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../../../../lua/ui/uimain.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }

    std::string Told(
      const std::string& arguments
    )
    {
      Run("dialogs = {} OnServerGameLost(" + arguments + ")");
      EXPECT_EQ(Num("return table.getn(dialogs)"), 1.0) << arguments;
      return Str("return dialogs[1].text");
    }
  };
} // namespace

TEST_F(
  LuaServerGameLost,
  TheMessageStandsWhereTheConnectivityWindowWas
)
{
  EXPECT_EQ(Told("'', false"), "The connection to the game server is lost. This match can't go on here.");
  EXPECT_EQ(Num("return connectivityClosed"), 1.0);
  EXPECT_EQ(Str("return dialogs[1].button"), "<LOC _Exit>Exit");
  EXPECT_EQ(Num("return exits"), 0.0);
  Run("dialogs[1].onButton()");
  EXPECT_EQ(Num("return exits"), 1.0);
}

TEST_F(
  LuaServerGameLost,
  ItSaysWhoEndedTheMatchAndWhetherThereIsAWayBack
)
{
  EXPECT_EQ(
    Told("'', true"),
    "The connection to the game server is lost. This match can't go on here. "
    "If it is still running, the launcher shows you the way back."
  );
  EXPECT_EQ(Told("'stopped by the organiser', false"), "The organiser has ended this match.");
  EXPECT_EQ(
    Told("'stopped by the organiser: 100% rain, no play', false"),
    "The organiser has ended this match: 100% rain, no play"
  );
  EXPECT_EQ(Told("'stopped by signal 15', false"), "The game server is gone. This match can't go on.");
  EXPECT_EQ(Told("'the sim driver failed', false"), "The game server is gone. This match can't go on.");
  EXPECT_EQ(Told("'the game is done', false"), "The match is over.");
}

TEST_F(
  LuaServerGameLost,
  AMatchThatEndedWithItsScoreShowsOnlyThatScreen
)
{
  // The score history came with the last views: its screen opens, and no message covers it.
  Run("hotstats.scoreData = {interval = 10, current = {}, history = {}} OnServerGameLost('the game is done', false)");
  EXPECT_EQ(Num("return score.opened"), 1.0);
  EXPECT_TRUE(Bool("return score.victory"));
  EXPECT_EQ(Num("return table.getn(dialogs)"), 0.0);
  // It is open already.
  Run("score.scoreScreenActive = true OnServerGameLost('the game is done', false)");
  EXPECT_EQ(Num("return score.opened"), 1.0);
  EXPECT_EQ(Num("return table.getn(dialogs)"), 0.0);
}

TEST_F(
  LuaServerGameLost,
  TheScoreScreenGoesByTheSimsResult
)
{
  // Everybody is out of the game at its end, the winner as well.
  Run(R"(
    function GetArmiesTable() return {armiesTable = {{outOfGame = true}}} end
    hotstats.scoreData = {interval = 10, current = {}, history = {}}
    function Ends(result, why) results[1] = result OnServerGameLost(why, false) return tostring(score.victory) end
  )");
  EXPECT_EQ(Str("return Ends('victory', 'the game is done')"), "true");
  EXPECT_EQ(Str("return Ends('defeat', 'the game is done')"), "false");
  EXPECT_EQ(Str("return Ends('draw', 'the game is done')"), "nil");
  EXPECT_EQ(Str("return Ends('victory', 'stopped by the organiser')"), "true") << "won before it was stopped";
}

TEST_F(
  LuaServerGameLost,
  AStoppedMatchHasNoWinnerAndSaysWhoStoppedIt
)
{
  // The score history comes with a stopped match too: the screen names no winner, and the message stands over it.
  Run(R"(
    army = {outOfGame = false}
    function GetArmiesTable() return {armiesTable = {army}} end
    hotstats.scoreData = {interval = 10, current = {}, history = {}}
    OnServerGameLost('stopped by the organiser: rain', false)
  )");
  EXPECT_EQ(Num("return score.opened"), 1.0);
  EXPECT_TRUE(Bool("return score.victory == nil"));
  ASSERT_EQ(Num("return table.getn(dialogs)"), 1.0);
  EXPECT_EQ(Str("return dialogs[1].text"), "The organiser has ended this match: rain");
  EXPECT_EQ(Str("return dialogs[1].button"), "<LOC _Ok>OK");
  EXPECT_TRUE(Bool("return dialogs[1].onButton == nil"));
  // A player who was out of the game before that has lost it.
  Run("army.outOfGame = true OnServerGameLost('stopped by signal 15', false)");
  EXPECT_TRUE(Bool("return score.victory == false"));
}

TEST_F(
  LuaServerGameLost,
  TheMessageAboutASilentServerGivesWay
)
{
  Run("clients = {{connected = true, ['local'] = true}} OnServerGameQuiet(true)");
  ASSERT_EQ(Num("return table.getn(dialogs)"), 1.0);
  Run("quiet = dialogs[1] OnServerGameLost('', false)");
  EXPECT_TRUE(Bool("return quiet.gone == true"));
  EXPECT_EQ(Num("return table.getn(dialogs)"), 2.0);
}
