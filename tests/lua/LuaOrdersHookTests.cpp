// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine's hook of FAF's /lua/ui/game/orders.lua (data/scfa/lua/ui/game/orders.lua): the attack-move button for
// factories. The engine appends the hook to FAF's file, so the test runs a stand-in for it with the hook after it.
// And FAF's panels as we ship them (data/fa-lua): what a selection change leaves behind.

#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaOrdersHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/orders.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string hook(std::istreambuf_iterator<char>(in), {});
      // FAF makes the buttons anew for each selection, its attack-move off but for mobile units; none while its panel
      // shows something else.
      Run(
        R"(
        local Category = {}
        local function New(name) return setmetatable({name = name}, Category) end
        Category.__mul = function(one, other) return New(one.name .. ' ' .. other.name) end
        categories = {STRUCTURE = New('structure'), RALLYPOINT = New('rallypoint')}
        function EntityCategoryFilterDown(category, units)
          local found = {}
          for _, unit in units do
            if unit == 'destroyed' then error('a destroyed unit was filtered') end
            if unit == category.name then table.insert(found, unit) end
          end
          return found
        end
        function table.empty(list) return table.getn(list) == 0 end
        function IsDestroyed(unit) return unit == 'destroyed' end
        local orderCheckboxMap = false
        function SetAvailableOrders(orders, toggles, selection)
          orderCheckboxMap = {}
          if orders then
            orderCheckboxMap['AttackMove'] = {Enable = function() enabled = true end}
          end
        end
        function Offered(orders, selection)
          enabled = false
          SetAvailableOrders(orders, {}, selection)
          return enabled
        end
        )" +
        hook
      );
    }
  };

  TEST_F(
    LuaOrdersHook,
    FactoriesAloneGetTheAttackMoveButton
  )
  {
    EXPECT_TRUE(Bool("return Offered({}, {'structure rallypoint'})"));
    EXPECT_TRUE(Bool("return Offered({}, {'structure rallypoint', 'structure rallypoint'})"));
    // With any other unit the button stays as FAF has it.
    EXPECT_FALSE(Bool("return Offered({}, {'a tank', 'structure rallypoint'})"));
    EXPECT_FALSE(Bool("return Offered({}, {'structure rallypoint', 'a power generator'})"));
    EXPECT_FALSE(Bool("return Offered({}, {'a power generator'})"));
    EXPECT_FALSE(Bool("return Offered({}, {})"));
    // FAF's panel also gets no selection at all, and a selection without orders.
    EXPECT_FALSE(Bool("return Offered({}, nil)"));
    EXPECT_FALSE(Bool("return Offered(nil, {'structure rallypoint'})"));
    // A unit destroyed while the panel is made anew is left out, as FAF's own orders leave it out.
    EXPECT_TRUE(Bool("return Offered({}, {'structure rallypoint', 'destroyed'})"));
    EXPECT_FALSE(Bool("return Offered({}, {'destroyed'})"));
  }

  /**
   * FAF's order panel and build menu as we ship them, over controls that only count which of them live.
   */
  class LuaShippedPanels : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * Every text we ship in place of FAF's file `path`, one for each version of it.
     */
    static std::vector<std::string> Shipped(
      const std::string& path
    )
    {
      const std::string folder = std::string(SCFA_HOOK_LUA_DIR) + "/../../fa-lua/";
      std::ifstream manifest(folder + "manifest.txt");
      std::vector<std::string> texts;
      for (std::string line; std::getline(manifest, line);) {
        std::istringstream words(line);
        std::string hash;
        std::string game;
        std::string file;
        if (words >> hash >> game >> file && game == path) {
          std::ifstream in(folder + file, std::ios::binary);
          texts.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
      }
      return texts;
    }

    void SetUp() override
    {
      Run(R"(
        -- What a panel asks for and the test doesn't look at: every field and every call gives it again.
        Any = setmetatable({}, {__index = function() return Any end, __call = function() return Any end})
        function table.empty(list) return not list or next(list) == nil end
        function table.copy(from) local to = {} for k, v in from do to[k] = v end return to end
        function table.deepcopy(from)
          if type(from) ~= 'table' then return from end
          local to = {} for k, v in from do to[k] = table.deepcopy(v) end return to
        end
        function EntityCategoryFilterDown(category, units) return {} end
        function IsDestroyed(control) return not control or control.destroyed == true end
        function KillThread() end
        categories = setmetatable({}, {__index = function() return 0 end})

        live = {}
        function Alive() local count = 0 for _ in live do count = count + 1 end return count end
        local Control = {}
        Control.__index = function(self, name)
          if Control[name] ~= nil then return Control[name] end
          return string.sub(name, 1, 1) ~= '_' and string.find(name, '^%u') and Any or nil
        end
        function Control.Destroy(self)
          if self.destroyed then error('destroyed twice') end
          self.destroyed = true
          live[self] = nil
          if rawget(self, 'OnDestroy') then self:OnDestroy() end
        end
        function Control.Disable(self) self._isDisabled = true end
        function Control.Enable(self) self._isDisabled = false end
        function Control.IsDisabled(self) return self._isDisabled end
        function Control.SetCheck(self, on) self._checkState = on and 'checked' or 'unchecked' end
        function New(parent)
          local control = setmetatable({parent = parent, _checkState = 'unchecked'}, Control)
          live[control] = true
          return control
        end
        Checkbox = New
        Group = New
      )");
    }
  };

  TEST_F(
    LuaShippedPanels,
    ASelectionChangeLeavesNoOrderButtonBehind
  )
  {
    // FAF's grid, seven wide; `made` counts the buttons made.
    Run(R"(
      local items = {}
      Grid = {
        GetDimensions = function() return 7, 2 end,
        GetItem = function(self, col, row) return items[row * 7 + col] end,
        SetItem = function(self, item, col, row) items[row * 7 + col] = item end,
        RemoveItem = function(self, col, row) items[row * 7 + col] = nil end,
        DestroyItem = function(self, col, row)
          if items[row * 7 + col] then items[row * 7 + col]:Destroy() end
          items[row * 7 + col] = nil
        end,
        DestroyAllItems = function(self)
          for at, item in items do item:Destroy() end
          items = {}
        end,
        EndBatch = function() end,
        DeleteAndDestroyAll = function(self) self:DestroyAllItems() end,
      }
      function Held() local count = 0 for _ in items do count = count + 1 end return count end
      made = 0
      local modules = {
        ['/lua/maui/checkbox.lua'] = {Checkbox = function(parent) made = made + 1 return New(parent) end},
        ['/lua/ui/controls.lua'] = {Get = function() return {orderButtonGrid = Grid, bg = setmetatable({}, getmetatable(Any))} end},
        ['/lua/user/prefs.lua'] = {GetFromCurrentProfile = function() return {show_hotkeylabels = false} end},
      }
      function import(name) return modules[name] or Any end
    )");
    const std::vector<std::string> panels = Shipped("/lua/ui/game/orders.lua");
    ASSERT_FALSE(panels.empty());
    // What the mods of players do to the panel, appended to FAF's file as the game appends a mod's hook.
    const std::pair<const char*, const char*> mods[] = {
      {"no mod", ""},
      // The mod of #1394: its function passes on FAF's own arguments alone.
      {"a mod wraps the common orders",
       "local old = CreateCommonOrders function CreateCommonOrders(orders, init) old(orders, init) end"},
      {"a mod makes its own common orders", R"(
        function CreateCommonOrders(orders)
          for key in commonOrders do AddOrder(standardOrdersTable[key], standardOrdersTable[key].preferredSlot, true) end
        end)"},
      {"a mod's common order shares a slot", R"(
        commonOrders.Mine = true
        defaultOrdersTable.Mine = {helpText = 'mine', bitmapId = 'mine', preferredSlot = 2, behavior = function() end})"},
      {"a mod's order raises an error", R"(
        local old, turn = CreateCommonOrders, 0
        function CreateCommonOrders(orders, init)
          turn = turn + 1
          if math.mod(turn, 2) == 0 then error('a mod') end
          old(orders, init)
        end)"},
    };
    for (const std::string& panel : panels) {
      for (const auto& [name, hook] : mods) {
        SCOPED_TRACE(name);
        Run("Grid:DestroyAllItems() live = {} made = 0");
        Run(panel + "\n" + hook + R"(
          -- Every order's first state asks the units; the buttons are what this looks at.
          for _, order in defaultOrdersTable do order.initialStateFunc = nil end
        )");
        Run(R"(
          failed, message = 0, 'none'
          local unit = setmetatable({}, {__index = function() return Any end})
          for turn = 1, 41 do
            local ok, err = pcall(SetAvailableOrders, {'RULEUCC_Move', 'RULEUCC_Stop'}, {}, {unit})
            if not ok then failed, message = failed + 1, tostring(err) end
          end
        )");
        const bool raises = std::string(name) == "a mod's order raises an error";
        EXPECT_EQ(Num("return failed"), raises ? 20 : 0) << Str("return message");
        EXPECT_EQ(Num("return Held()"), 7) << "the panel's own buttons";
        EXPECT_EQ(Num("return Alive()"), 7) << "buttons alive after 41 selection changes";
        if (hook[0] == '\0') {
          EXPECT_EQ(Num("return made"), 7) << "the buttons are kept from one selection to the next";
        }
        // Another skin or layout makes every button anew, also right after a mod's error.
        Run("pcall(SetAvailableOrders, {}, {}, {}) made = 0 SetLayout('left')");
        EXPECT_EQ(Num("return Held()"), 7) << "the panel's own buttons in the new layout";
        EXPECT_EQ(Num("return made >= 7 and 1 or 0"), 1) << "no button of the old layout is used again";
        Run("pcall(SetAvailableOrders, {}, {}, {}) pcall(SetAvailableOrders, {}, {}, {})");
        EXPECT_EQ(Num("return Alive()"), 7) << "after the new layout";
      }
    }
  }

  TEST_F(
    LuaShippedPanels,
    ATabOfTheBuildMenuGoesWhole
  )
  {
    const std::vector<std::string> menus = Shipped("/lua/ui/game/construction.lua");
    ASSERT_FALSE(menus.empty());
    for (const std::string& menu : menus) {
      const std::size_t from = menu.find("local nextTabSerial");
      const std::size_t to = menu.find("function CreateUI()", from);
      ASSERT_NE(from, std::string::npos);
      ASSERT_NE(to, std::string::npos);
      Run(menu.substr(from, to - from));
      Run("live = {} local tab = CreateTab(New(), 't1') tabs = Alive() tab:Destroy()");
      EXPECT_EQ(Num("return tabs"), 3) << "the panel, the tab and what covers the tab while it is off";
      EXPECT_EQ(Num("return Alive()"), 1) << "the panel alone";
      Run("local tab = CreateTab(New(), 't1') tab.disabledGroup:Destroy() tab:Destroy()");
    }
  }
} // namespace
