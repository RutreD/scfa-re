// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The interface's drawn signs (data/scfa/modules/lua/ui/remaster/signs.lua) the reconnect screen's words and light
// (data/scfa/modules/lua/ui/game/rejoinglass.lua), and the panel over a game that ends slowly (leaving.lua).

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/ui/UiVecSvg.h"

namespace
{
  class LuaSigns : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run("function ScfaUi_Svg(w, h, layers) drawn = layers[1] return 'svg' .. w .. 'x' .. h end");
      LoadModule("Signs", SCFA_LAUNCHER_LUA_DIR "/../remaster/signs.lua");
    }
  };

  /**
   * Every drawing is one the engine's vector format holds: the GPU draws it, no picture is made of it.
   */
  TEST_F(
    LuaSigns,
    TheEngineDrawsEverySignAsAVector
  )
  {
    for (const char* const call : {
           "Signs.Faction('uef', '40a0ff', 20)",
           "Signs.Faction('aeon', '40a0ff', 20)",
           "Signs.Faction('cybran', '40a0ff', 20)",
           "Signs.Faction('seraphim', '40a0ff', 20)",
           "Signs.Badge('uef', 24)",
           "Signs.Badge('aeon', 24)",
           "Signs.Badge('cybran', 24)",
           "Signs.Badge('seraphim', 24)",
           "Signs.Symbol('clock', 'eef4f5', 40)",
           "Signs.Symbol('area', 'ffe14a', 40)",
           "Signs.Symbol('unknown', 'cfe0e4', 40)",
           "Signs.Symbol('groups', '72ebff', 72)",
           "Signs.Symbol('groupsHidden', 'b4c6cf', 72)",
         }) {
      ASSERT_FALSE(Str(std::string("return ") + call).empty()) << call;
      const double target[4] = {0.0, 0.0, 42.0, 42.0};
      const auto compiled = moho::UiVecCompileSvg(Str("return drawn"), call, moho::kUiVecTolerance, target);
      ASSERT_TRUE(compiled.has_value()) << call;
      EXPECT_FALSE(compiled->layers.empty()) << call;
      EXPECT_FALSE(Bool("return string.find(drawn, '<image') ~= nil")) << call;
    }
  }

  /**
   * A small sign of the game is drawn wherever it is shown, in every skin's folder, inside its texture's edges.
   */
  TEST_F(
    LuaSigns,
    TheGamesSmallSignsAreDrawn
  )
  {
    Run("T = { core = 'f2fdff', glow = '8ed3de', dim = '6a98a2', tint = '0a161b', soft = '8fb4bc' }");
    struct Sign
    {
      const char* texture;
      int width;
      int height;
    };
    for (const Sign& sign : {
           Sign{"/textures/ui/common/game/unit-over/icon-clock_large_bmp.dds", 40, 40},
           Sign{"/textures/ui/common/game/target-area/target-area_bmp.dds", 64, 64},
           Sign{"/textures/ui/common/dialogs/objective-unit/help-lg-graphics_bmp.dds", 92, 92},
           Sign{"/textures/ui/uef/game/orders-panel/no-parking_bmp.dds", 56, 56},
           Sign{"/textures/ui/Cybran/game/temp_textures/checkmark.dds", 16, 16},
           Sign{"/textures/ui/aeon/game/construction-tab_btn/units-select_icon_bmp.dds", 56, 32},
           Sign{"/textures/ui/common/game/orders/glow-02_bmp.dds", 48, 48},
           Sign{"/scfa/textures/ui/griff-key.dds", 112, 112},
         }) {
      const std::string body = Str(std::string("return Signs.Drawing('") + sign.texture + "', T)");
      const std::string size =
        "width=\"" + std::to_string(sign.width) + "\" height=\"" + std::to_string(sign.height) + "\"";
      const std::string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" " + size + " viewBox=\"0 0 " +
        std::to_string(sign.width) + " " + std::to_string(sign.height) + "\">" + body + "</svg>";
      const double target[4] = {0.0, 0.0, static_cast<double>(sign.width), static_cast<double>(sign.height)};
      const auto compiled = moho::UiVecCompileSvg(svg, sign.texture, moho::kUiVecTolerance, target);
      ASSERT_TRUE(compiled.has_value()) << sign.texture;
      EXPECT_FALSE(compiled->layers.empty()) << sign.texture;
      EXPECT_EQ(body.find("<image"), std::string::npos) << sign.texture;
    }
    EXPECT_TRUE(Bool("return Signs.Drawing('/textures/ui/common/icons/units/uel0001_icon.dds', T) == nil"));
    EXPECT_TRUE(Bool("return Signs.Drawing('/mods/x/game/orders/glow-02_bmp.dds', T) == nil"));
  }

  TEST_F(
    LuaSigns,
    AModsFactionHasNoDrawnSign
  )
  {
    EXPECT_FALSE(Bool("return Signs.Has('nomads')"));
    EXPECT_TRUE(Bool("return Signs.Faction('nomads', 'ffffff', 20) == nil and Signs.Badge('nomads', 20) == nil"));
    EXPECT_EQ(Str("return Signs.Faction('uef', 'ffffff', 20)"), "svg22x22"); // a pixel more on each side
  }

  TEST_F(
    LuaSigns,
    TheReconnectScreenSaysTheShareOnlyWithAMeasure
  )
  {
    Run(R"(
      function LOC(text) return (string.gsub(text, '^<LOC [^>]*>', '')) end
      function import() return {} end
    )");
    LoadModule("Rejoin", SCFA_GAME_UI_LUA_DIR "/rejoinglass.lua");
    EXPECT_EQ(
      Str("local _, words = Rejoin.Words('transfer', 0.426) return words"), "Step 1 of 2: receiving the game, 42%"
    );
    EXPECT_EQ(Str("local _, words = Rejoin.Words('catchingUp', -1) return words"), "Catching up");
    EXPECT_TRUE(Bool("local from, long = Rejoin.Light(0.25, 9) return from == 0 and long == 0.25"));
    EXPECT_TRUE(Bool("local from, long = Rejoin.Light(1.2, 9) return from == 0 and long == 1"));
    // Without one a short piece runs along the bar and never past its ends.
    EXPECT_TRUE(Bool(
      "for t = 0, 20, 0.25 do local from, long = Rejoin.Light(-1, t) "
      "if from < 0 or from + long > 1.0001 or long > 0.2 then return false end end return true"
    ));
  }

  /**
   * The game's own screen shows where the engine has no drawings, and for the rest of a rejoin when the new one fails.
   */
  TEST_F(
    LuaSigns,
    TheReconnectScreenFallsBackToTheGamesOwn
  )
  {
    Run(R"(
      calls, warned, drawings, ScfaUi_Svg = '', 0, ScfaUi_Svg, nil
      function WARN() warned = warned + 1 end
      function import(name)
        return { Current = function() return nil end }
      end
      function Old(stage, progress) calls = calls .. stage .. progress .. ' ' end
    )");
    LoadModule("Rejoin", SCFA_GAME_UI_LUA_DIR "/rejoinglass.lua");
    Run("Rejoin.Show('connecting', -1, Old)");
    EXPECT_EQ(Str("return calls .. warned"), "connecting-1 0");
    // Nothing here can build the panel, so the new screen fails at its first stage; the old one says that stage too.
    Run(
      "ScfaUi_Svg = drawings calls = '' Rejoin.Show('transfer', 1, Old) Rejoin.Show('catchingUp', 0, Old) "
      "Rejoin.Show('', "
      "-1, Old)"
    );
    EXPECT_EQ(Str("return calls .. warned"), "transfer1 catchingUp0 -1 1");
  }

  /**
   * The panel over a game that ends slowly stands in the middle of the screen, in the new look and in the game's own,
   * says after ten seconds that the program can be closed, and goes when the simulation has stopped.
   */
  TEST_F(
    LuaSigns,
    TheLeavingPanelStandsInTheScreensMiddle
  )
  {
    Run(R"(
      drawings = ScfaUi_Svg
      LOG, WARN = function() end, function() warned = true end
      function GetCursor() return { Show = function() end } end
      function IsDestroyed(control) return control.gone == true end
      function ExitApplication() closed = true end
      function AddInputCapture(control) captured = control end
      local function Control(width)
        return { Width = width, Depth = { Set = function() end }, SetSolidColor = function() end,
                 AcquireKeyboardFocus = function() focus = true end, AbandonKeyboardFocus = function() focus = false end,
                 SetText = function(self, text) self.text = text; said = text end,
                 Destroy = function(self) self.gone = true; live = live - 1 end }
      end
      local frame = Control(1920)
      frame.GetTopmostDepth = function() return 10 end
      function GetFrame() return frame end
      live, middles, buttons = 0, {}, 0
      local modules = {
        ['/lua/maui/bitmap.lua'] = { Bitmap = function() live = live + 1 return Control(1) end },
        ['/lua/maui/group.lua'] = { Group = function() return Control(0) end },
        ['/lua/maui/layouthelpers.lua'] = {
          FillParent = function() end, SetDimensions = function() end,
          AtCenterIn = function(_, parent) table.insert(middles, parent.Width / 2) end },
        ['/lua/ui/uiutil.lua'] = {
          CreateText = function() return Control(200) end,
          CreateButtonStd = function() buttons = buttons + 1 button = Control(100) return button end },
        ['/scfa/modules/lua/ui/launcher/lang.lua'] = { T = function(text) return text end },
        ['/scfa/modules/lua/ui/remaster/frame.lua'] = { Faction = function() end, Attach = function() end },
        ['/scfa/modules/lua/ui/remaster/glass.lua'] = {
          Argb = function() end,
          Canvas = function()
            return { T = {}, Text = function() return Control(200) end,
                     Button = function(_, _, _, _, _, _, _, click)
                       buttons = buttons + 1
                       button = { OnClick = click }
                     end }
          end },
      }
      function import(name) return modules[name] end
    )");
    for (const char* const look : {"drawings", "nil"}) {
      Run(std::string("ScfaUi_Svg, middles, buttons, closed = ") + look + ", {}, 0, false");
      LoadModule("Leaving", SCFA_GAME_UI_LUA_DIR "/leaving.lua");
      Run("Leaving.Update(1) Leaving.Update(9.9)");
      EXPECT_TRUE(Bool("return focus and captured and live == 1 and buttons == 0 and warned == nil")) << look;
      Run("Leaving.Update(10) Leaving.Update(11)");
      EXPECT_EQ(Num("return buttons"), 1.0) << look;
      EXPECT_NE(Str("return said").find("After two minutes"), std::string::npos) << look;
      EXPECT_TRUE(Bool("for _, x in middles do if x ~= 960 then return false end end return middles[1] ~= nil"))
        << look;
      Run("button.OnClick()");
      EXPECT_TRUE(Bool("return closed")) << look;
      Run("Leaving.Update(-1)");
      EXPECT_TRUE(Bool("return live == 0 and not focus")) << look;
    }
  }
} // namespace
