// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine's hook of FAF's /lua/ui/game/construction.lua (data/scfa/lua/ui/game/construction.lua): with the touch
// scheme Griff a build icon puts its building into the draft (griff.lua BuildIconClicked), and in Griff Enhanced its
// further taps go through the building's techs (the hook of FAF's hotbuild.lua). The engine appends the hook to FAF's
// file, so the test runs a stand-in for FAF's file with the hook after it, and Griff's own file.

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

  class LuaConstructionHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        local StandIn = {}
        local function New() return setmetatable({}, StandIn) end
        StandIn.__index = New
        StandIn.__call = New

        -- FAF's build mode (commandmode.lua) and the engine's side of Griff.
        mode = {false, false}
        files = {
          ['/lua/ui/game/commandmode.lua'] = {
            GetCommandMode = function() return mode end,
            EndCommandMode = function() mode = {false, false} end,
          },
          ['/scfa/modules/lua/ui/griff/griffkeys.lua'] = {Enhanced = function() return enhanced end},
          ['/lua/keymap/hotbuild.lua'] = {ScfaTap = function(id) return id .. ' or its next' end},
        }
        function import(name) return files[name] or New() end
        wanted = true
        function Griff_Wanted() return wanted end
        function Griff_Draft(id) drafted = id end
        function WARN(text) warned = text end
        categories = {ENGINEER = 'engineers'}
        function GetSelectedUnits() return {'an engineer'} end
        function EntityCategoryFilterDown(category, units) return units end
        function table.empty(list) return table.getn(list) == 0 end)");
      Run(FileText(std::string(SCFA_GRIFF_LUA_DIR) + "/griff.lua"));
      Run("files['/scfa/modules/lua/ui/griff/griff.lua'] = {BuildIconClicked = BuildIconClicked}");
      // FAF's panel: its grid (specialgrid.lua) shows its items from its top on, one a button. A build icon's click
      // arms FAF's build mode for the button's item and ends in RefreshUI, which puts the grid on its first page again
      // (Refresh) and gives each button the item of its slot there (CalcVisible).
      Run(
        R"(
        grid = {top = 1, buttons = {{}, {}}, items = {
          {type = 'item', id = 'ueb1101'}, {type = 'item', id = 'ueb1103'}, {type = 'item', id = 'ueb3101'},
        }}
        function grid:CalcVisible()
          for slot, button in self.buttons do button.Data = self.items[self.top + slot - 1] end
        end
        function grid:Show(top)
          self.top = top
          self:CalcVisible()
        end
        controls = {choices = grid}
        function OnClickHandler(button, modifiers)
          if button.Data.type == 'item' and modifiers.Left then
            mode = {'build', {name = button.Data.id}}
          end
          grid:Show(1)
        end
        )" +
        FileText(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/construction.lua")
      );
    }
  };

  TEST_F(
    LuaConstructionHook,
    AnIconDraftsTheBuildingItArmedOnAnyPage
  )
  {
    Run("grid:Show(1) OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "ueb1103");
    // The radar, last of the T1 engineer's icons: FAF's handler has put another building on its button since.
    Run("grid:Show(2) OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "ueb3101");
    EXPECT_EQ(Str("return tostring(mode[1])"), "false") << "FAF's ghost stays beside the draft";
    EXPECT_EQ(Str("return tostring(warned)"), "nil");
  }

  /**
   * Griff Enhanced: the taps on an icon go through its building's techs, so the icon has to stay under the finger.
   */
  TEST_F(
    LuaConstructionHook,
    AnIconsFurtherTapsFindItWhereItWas
  )
  {
    Run("enhanced = true grid:Show(2) OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "ueb3101 or its next");
    EXPECT_EQ(Str("return grid.buttons[2].Data.id"), "ueb3101") << "FAF put the panel back on its first page";
    Run("enhanced = false OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "ueb3101") << "Griff";
    EXPECT_EQ(Str("return grid.buttons[2].Data.id"), "ueb1103") << "Griff leaves the page to FAF";
    EXPECT_EQ(Str("return tostring(warned)"), "nil");
  }

  /**
   * A later FAF may rename what the taps use of its build keys' cycle.
   */
  TEST_F(
    LuaConstructionHook,
    AFailedTapStillDraftsTheIconsBuilding
  )
  {
    Run("enhanced = true files['/lua/keymap/hotbuild.lua'] = {ScfaTap = function() error('no cycleMap', 0) end}");
    Run("grid:Show(1) OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "ueb1103");
    EXPECT_TRUE(scfa_lua_tests::Contains(Str("return tostring(warned)"), "Griff: a build icon: no cycleMap"));
  }

  TEST_F(
    LuaConstructionHook,
    TheMouseSchemeKeepsFafsGhost
  )
  {
    Run("wanted = false grid:Show(2) OnClickHandler(grid.buttons[2], {Left = true})");
    EXPECT_EQ(Str("return tostring(drafted)"), "nil");
    EXPECT_EQ(Str("return mode[2].name"), "ueb3101");
  }
} // namespace
