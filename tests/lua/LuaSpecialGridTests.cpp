// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: FAF's grid of the build menu (/lua/ui/controls/specialgrid.lua) as scfa-lua.nx2
// ships it (data/fa-lua, the patch ui-specialgrid-holes). A selection whose buttons don't all fit, after one whose
// buttons did, leaves buttons behind the last one that fits. FAF's own grid destroyed the first of them, met the hole
// it left, and stopped the selection change with an error: the build menu stayed half filled, and the selection's sound
// and rally points were skipped. The grid has to keep its buttons without a hole, as it counts them to scroll and lays
// each out from the one before. Each replacement the manifest lists for that file runs the same selections, as a row
// and as a column, with stand-ins for the controls and their layout.

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  const std::filesystem::path kFaLuaDir = SCFA_FA_LUA_DIR;

  /**
   * The replacements of FAF's grid that the manifest lists, relative to data/fa-lua.
   */
  [[nodiscard]] std::vector<std::string> GridReplacements()
  {
    std::ifstream manifest(kFaLuaDir / "manifest.txt");
    std::vector<std::string> files;
    std::string line;
    while (std::getline(manifest, line)) {
      std::istringstream fields(line);
      std::string hash;
      std::string path;
      std::string file;
      if (fields >> hash >> path >> file && path == "/lua/ui/controls/specialgrid.lua") {
        files.push_back(file);
      }
    }
    return files;
  }

  [[nodiscard]] std::string Contents(
    const std::filesystem::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  /**
   * A control's lazy values are calls that give a number; Set takes a number or a function. The grid's buttons are laid
   * out from its left or its top, each from the one before, which it names in `after`.
   */
  constexpr const char* kStandIns = R"(
    local function Var(value)
      local var = {}
      function var:Set(given)
        if type(given) == 'function' then
          self.get = given
        else
          self.get = function() return given end
        end
      end
      setmetatable(var, {__call = function(self) return self.get() end})
      var:Set(value)
      return var
    end
    local function Sized(control)
      for _, name in {'Left', 'Right', 'Top', 'Bottom', 'Width', 'Height'} do
        control[name] = Var(0)
      end
      return control
    end
    local Group = {__init = function(self, parent) Sized(self) end}
    local layout = {}
    local function Lay(control, first, last, size, from)
      control[first]:Set(from)
      control[last]:Set(function() return control[first]() + control[size]() end)
    end
    function layout.AtLeftIn(control, parent)
      Lay(control, 'Left', 'Right', 'Width', function() return parent.Left() end)
    end
    function layout.RightOf(control, other)
      control.after = other
      Lay(control, 'Left', 'Right', 'Width', function() return other.Right() end)
    end
    function layout.AtTopIn(control, parent)
      Lay(control, 'Top', 'Bottom', 'Height', function() return parent.Top() end)
    end
    function layout.Below(control, other)
      control.after = other
      Lay(control, 'Top', 'Bottom', 'Height', function() return other.Bottom() end)
    end
    function layout.AtVerticalCenterIn() end
    function layout.AtHorizontalCenterIn() end
    function import(path)
      if path == '/lua/maui/layouthelpers.lua' then
        return layout
      elseif path == '/lua/maui/group.lua' then
        return {Group = Group}
      end
      return {}
    end
    function ClassUI(base)
      return function(class)
        class.__index = class
        return setmetatable(class, {
          __index = base,
          __call = function(self, parent, vertical)
            local object = setmetatable({}, class)
            class.__init(object, parent, vertical)
            return object
          end,
        })
      end
    end
    if not table.getsize then
      function table.getsize(t)
        local count = 0
        for _ in t do
          count = count + 1
        end
        return count
      end
    end
  )";

  /**
   * The build menu's grid, 100 long: a narrow button takes 10 of it, a wide one 30. It runs in the chunk of the
   * stand-ins and the grid, after them, with `vertical` set before.
   */
  constexpr const char* kGrid = R"(
    grid = SpecialGrid({}, vertical)
    grid.Right:Set(100)
    grid.Bottom:Set(100)
    grid.CreateElement = function()
      local button = Sized({shown = true})
      function button:Show() self.shown = true end
      function button:Hide() self.shown = false end
      function button:Destroy()
        self.destroyed = true
        for _, edge in {'Left', 'Right', 'Top', 'Bottom'} do
          self[edge]:Set(function() error('a button is laid out from a destroyed one') end)
        end
      end
      return button
    end
    grid.SetControlToType = function(button, type)
      local size = type == 'wide' and 30 or 10
      button.Width:Set(size)
      button.Height:Set(size)
    end
    local function ScrollButton()
      local button = {}
      function button:Enable() self.enabled = true end
      function button:Disable() self.enabled = false end
      return button
    end
    back, forward, first, last = ScrollButton(), ScrollButton(), ScrollButton(), ScrollButton()
    grid:SetupScrollControls(back, forward, first, last)
    function Press(button)
      if not button.enabled then
        error('the scroll button is off')
      end
      button:OnClick()
    end
    -- A selection's build menu: the wide buttons, then the narrow ones.
    function Select(wide, narrow)
      local data = {}
      for place = 1, wide + narrow do
        data[place] = {type = place <= wide and 'wide' or 'narrow', place = place}
      end
      grid:Refresh(data)
    end
    -- The places in the build menu that show, as 'first-last', or what is wrong with the grid's buttons.
    function Shown()
      local from, to, before
      for index = 1, table.getsize(grid.Items) do
        local button = grid.Items[index]
        if not button then
          return 'a hole at ' .. index
        elseif button.destroyed then
          return 'a destroyed button at ' .. index
        elseif button.after ~= before then
          return 'button ' .. index .. ' is not laid out from the one before'
        elseif button[vertical and 'Bottom' or 'Right']() > 100 then
          return 'button ' .. index .. ' reaches past the grid'
        elseif button.shown then
          if index > 1 and button.Data.place ~= to + 1 then
            return 'button ' .. index .. ' shows place ' .. button.Data.place
          end
          from = from or button.Data.place
          to = button.Data.place
        end
        before = button
      end
      return from .. '-' .. to
    end
  )";

  class LuaSpecialGrid : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * Runs `check` with each replacement's grid, laid out as a row and as a column.
     */
    void WithEachGrid(
      const std::function<void()>& check
    )
    {
      const std::vector<std::string> replacements = GridReplacements();
      ASSERT_FALSE(replacements.empty()) << "no replacement of /lua/ui/controls/specialgrid.lua in the manifest";
      for (const std::string& file : replacements) {
        const std::string grid = Contents(kFaLuaDir / file);
        ASSERT_FALSE(grid.empty()) << file;
        for (const char* vertical : {"false", "true"}) {
          SCOPED_TRACE(file + ", vertical = " + vertical);
          Run(std::string("vertical = ") + vertical);
          Run(std::string(kStandIns) + grid + kGrid);
          check();
        }
      }
    }

    [[nodiscard]] std::string Shown()
    {
      return Str("return Shown()");
    }
  };

  TEST_F(
    LuaSpecialGrid,
    ASelectionWhoseButtonsDontAllFitAfterOneWhoseDidHidesTheRest
  )
  {
    WithEachGrid([this] {
      Run("Select(0, 8)");
      EXPECT_EQ(Shown(), "1-8");
      // Three wide ones fit, and the five buttons after them go.
      Run("Select(8, 0)");
      EXPECT_EQ(Shown(), "1-3");
      Run("Select(0, 8)");
      EXPECT_EQ(Shown(), "1-8");
    });
  }

  /**
   * The fourth doesn't fit beside a wide one, but the narrow ones after it still end inside the grid: they can't stay,
   * as they are laid out from the fourth.
   */
  TEST_F(
    LuaSpecialGrid,
    ButtonsOfMixedWidthsLeaveNoneBehindTheFirstThatDoesntFit
  )
  {
    WithEachGrid([this] {
      Run("Select(0, 8)");
      Run("Select(2, 6)");
      EXPECT_EQ(Shown(), "1-3");
      EXPECT_EQ(Num("return table.getsize(grid.Items)"), 3);
      Run("Select(0, 8)");
      EXPECT_EQ(Shown(), "1-8");
    });
  }

  TEST_F(
    LuaSpecialGrid,
    ScrollingAndPagingReachEveryButtonAfterASelectionWhoseButtonsAllFit
  )
  {
    WithEachGrid([this] {
      Run("Select(0, 8)");
      EXPECT_FALSE(Bool("return forward.enabled"));
      Run("Select(5, 0)");
      EXPECT_FALSE(Bool("return back.enabled"));
      ASSERT_TRUE(Bool("return forward.enabled"));
      Run("Press(forward)");
      EXPECT_EQ(Shown(), "2-4");
      Run("Press(last)");
      EXPECT_EQ(Shown(), "3-5");
      EXPECT_FALSE(Bool("return forward.enabled"));
      Run("Press(back)");
      EXPECT_EQ(Shown(), "2-4");
      Run("Press(first)");
      EXPECT_EQ(Shown(), "1-3");
    });
  }

  /**
   * The construction panel clears the buttons when the grid's edge moves, wherever the grid is scrolled to.
   */
  TEST_F(
    LuaSpecialGrid,
    AScrolledGridFillsAgainAfterItsButtonsWereCleared
  )
  {
    WithEachGrid([this] {
      Run("Select(0, 20)");
      Run("Press(forward)");
      EXPECT_EQ(Shown(), "2-10");
      Run("grid:ClearItems() grid:CalcVisible()");
      EXPECT_EQ(Shown(), "2-10");
    });
  }
} // namespace
