// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Who won a match, from the sim's result (the hook of FAF's gameresult.lua) to the title and the players' rows of the
// updated score screen (endglass.lua). FAF puts the winner out of the game too, so that must not read as a defeat.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaMatchResult : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        -- FAF's file, which the hook is appended to.
        announced, shownByFaf, updatedLook = {}, {}, false
        function DoGameResult(army, result) table.insert(shownByFaf, army .. ' ' .. result) end
        function GetFocusArmy() return 1 end
        function LOG() end
        nothing = function() end

        remaster = { Enabled = function() return updatedLook end }
        modules = {
          ['/scfa/modules/lua/ui/remaster/remaster.lua'] = remaster,
          ['/lua/ui/game/tabs.lua'] = { OnGameOver = nothing, AddModeText = nothing, TabAnnouncement = nothing },
          ['/lua/ui/dialogs/score.lua'] = {},
          ['/scfa/modules/lua/ui/game/noticeglass.lua'] = { Result = function(victory) banner = victory end },
          ['/lua/maui/bitmap.lua'] = {},
          ['/lua/maui/layouthelpers.lua'] = { FillParent = nothing },
          ['/lua/ui/uiutil.lua'] = {},
          ['/scfa/modules/lua/ui/remaster/frame.lua'] = { Faction = nothing, Attach = nothing },
          ['/scfa/modules/lua/ui/remaster/vector.lua'] = { Parts = { N = tostring } },
          ['/scfa/modules/lua/ui/launcher/optionspage.lua'] = {},
          ['/scfa/modules/lua/ui/launcher/anim.lua'] = { Leave = nothing },
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = {
            T = function(text, ...) return arg.n > 0 and string.format(text, unpack(arg)) or text end,
          },
        }
        function import(path) return modules[path] or error('unexpected import ' .. path) end
        function Sound() end
        function PlaySound() end
        function LOC(text) return text end
        MyArmyResultStrings = { draw = 'a draw' }

        -- The window and a canvas that only notes the texts put on it.
        root = { Depth = { Set = nothing }, DisableHitTest = nothing }
        modules['/lua/maui/group.lua'] = { Group = function() return root end }
        panel = { Width = function() return 1832 end, Height = function() return 1020 end }
        modules['/scfa/modules/lua/ui/launcher/widgets.lua'] = { Modal = function() return { panel = panel } end }
        canvas = setmetatable({ T = {} }, { __index = function() return nothing end })
        function canvas.Fit(text) return text end
        function canvas.Text(list, x, y, text, size, color)
          table.insert(texts, text)
          colorOf[text] = color
          return {}
        end
        function canvas.ScrollArea() return { canvas = canvas, SetContentHeight = nothing } end
        modules['/scfa/modules/lua/ui/remaster/glass.lua'] = {
          Canvas = function() return canvas end, Px = function() return 1 end,
          Argb = function(color) return color end, WidthChars = string.len, Lights = nothing,
        }
        function GetCursor() return { Show = nothing } end
        function GetFrame() return { GetTopmostDepth = function() return 1 end } end
        function GetGameTime() return '00:00:51' end
        function SessionGetScenarioInfo() return {} end

        armies = {}
        function GetArmiesTable() return { armiesTable = armies } end
        local function Player(name, out)
          local stat = { count = 0, mass = 0, energy = 0, total = 0, rate = 0, excess = 0 }
          table.insert(armies, { nickname = name, showScore = true, outOfGame = out })
          return { name = name, general = { score = 0, kills = stat, built = stat, lost = stat }, resources = {
            massin = stat, massout = stat, energyin = stat, energyout = stat,
            storage = { storedMass = 0, maxMass = 0, storedEnergy = 0, maxEnergy = 0 } } }
        end
        function ScreenOf(victory, firstOut, secondOut)
          armies, texts, colorOf = {}, {}, {}
          local current = { Player('Ann', firstOut), Player('Ben', secondOut) }
          endglass.Open(victory, { current = current, history = {} })
          local title, rows = texts[1], {}
          for i, text in texts do
            if text == 'Ann' or text == 'Ben' then
              table.insert(rows, text .. ' ' .. texts[i + 1])
            end
          end
          return title .. ': ' .. table.concat(rows, ', ')
        end
      )");
      std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/gameresult.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run("modules['/lua/ui/game/gameresult.lua'] = { ScfaResultOf = ScfaResultOf }");
      LoadModule("endglass", std::string(SCFA_LAUNCHER_LUA_DIR) + "/../game/endglass.lua");
    }
  };

  TEST_F(
    LuaMatchResult,
    TheWinnerReadsVictoryThoughOutOfTheGame
  )
  {
    Run("DoGameResult(2, 'defeat -10') DoGameResult(1, 'victory 10')");
    EXPECT_EQ(Str("return ScreenOf(true, true, true)"), "Victory: Ann Victory, Ben Defeated");
    EXPECT_NE(Str("return colorOf.Victory"), Str("return colorOf.Defeated"));
    // The loser's own screen.
    EXPECT_EQ(Str("return ScreenOf(false, true, true)"), "Defeat: Ann Victory, Ben Defeated");
  }

  TEST_F(
    LuaMatchResult,
    ADrawNamesNoWinner
  )
  {
    Run("DoGameResult(1, 'draw 0') DoGameResult(2, 'draw 0')");
    EXPECT_EQ(Str("return ScreenOf(nil, true, true)"), "Score: Ann Draw, Ben Draw");
  }

  TEST_F(
    LuaMatchResult,
    AMatchWithoutResultsGoesByWhoIsOut
  )
  {
    EXPECT_EQ(Str("return ScreenOf(nil, false, true)"), "Score: Ann , Ben Defeated");
    EXPECT_EQ(Str("return ScreenOf(true, false, true)"), "Victory: Ann Victory, Ben Defeated");
  }

  TEST_F(
    LuaMatchResult,
    TheFirstResultOfAnArmyCounts
  )
  {
    Run("DoGameResult(3, 'score 512')");
    EXPECT_TRUE(Bool("return ScfaResultOf(3) == nil")) << "a score is not a result";
    Run("DoGameResult(3, 'defeat -10') DoGameResult(3, 'victory 10')");
    EXPECT_EQ(Str("return ScfaResultOf(3)"), "defeat");
    // The updated look shows the player's own result itself.
    Run("updatedLook = true DoGameResult(1, 'victory 10') DoGameResult(1, 'defeat -10')");
    EXPECT_EQ(Str("return ScfaResultOf(1)"), "victory");
    EXPECT_TRUE(Bool("return banner"));
    // FAF's handler still gets the sim's whole string.
    EXPECT_EQ(Str("return shownByFaf[1] .. ', ' .. shownByFaf[2]"), "3 score 512, 3 defeat -10");
  }
} // namespace
