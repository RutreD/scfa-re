// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine's hook of FAF's /lua/ui/game/score.lua (data/scfa/lua/ui/game/score.lua): the score table's frame is as
// high as its rows, also after the UI scale changed in the match (issue #1207). The engine appends the hook to FAF's
// file, so the test runs a stand-in for FAF's file with the hook after it.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  std::string FileText(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  class LuaScoreHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(
        R"(
        function import(name) return { Glyphs = {}, Enabled = function() return false end,
          Attach = function(line, panel) table.insert(counters, { line, panel }) end } end
        counters = {}
        LayoutHelpers = {}
        function WARN(text) warned = text end
        scale = 1
        -- A size as the interface has them (lazyvar.lua): a number, or a function that is asked each time.
        local function Size(value)
          return setmetatable({ Set = function(self, new) value = new end },
            { __call = function() if type(value) == 'function' then return value() end return value end })
        end
        local function Row(height)
          return { Height = Size(function() return height * scale end), IsHidden = function() return false end }
        end

        controls = {}
        local observerLine = false
        function armyGroupHeight()
          local height = 0
          for _, line in controls.armyLines do height = height + line.Height() end
          return height
        end
        function SetLayout() end
        function SetupPlayerLines()
          controls.armyLines = {}
          for army = 1, 8 do controls.armyLines[army] = Row(18) end
          controls.armyLines[8].MapName = {}
        end
        function CreateScoreUI(parent)
          controls.armyGroup = { Height = Size(0) }
          SetLayout()
          SetupPlayerLines()
          controls.armyGroup.Height:Set(armyGroupHeight())
        end
        function _OnBeat()
          if watching and not observerLine then
            observerLine = Row(18)
            table.insert(controls.armyLines, observerLine)
            controls.armyGroup.Height:Set(armyGroupHeight())
          end
        end
        )" +
        FileText(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/score.lua")
      );
    }
  };

  TEST_F(
    LuaScoreHook,
    TheFrameFollowsTheRowsToANewScale
  )
  {
    Run("CreateScoreUI()");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 144);
    Run("scale = 2");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 288);
    EXPECT_EQ(Str("return tostring(warned)"), "nil");
  }

  TEST_F(
    LuaScoreHook,
    TheObserversRowIsInTheFrameToo
  )
  {
    Run("CreateScoreUI() _OnBeat() watching = true _OnBeat()");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 162);
    Run("scale = 2 _OnBeat()");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 324);
    Run("scale = 1 CreateScoreUI()");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 144) << "a second game's table";
    Run("scale = 2");
    EXPECT_EQ(Num("return controls.armyGroup.Height()"), 288);
  }

  TEST_F(
    LuaScoreHook,
    TheFrameCounterStandsOnTheMapsLine
  )
  {
    Run("controls.bg = {} CreateScoreUI()");
    EXPECT_EQ(Num("return table.getn(counters)"), 1);
    EXPECT_TRUE(Bool("return counters[1][1] == controls.armyLines[8] and counters[1][2] == controls.bg"));
    EXPECT_EQ(Str("return tostring(warned)"), "nil");
  }
} // namespace
