// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the updated look draws in place of the game's own pictures (data/scfa/modules/lua/ui/remaster/chrome.lua).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "LuaTestSupport.h"
#include "moho/ui/UiVecSvg.h"

namespace
{
  class LuaChrome : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run(R"(
        on, skin, scale, width, height = true, 'uef', 1, 68, 60
        pixels = 1
        files = {
          ['/scfa/svg/game/resources/energy_btn_over.svg'] = true,
          ['/scfa/svg/game/resources/mass_btn_dis.svg'] = true,
          ['/scfa/svg/game/medium-btn/medium_btn_up.svg'] = true,
        }
        function DiskGetFileInfo(path) return files[path] end
        function GetTextureDimensions(path) return width, height end
        function ScfaUi_Svg(w, h, layers, lw, lh)
          drawn = { w = w, h = h, layer = layers[1], lw = lw, lh = lh }
          return 'drawn'
        end
        frame = { Faction = function(name)
          return (name == 'cybran' or name == 'aeon' or name == 'seraphim') and name or 'uef'
        end }
        art = { IsPing = function() return false end, Drawing = function() return nil end }
        local modules = {
          ['/scfa/modules/lua/ui/remaster/remaster.lua'] = {
            Enabled = function() return on end, MapPings = function() return true end },
          ['/scfa/modules/lua/ui/remaster/frame.lua'] = frame,
          ['/scfa/modules/lua/ui/remaster/pingart.lua'] = art,
          ['/scfa/modules/lua/ui/remaster/signs.lua'] = art,
          ['/lua/ui/uiutil.lua'] = { GetCurrentSkinName = function() return skin end },
          ['/lua/maui/layouthelpers.lua'] = { GetPixelScaleFactor = function() return scale end },
          ['/scfa/modules/lua/ui/uiscale.lua'] = { PixelsPerUnit = function() return pixels end },
          ['/scfa/modules/lua/ui/remaster/vector.lua'] = { Palette = function() return {} end, Has = function() return true end },
        }
        function import(name) return modules[name] or {} end
      )");
      LoadModule("Chrome", SCFA_LAUNCHER_LUA_DIR "/../remaster/chrome.lua");
    }
  };

  /**
   * One file for all four factions: the skin says whose colours it is drawn in.
   */
  TEST_F(
    LuaChrome,
    AButtonIsDrawnInTheSkinsColours
  )
  {
    Run("width, height, scale = 100, 40, 1.5");
    for (const char* const skin : {"uef", "cybran", "aeon", "seraphim"}) {
      Run(std::string("skin = '") + skin + "'");
      EXPECT_EQ(Str("return Chrome.Swap({}, '/textures/ui/uef/game/medium-btn/medium_btn_up.dds')"), "drawn");
      EXPECT_EQ(Str("return drawn.layer.file"), "/scfa/svg/game/medium-btn/medium_btn_up.svg");
      EXPECT_EQ(Str("return drawn.layer.faction"), skin);
      EXPECT_TRUE(Bool("return drawn.w == 152 and drawn.h == 62 and drawn.lw == 100 and drawn.lh == 40"));
    }
    Run("skin = 'random'");
    EXPECT_EQ(Str("return Chrome.Swap({}, '/textures/ui/random/game/medium-btn/medium_btn_up.dds')"), "drawn");
    EXPECT_EQ(Str("return drawn.layer.faction"), "uef");
  }

  /**
   * The game's mass and energy buttons change size from state to state; the drawn ones keep one.
   */
  TEST_F(
    LuaChrome,
    TheMassAndEnergyButtonsKeepOneSize
  )
  {
    EXPECT_EQ(Str("return Chrome.Swap({}, '/textures/ui/aeon/game/resources/energy_btn_over.dds')"), "drawn");
    EXPECT_TRUE(Bool("return drawn.lw == 56 and drawn.lh == 56 and drawn.w == 58"));
    Run("width, height = 64, 56");
    EXPECT_EQ(Str("return Chrome.Swap({}, '/textures/ui/aeon/game/resources/mass_btn_dis.dds')"), "drawn");
    EXPECT_TRUE(Bool("return drawn.lw == 72 and drawn.lh == 60"));
  }

  /**
   * A sign is drawn once for each size of the interface, whether the engine enlarges it or Lua does.
   */
  TEST_F(
    LuaChrome,
    ASignIsDrawnAgainForAnotherSize
  )
  {
    Run(R"(
      painted = 0
      art.Drawing = function() return '<path/>' end
      import('/scfa/modules/lua/ui/remaster/vector.lua').Paint = function() painted = painted + 1 return 'sign ' .. painted end
      function Sign() return Chrome.Swap({}, '/textures/ui/common/game/signs/one.dds') end
    )");
    EXPECT_EQ(Str("return Sign()"), "sign 1");
    EXPECT_EQ(Str("return Sign()"), "sign 1");
    Run("pixels = 2");
    EXPECT_EQ(Str("return Sign()"), "sign 2");
    Run("pixels, scale = 1, 2"); // the same size on the screen
    EXPECT_EQ(Str("return Sign()"), "sign 2");
  }

  TEST_F(
    LuaChrome,
    OtherPicturesStayTheGames
  )
  {
    EXPECT_TRUE(Bool("return Chrome.Swap({}, '/textures/ui/uef/game/medium-btn/other_btn_up.dds') == nil"));
    EXPECT_TRUE(Bool("return Chrome.Swap({}, '/mods/x/game/medium-btn/medium_btn_up.dds') == nil"));
    Run("on = false");
    EXPECT_TRUE(Bool("return Chrome.Swap({}, '/textures/ui/uef/game/medium-btn/medium_btn_up.dds') == nil"));
  }

  /**
   * The construction panel's small keys: each has a sign, dimmed while the key can't be used.
   */
  TEST_F(
    LuaChrome,
    TheConstructionKeysSignsAreDrawn
  )
  {
    Run(
      "frame.Parts = { N = tostring } local plain = import function import(name) "
      "return name == '/scfa/modules/lua/ui/remaster/vector.lua' and frame or plain(name) end "
      "T = { core = 'f2fdff', glow = '8ed3de', dim = '6a98a2' } width, height = 24, 52"
    );
    LoadModule("Pings", SCFA_LAUNCHER_LUA_DIR "/../remaster/pingart.lua");
    for (const std::string sign : {"back", "forward", "rewind", "fforward", "pause", "infinite"}) {
      std::string bodies[2];
      for (const bool on : {false, true}) {
        const std::string name = "/textures/ui/uef/game/construct-sm_btn/" + sign + (on ? "_on.dds" : "_off.dds");
        const std::string body = Str("return Pings.Drawing('" + name + "', T)");
        const std::string svg =
          "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"52\" viewBox=\"0 0 24 52\">" + body +
          "</svg>";
        const auto compiled = moho::UiVecCompileSvg(svg, name);
        ASSERT_TRUE(compiled.has_value()) << compiled.error();
        EXPECT_FALSE(compiled->layers.empty()) << name;
        bodies[on ? 1 : 0] = body;
      }
      EXPECT_NE(bodies[0].find("opacity=\".5\""), std::string::npos) << sign;
      EXPECT_EQ(bodies[1].find("opacity=\".5\""), std::string::npos) << sign;
    }
  }

  /**
   * Two boxes that touch in the layout are one plate, whoever they belong to. Once the player gave one of them a place
   * of its own (hud/places.lua) they are drawn apart: each gets its frame, and the moved one's hangs in it and goes
   * with it.
   */
  TEST_F(
    LuaChrome,
    APartWithAPlaceOfItsOwnHasItsOwnFrame
  )
  {
    Run(R"(
      -- Controls with edges; the frames made for them are those with `drawing`.
      cells = {}
      local function Control(parent, left, top, right, bottom)
        local control = { parent = parent }
        for name, value in { Left = left or 0, Top = top or 0, Right = right or 0, Bottom = bottom or 0, Width = 0, Height = 0,
            Depth = 1 } do
          local at = value
          control[name] = setmetatable({ Set = function(_, to) at = to end }, { __call = function() return at end })
        end
        function control:IsHidden() return false end
        function control:GetAlpha() return 1 end
        function control:SetAlpha() end
        function control:GetParent() return self.parent end
        function control:DisableHitTest() end
        function control:SetNeedsFrameUpdate() end
        function control:SetTexture() end
        function control:Show() end
        function control:Hide() end
        function control:Destroy() self.gone = true end
        return control
      end
      function IsDestroyed(control) return control.gone == true end
      function GetFrame() end
      screen = Control()
      local plain = import
      local drawing = {
        Palette = function() return {} end, Has = function() return true end, HasShapes = function() return false end,
        Pad = function() return 0, 0, 0, 0 end, Draw = function() return 'drawn' end,
      }
      function import(name)
        if name == '/lua/maui/group.lua' then return { Group = function() driver = Control() return driver end } end
        if name == '/lua/maui/bitmap.lua' then
          return { Bitmap = function(parent) local cell = Control(parent) table.insert(cells, cell) return cell end }
        end
        if name == '/scfa/modules/lua/ui/remaster/vector.lua' then return drawing end
        if name == '/scfa/modules/lua/ui/remaster/backdrop.lua' then return { AddFrame = function() end } end
        if name == '/scfa/modules/lua/ui/remaster/glasslevel.lua' then return { Version = function() return 1 end } end
        return plain(name)
      end
      function Control_(...) return Control(unpack(arg)) end
    )");
    LoadModule("Chrome", SCFA_LAUNCHER_LUA_DIR "/../remaster/chrome.lua");
    Run(R"(
      list, abilities = Control_(screen, 0, 0, 100, 50), Control_(screen, 100, 0, 250, 50)
      for _, control in { list, abilities } do
        Chrome.Swap(control, '/textures/ui/uef/game/filter-ping-list-panel/panel_brd_m.dds')
      end
      function Widths()
        driver:OnFrame(1)
        local text = ''
        for _, cell in cells do
          if not cell.gone then
            text = text .. cell.Left() .. '+' .. cell.Width() .. (cell.parent == list and ' in the list' or '') .. ';'
          end
        end
        return text
      end)");
    EXPECT_EQ(Str("return Widths()"), "0+250;");
    Run("Chrome.Follow(list, 'filters')");
    const std::string apart = Str("return Widths()");
    EXPECT_NE(apart.find("0+100 in the list;"), std::string::npos) << apart;
    EXPECT_NE(apart.find("100+150;"), std::string::npos) << apart;
  }

  /**
   * Every picture of the game that the look had a texture for finds a drawing: a file of data/scfa/svg, a frame of
   * chrome.lua's Parts or a sign of pingart.lua.
   */
  TEST_F(
    LuaChrome,
    EachPictureOfTheLookIsDrawn
  )
  {
    const std::string look = SCFA_LAUNCHER_LUA_DIR "/../remaster/";
    LoadModule("Glass", look + "glasslevel.lua");
    LoadModule("Vectors", look + "vector.lua");
    Run(R"(
      Vectors.Paint = function() return 'drawn' end
      local plain = import
      function import(name)
        if name == '/scfa/modules/lua/ui/remaster/vector.lua' then return Vectors end
        return plain(name)
      end
    )");
    LoadModule("Pings", look + "pingart.lua");
    LoadModule("Chrome", look + "chrome.lua");
    Run(R"(
      local edge = { Set = function() end }
      local driver = { Left = edge, Top = edge, Width = edge, Height = edge }
      driver.DisableHitTest, driver.SetNeedsFrameUpdate = edge.Set, edge.Set
      function GetFrame() end
      function IsDestroyed() return false end
      local plain = import
      function import(name)
        if name == '/lua/maui/group.lua' then return { Group = function() return driver end } end
        if name == '/scfa/modules/lua/ui/remaster/pingart.lua' then return Pings end
        return plain(name)
      end
    )");
    const std::filesystem::path data = std::filesystem::path(look) / "../../../..";
    for (const auto& entry : std::filesystem::recursive_directory_iterator(data / "svg")) {
      if (entry.is_regular_file()) {
        const std::string name = "/scfa/" + std::filesystem::relative(entry.path(), data).generic_string();
        Run("files['" + name + "'] = true");
      }
    }
    std::ifstream list(SCFA_TEST_LUA_DIR "/look-pictures.txt");
    ASSERT_TRUE(list) << SCFA_TEST_LUA_DIR "/look-pictures.txt";
    int count = 0;
    for (std::string name; std::getline(list, name);) {
      if (name.empty() || name.starts_with('#')) {
        continue;
      }
      ++count;
      EXPECT_FALSE(Bool("return Chrome.Swap({}, '/textures/ui/uef/" + name + "') == nil")) << name;
    }
    EXPECT_GE(count, 323);
  }
} // namespace
