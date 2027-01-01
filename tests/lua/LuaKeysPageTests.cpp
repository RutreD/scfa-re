// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The key bindings page (data/scfa/modules/lua/ui/launcher/keyspage.lua): the keys that its rows show, and the dialog
// that asks for a key, also on a touch screen, which has no keyboard.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaKeysPage : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"LUA(
        function LOG() end
        function SessionIsActive() return false end
        local function Noop() end
        -- Stands for any control or module the test does not look at: each field and each call gives another.
        function Any()
          return setmetatable({}, {
            __index = function(self, key) local value = Any() rawset(self, key, value) return value end,
            __call = function() return Any() end,
          })
        end
        codes = {}
        for code = 48, 90 do codes[code] = string.char(code) end
        for i = 1, 12 do codes[111 + i] = 'F' .. i end
        codes[9], codes[27], codes[32] = 'Tab', 'Esc', 'Space'
        bound, choices = {}, {}
        local nodes = { key = {}, clash = { SetText = function(self, text) clash = text end },
          assign = { SetEnabled = function(self, on) ready = on end } }
        local theme = Any()
        theme.Low = function() return true end
        theme.Touch = function() return touch end
        theme.SetText = function(control, text) if control == nodes.key then shown = text end end
        theme.Choice = function(parent, label, width, onPick)
          local choice = { selected = false, Paint = Noop, width = width }
          choice.Pick = function() onPick(choice) end
          choices[label] = choice
          return choice
        end
        modules = {
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang,
          ['/scfa/modules/lua/ui/launcher/theme.lua'] = theme,
          ['/lua/maui/group.lua'] = { Group = function() newest = Any() return newest end },
          ['/lua/ui/dialogs/keybindings.lua'] = { FormatKeyName = function(key) return key end },
          ['/lua/keymap/keynames.lua'] = { keyNames = { ['10'] = 'Shift', ['11'] = 'Ctrl', ['12'] = 'Alt' } },
          ['/lua/keymap/keymapper.lua'] = {
            GetKeyCodeLookup = function() return codes end,
            GetKeyMappingDetails = function() return { M = { id = 'move', name = 'Move' } } end,
            GetShiftAction = Noop, SaveUserKeyMap = Noop,
            GetKeyActions = function() return { land = { category = 'none' }, move = { category = 'none' },
              stop = { category = 'none' } } end,
            GetActionName = function(action) return action end,
            GetDefaultKeyMapName = function() return 'defaultKeyMap.lua' end,
            GetKeysByAction = function() return { land = { 'F1', 'Alt-1' }, move = { 'M' } } end,
            SetUserKeyMapping = function(key, old, action) bound[key] = action end,
          },
          ['/scfa/modules/lua/ui/core/ui.lua'] = { Dialog = function(root, spec)
            asked, choices, closed = spec, {}, false
            for _, child in spec.children do
              if child[1] == 'custom' then child.make({}) end
            end
            local dialog = { nodes = nodes, Close = function() closed = true end }
            return {}, dialog
          end },
        }
        function import(path) modules[path] = modules[path] or Any() return modules[path] end
      )LUA");
      LoadModule("Page", std::string(SCFA_LAUNCHER_LUA_DIR) + "/keyspage.lua");
      Run(R"LUA(
        local options = Any()
        Page.Build({ root = {} }, {}, options)
        page = options.keysView
        options.search.edit.GetText = function() return filter or '' end
        modules['/lua/keymap/keycategories.lua'] = { keyCategoryOrder = { 'none' }, keyCategories = { none = 'None' } }
        function LOC(text) return text end
        ReadRows = page.Refresh
        page.Refresh = function() end
        function Ask(onTouch)
          touch, shown, clash, ready = onTouch, nil, nil, nil
          page:AskKey({ name = 'Attack', action = 'attack', keyText = 'A', binding = 'A' })
        end
        function Tap(label)
          for _, child in asked.children do
            if child[1] == 'button' and child.label == label then return child.onClick() end
          end
          error('no button ' .. label)
        end
      )LUA");
    }
  };

  TEST_F(
    LuaKeysPage,
    ATouchScreenHasKeysToTapForAKeyWithItsModifiers
  )
  {
    Run("Ask(true)");
    EXPECT_FALSE(Bool("return ready"));
    // A modifier alone is no key yet.
    Run("choices.Ctrl.Pick()");
    EXPECT_TRUE(Bool("return shown == nil and choices.Ctrl.selected"));
    Run("Tap('Q')");
    EXPECT_EQ(Str("return shown"), "Ctrl-Q");
    EXPECT_TRUE(Bool("return ready"));
    // Lit or put out afterwards it counts for the key that is there.
    Run("choices.Shift.Pick() choices.Alt.Pick()");
    EXPECT_EQ(Str("return shown"), "Ctrl-Alt-Shift-Q");
    Run("choices.Ctrl.Pick() choices.Alt.Pick() choices.Shift.Pick()");
    EXPECT_EQ(Str("return shown"), "Q");
    EXPECT_EQ(Str("return clash"), "");
    // A keyboard on the phone goes on working, and the modifiers count for its key too.
    Run("newest:HandleEvent({ Type = 'KeyDown', RawKeyCode = 77, Modifiers = {} })");
    EXPECT_EQ(Str("return shown"), "M");
    EXPECT_TRUE(Bool("return string.find(clash, 'Move', 1, true) ~= nil"));
    Run("choices.Alt.Pick() Tap('Use this key')");
    EXPECT_TRUE(Bool("return closed and bound['Alt-M'] == 'attack'"));
  }

  TEST_F(
    LuaKeysPage,
    TheKeysToTapStandApartInsideTheDialog
  )
  {
    Run(R"LUA(
      Ask(true)
      keys = {}
      for _, child in asked.children do
        if child[1] == 'button' and child.at.top then table.insert(keys, child) end
      end
    )LUA");
    EXPECT_EQ(Num("return table.getn(keys)"), 50.0); // digits, letters, Tab, Space and F1 to F12
    Run(R"LUA(
      for i, key in keys do
        local left, top = key.at.left, key.at.top
        -- above the row of the modifiers and the two buttons, with the margins of the dialog
        assert(left >= 26 and left + key.width <= asked.width - 25.99, key.label .. ' leaves the dialog')
        assert(top >= 90 and top + key.height <= asked.height - 60, key.label .. ' covers the buttons')
        for j = 1, i - 1 do
          local other = keys[j]
          assert(top >= other.at.top + other.height or other.at.top >= top + key.height or
            left >= other.at.left + other.width or other.at.left >= left + key.width,
            key.label .. ' covers ' .. other.label)
        end
      end
    )LUA");
  }

  TEST_F(
    LuaKeysPage,
    AKeyboardNeedsNoKeysToTap
  )
  {
    Run(
      "Ask(false) count = 0 for _, child in asked.children do if child[1] == 'button' then count = count + 1 end end"
    );
    EXPECT_EQ(Num("return count"), 2.0);
    EXPECT_TRUE(Bool("return next(choices) == nil"));
    Run("newest:HandleEvent({ Type = 'KeyDown', RawKeyCode = 81, Modifiers = { Ctrl = true } })");
    EXPECT_EQ(Str("return shown"), "Ctrl-Q");
  }

  /**
   * A row says the key that is set, and after it the one that works beside it.
   */
  TEST_F(
    LuaKeysPage,
    ARowShowsTheKeyThatIsSetFirst
  )
  {
    Run("ReadRows(page) rows = {} for _, row in page.rows do rows[row.action] = row end");
    EXPECT_EQ(Str("return rows.land.keyText"), "F1, Alt-1");
    EXPECT_EQ(Str("return rows.land.binding"), "F1");
    EXPECT_EQ(Str("return rows.move.keyText"), "M");
    EXPECT_TRUE(Bool("return rows.stop.keyText == '' and rows.stop.binding == nil"));
    // The search finds it by either key.
    for (const char* const key : {"f1", "alt-1"}) {
      Run("filter = '" + std::string(key) + "' ReadRows(page)");
      EXPECT_TRUE(Bool("return table.getn(page.rows) == 1 and page.rows[1].action == 'land'")) << key;
    }
    // The dialog starts from the key that it replaces.
    Run(R"LUA(
      touch = false
      page:AskKey(rows.land)
      for _, child in asked.children do if child.id == 'key' then start = child.text end end
    )LUA");
    EXPECT_EQ(Str("return start"), "F1");
  }
} // namespace
