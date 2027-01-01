// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The updated look outside a match: FAF's confirmation dialog is glass in the menus and in a lobby too
// (data/scfa/lua/ui/uiutil.lua, ui/game/quickglass.lua), and the window that fills the screen (ui/remaster/vector.lua
// `holo_full`) has no side brackets, which only a window with free space around it has room for.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  [[nodiscard]] std::string LuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  class LuaGlassDialog : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run(R"(
        function WARN(text) table.insert(warned, text) end
        function DiskGetFileInfo() return false end
        function ScfaUi_Svg() end
        function SessionIsActive() return inGame end
        function IsDestroyed(control) return control.destroyed == true end
        function LOC(text) return text end
        warned, dressed, inGame, lookOn = {}, {}, false, true
        modules = {
          ['/scfa/modules/lua/ui/remaster/remaster.lua'] = { Enabled = function() return lookOn end },
          ['/scfa/modules/lua/ui/game/quickglass.lua'] = { Dress = function(popup, frames, labels)
            table.insert(dressed, { popup = popup, frames = table.getn(frames), labels = labels })
          end },
        }
        function import(path) return modules[path] or {} end
      )");
    }

    void LoadHook()
    {
      // FAF's uiutil.lua, cut to what the hook wraps: its dialog makes one frame.
      Run(R"(
        function SetCurrentSkin() end
        function SetCurrentLayout() end
        function UIFile(name) return name end
        function CreateNinePatchStd() return {} end
        function QuickDialog(parent, text) CreateNinePatchStd() return { text = text } end
      )");
      Run(LuaFile(std::string(SCFA_HOOK_LUA_DIR) + "/ui/uiutil.lua"));
    }

    void LoadVector()
    {
      Run(R"(
        modules['/scfa/modules/lua/ui/remaster/glasslevel.lua'] = {
          OfFrame = function() return 50 end,
          Scaled = function(alpha) return alpha end,
          Under = function(alpha) return alpha end,
        }
        function ScfaUi_ShapesActive() return true end
        -- How many light lines a frame has beside its panels.
        function Lines(name)
          local n = 0
          for _, layer in ShapesOf(name, 'uef', 1500, 800) do
            if layer.kind == 'line' then n = n + 1 end
          end
          return n
        end
      )");
      Run(LuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../remaster/vector.lua"));
    }
  };

  TEST_F(
    LuaGlassDialog,
    ALobbysQuestionIsGlassWithTheLookOn
  )
  {
    LoadHook();
    // No session runs in a lobby or in the menus.
    EXPECT_EQ(Str("return QuickDialog({}, 'Exit game lobby?', 'Yes', nil, 'No').text"), "Exit game lobby?");
    EXPECT_EQ(Num("return table.getn(dressed)"), 1.0);
    EXPECT_EQ(Num("return dressed[1].frames"), 1.0);
    EXPECT_EQ(Str("return dressed[1].labels[1] .. dressed[1].labels[2]"), "YesNo");
    Run("inGame = true QuickDialog({}, 'Quit?', 'Yes')");
    EXPECT_EQ(Num("return table.getn(dressed)"), 2.0);
    EXPECT_EQ(Num("return table.getn(warned)"), 0.0);
  }

  TEST_F(
    LuaGlassDialog,
    FafsDialogStaysWithTheLookOff
  )
  {
    LoadHook();
    Run("lookOn = false");
    EXPECT_EQ(Str("return QuickDialog({}, 'Exit game lobby?', 'Yes').text"), "Exit game lobby?");
    EXPECT_EQ(Num("return table.getn(dressed)"), 0.0);
  }

  TEST_F(
    LuaGlassDialog,
    AGlassButtonFollowsItsLabelAndPressesFafsButton
  )
  {
    Run(R"(
      local function Edge(value)
        return setmetatable({ Set = function() end }, { __call = function() return value end })
      end
      function Control(width, height)
        local control = { Left = Edge(0), Top = Edge(0), Width = Edge(width), Height = Edge(height), Depth = Edge(10) }
        function control:DisableHitTest() end
        function control:Hide() self.hidden = true end
        return control
      end
      local text = function() return '' end
      modules['/lua/maui/group.lua'] = { Group = function() return Control(428, 120) end }
      modules['/lua/ui/uiutil.lua'] = {}
      modules['/scfa/modules/lua/ui/remaster/frame.lua'] = { Faction = function(skin) return skin end }
      modules['/scfa/modules/lua/ui/remaster/vector.lua'] = { Parts = {} }
      glass = {}
      modules['/scfa/modules/lua/ui/remaster/glass.lua'] = { Px = function() return 1 end, Canvas = function()
        return { T = {}, Open = text, Glass = text, Picture = text,
          Button = function(list, x, y, w, h, label, size, onClick)
            local shown = { text = label, press = onClick, SetText = function(self, new) self.text = new end }
            table.insert(glass, shown)
            return shown
          end }
      end }
    )");
    Run(LuaFile(std::string(SCFA_GAME_UI_LUA_DIR) + "/quickglass.lua"));
    Run(R"(
      content = Control(428, 120)
      content._button1, content._button2, content._button3 = Control(100, 40), Control(100, 40), false
      content._button1.label = { SetText = function(self, new) self.text = new end }
      content._button1.OnClick = function() pressed = true end
      frame = Control(428, 120)
      Dress({ content = content }, { frame }, { 'Ok [15]', 'Cancel' })
    )");
    EXPECT_TRUE(Bool("return frame.hidden and content._button1.hidden and content._button2.hidden"));
    EXPECT_EQ(Str("return glass[1].text .. ', ' .. glass[2].text"), "Ok [15], Cancel");
    // The question about display settings counts down on its button.
    Run("content._button1.label:SetText('Ok [14]')");
    EXPECT_EQ(Str("return content._button1.label.text .. ', ' .. glass[1].text"), "Ok [14], Ok [14]");
    Run("glass[1].destroyed = true content._button1.label:SetText('Ok [13]')");
    EXPECT_EQ(Str("return glass[1].text"), "Ok [14]");
    Run("glass[1].press()");
    EXPECT_TRUE(Bool("return pressed"));
  }

  TEST_F(
    LuaGlassDialog,
    AWindowThatFillsTheScreenHasNoBrackets
  )
  {
    LoadVector();
    EXPECT_TRUE(Bool("return Has('holo_full') and HasShapes('holo_full') and ShapesFollowWidth('holo_full')"));
    EXPECT_EQ(Num("return Lines('holo')"), 2.0);
    EXPECT_EQ(Num("return Lines('holo_full')"), 0.0);
    // Otherwise the same window: its panels and the glass the world is blurred behind.
    EXPECT_EQ(
      Num(
        "return table.getn(ShapesOf('holo', 'uef', 1500, 800)) - "
        "table.getn(ShapesOf('holo_full', 'uef', 1500, 800))"
      ),
      2.0
    );
    EXPECT_EQ(Num("return table.getn(GlassOf('holo', 1500, 800)) - table.getn(GlassOf('holo_full', 1500, 800))"), 0.0);
    // The launcher's window is the open one: the coat that a match's windows have over their glass isn't in it.
    EXPECT_TRUE(Bool("return Has('holo_open') and HasShapes('holo_open') and Lines('holo_open') == 0"));
    EXPECT_EQ(
      Num(
        "return table.getn(ShapesOf('holo_full', 'uef', 1500, 800)) - "
        "table.getn(ShapesOf('holo_open', 'uef', 1500, 800))"
      ),
      1.0
    );
    EXPECT_EQ(
      Num("return table.getn(GlassOf('holo_open', 1500, 800)) - table.getn(GlassOf('holo_full', 1500, 800))"), 0.0
    );
  }
} // namespace
