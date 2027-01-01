// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Controls that a loop makes, clicked after the loop: each must act on its own entry. In the game's Lua every pass of
// a loop shares the loop's own variables, which are nil once it has ended.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLateClick : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        function LOG() end
        function LOC(text) return text end
        function Noop() end
        function Sound(what) return what end
        function PlaySound(sound) played = sound.Cue end
        function GetFrame() return {} end
        function DiskGetFileInfo() return false end
        local function Edge() return setmetatable({ Set = Noop }, { __call = function() return 100 end }) end
        function Control()
          return setmetatable({ Left = Edge(), Top = Edge(), Right = Edge(), Bottom = Edge(), Width = Edge(),
                                Height = Edge(), Depth = Edge() }, { __index = function() return Noop end })
        end
        local any = setmetatable({}, { __index = function() return Control end })
        modules = {}
        function import(path) return modules[path] or any end
      )");
    }
  };

  TEST_F(
    LuaLateClick,
    ASectionButtonOfThePatchNotesShowsItsSection
  )
  {
    Run(R"(
      buttons = {}
      modules['/scfa/modules/lua/ui/launcher/lang.lua'] = {
        T = function(text) return text end, Mark = function(text) return text end }
      modules['/scfa/modules/lua/ui/launcher/theme.lua'] = setmetatable({
        Colors = {}, Scale = function(n) return n end, Low = function() return true end, SetVisible = Noop,
        Button = function(parent, label, onClick)
          local button = Control()
          buttons[label] = onClick
          return button
        end }, { __index = function() return Control end })
      modules['/scfa/modules/lua/ui/launcher/widgets.lua'] = { VirtualList = Control, TextView = function()
        local text = Control()
        text.ShowBlock = function(self, block) shown = block and block.text or 'nothing' end
        return text
      end }
    )");
    LoadModule("changelog", std::string(SCFA_LAUNCHER_LUA_DIR) + "/changelog.lua");
    Run(R"(
      local view = changelog.Build({}, Control())
      view:Sections({
        { style = 'h1', text = 'Game version 3841', section = true },
        { style = 'h2', text = 'Balance', section = true }, { style = 'bullet', text = 'a change' },
        { style = 'h2', text = 'Bug fixes', section = true }, { style = 'h2', text = 'AI', section = true },
      })
      for _, name in { 'Balance', 'Bug fixes', 'AI' } do
        buttons[name]()
        assert(shown == name, name .. ' shows ' .. tostring(shown))
      end
    )");
  }

  TEST_F(
    LuaLateClick,
    ASideCardOfAMissionSoundsUnderTheMouse
  )
  {
    Run(R"(
      areas = {}
      local canvas = { Picture = Control, Text = Control, Sign = Control, Button = Control,
        Area = function(list, x, y, w, h, depth, onEvent)
          local area = Control()
          table.insert(areas, onEvent)
          return area
        end }
      modules['/lua/factions.lua'] = { FactionIndexMap = { uef = 1, aeon = 2 } }
      modules['/scfa/modules/lua/ui/remaster/glass.lua'] = { Argb = function(color) return color end }
      modules['/scfa/modules/lua/ui/remaster/vector.lua'] = {
        Parts = {}, Palette = function() return { glow = '', text = '', dim = '' } end }
      modules['/scfa/modules/lua/ui/game/glasswin.lua'] = { Open = function()
        return { root = Control(), canvas = canvas, fixed = {}, Later = function(fill) fill() end }
      end }
    )");
    LoadModule("factionglass", std::string(SCFA_GAME_UI_LUA_DIR) + "/factionglass.lua");
    Run(R"(
      factionglass.Open({ { key = 'uef', name = 'UEF', sound = 'uef_over' },
                          { key = 'aeon', name = 'Aeon', sound = 'aeon_over' } }, Noop)
      areas[1]({ Type = 'MouseEnter' })
      assert(played == 'uef_over', tostring(played))
      areas[2]({ Type = 'MouseEnter' })
      assert(played == 'aeon_over', tostring(played))
    )");
  }
} // namespace
