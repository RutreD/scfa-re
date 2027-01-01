// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The map's pings and named markers in the updated look, and the option that brings the game's own back
// (data/scfa/modules/lua/ui/remaster/markerlook.lua, remaster.lua MapPings, pingart.lua IsPing, vector.lua `marker`).

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaMarkerPlate : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * A marker as the game makes it: five pieces, their middle one higher than the others.
     */
    void SetUp() override
    {
      LuaFixture::SetUp();
      Run(R"(
        function Var(value)
          return setmetatable({ value = value, Set = function(self, v) self.value = v end }, { __call = function(self)
            if type(self.value) == 'number' then return self.value end
            return self.value()
          end })
        end
        function Control(left, top, width)
          local c = { Left = Var(left), Top = Var(top), Depth = Var(5), Width = Var(width), Height = Var(36), alpha = 1 }
          c.Right = Var(function() return c.Left() + c.Width() end)
          c.SetAlpha = function(self, a) self.alpha = a end
          c.SetTexture = function(self, name) self.name = name end
          c.SetFont = function(self, font) self.font = font end
          c.SetColor = function(self, color) self.color = color end
          c.SetDropShadow = function(self, on) self.shadow = on end
          c.DisableHitTest = function() end
          c.IsHidden = function(self) return self.hidden end
          c.Hide = function(self) self.hidden = true end
          c.Destroy = function(self) self.destroyed = true end
          return c
        end
        function Marker(long)
          local m = Control(0, 0, 5)
          m.Marker, m.Name, m.BGMid = Control(0, 0, 20), Control(0, 0, 60), Control(100, 100, 32)
          m.BGLeft, m.BGRight = Control(76, 103, 24), Control(132, 103, 24)
          if long then
            m.BGLeft, m.BGRight = Control(46, 103, 24), Control(162, 103, 24)
            m.StretchLeft, m.StretchRight = Control(70, 103, 30), Control(132, 103, 30)
          end
          return m
        end
        updated = true
        plates, frames = {}, {}
        views = {}
        modules = {
          ['/lua/maui/group.lua'] = { Group = function()
            local plate = Control(0, 0, 0)
            plate.Right = Var(0)
            table.insert(plates, plate)
            return plate
          end },
          ['/lua/maui/layouthelpers.lua'] = { ScaleNumber = function(units) return units end },
          ['/lua/ui/uiutil.lua'] = { titleFont = 'title', bodyFont = 'body', UIFile = function(name) return name end,
            GetCurrentSkinName = function() return 'uef' end },
          ['/lua/ui/game/worldview.lua'] = { GetWorldViews = function() return views end },
          ['/scfa/modules/lua/ui/remaster/remaster.lua'] = { MapPings = function() return updated end },
          ['/scfa/modules/lua/ui/remaster/frame.lua'] = { Attach = function(plate, name, skin)
            table.insert(frames, name .. ' ' .. skin)
            return not broken and {} or nil
          end },
        }
        function import(path) return modules[path] end
      )");
      LoadModule("Look", SCFA_LAUNCHER_LUA_DIR "/../remaster/markerlook.lua");
    }
  };

  TEST_F(
    LuaMarkerPlate,
    ThePlateIsOneShapeFromEndToEnd
  )
  {
    Run("short, long = Marker(false), Marker(true) Look.Apply(short) Look.Apply(long)");
    Run("function Box(p) return p.Left() .. ' ' .. p.Right() .. ' ' .. p.Top() .. ' ' .. p.Height() end");
    EXPECT_EQ(Num("return table.getn(frames)"), 2.0);
    EXPECT_EQ(Str("return frames[1]"), "marker uef");
    EXPECT_EQ(Str("return Box(plates[1])"), "79 153 108 24");
    EXPECT_EQ(Str("return Box(plates[2])"), "49 183 108 24");
    // The game's five pictures are clear, not hidden: the game shows a marker's children again each frame.
    EXPECT_EQ(Num("return long.BGLeft.alpha + long.StretchLeft.alpha + long.BGMid.alpha"), 0.0);
    EXPECT_EQ(Num("return long.StretchRight.alpha + long.BGRight.alpha"), 0.0);
    EXPECT_EQ(Str("return long.Name.font .. ' ' .. long.Name.color"), "title fff1f6f7");
    // A renamed marker's plate follows its ends.
    Run("long.BGRight.Left:Set(200)");
    EXPECT_EQ(Num("return plates[2].Right()"), 221.0);
  }

  TEST_F(
    LuaMarkerPlate,
    AMarkerOnTheMapChangesWithTheOption
  )
  {
    Run("m = Marker(true) views = { WorldCamera = { Markers = { [0] = { m } } }, MiniMap = {} } Look.ApplyAll()");
    Run("updated = false Look.ApplyAll()");
    EXPECT_TRUE(Bool("return plates[1].destroyed == true and table.getn(plates) == 1"));
    EXPECT_EQ(Num("return m.BGLeft.alpha + m.StretchLeft.alpha + m.BGMid.alpha + m.StretchRight.alpha"), 4.0);
    EXPECT_EQ(Str("return m.Name.font .. ' ' .. m.Name.color .. ' ' .. tostring(m.Name.shadow)"), "body ff00cc00 true");
    Run("updated = true Look.ApplyAll()");
    EXPECT_TRUE(Bool("return not plates[2].destroyed and m.BGMid.alpha == 0"));
  }

  TEST_F(
    LuaMarkerPlate,
    AMarkerKeepsTheGamesPlateWhenNoneCanBeDrawn
  )
  {
    Run("broken = true m = Marker(false) Look.Apply(m)");
    EXPECT_TRUE(Bool("return plates[1].destroyed == true and m.BGMid.alpha == 1"));
  }

  TEST_F(
    LuaMarkerPlate,
    AHiddenMarkersPlateIsHidden
  )
  {
    Run("m = Marker(false) m.hidden = true Look.Apply(m)");
    EXPECT_TRUE(Bool("return plates[1].hidden == true"));
  }

  /**
   * On by default with the look on; never without the look, whatever is chosen.
   */
  TEST_F(
    LuaMarkerPlate,
    TheUpdatedPingsNeedTheLook
  )
  {
    Run(R"(
      saved = {}
      modules['/lua/user/prefs.lua'] = { GetOption = function(key) return saved[key] end }
      modules['/scfa/modules/lua/ui/launcher/look.lua'] = { Platform = function() return 'windows' end }
      function SessionIsActive() return false end
    )");
    const std::string file = SCFA_LAUNCHER_LUA_DIR "/../remaster/remaster.lua";
    LoadModule("Off", file);
    EXPECT_FALSE(Bool("return Off.MapPings()"));
    Run("saved.scfa_ui_remaster = true");
    LoadModule("On", file);
    EXPECT_TRUE(Bool("return On.MapPings()"));
    Run("On.OnPingsChosen(false)");
    EXPECT_FALSE(Bool("return On.MapPings()"));
    Run("saved.scfa_ui_map_pings = false");
    LoadModule("Chosen", file);
    EXPECT_FALSE(Bool("return Chosen.MapPings()"));
  }

  /**
   * The option takes the pings' own pictures back, and nothing else the same module draws.
   */
  TEST_F(
    LuaMarkerPlate,
    OnlyThePingsAreTheOptions
  )
  {
    Run("modules['/scfa/modules/lua/ui/remaster/vector.lua'] = { Parts = { N = tostring } }");
    LoadModule("Art", SCFA_LAUNCHER_LUA_DIR "/../remaster/pingart.lua");
    for (const char* const ping : {
           "marker/ring_yellow02-blur.dds",
           "marker/ring_nuke04-blur.dds",
           "ping_edge/ping_edge_red_t_up.dds",
           "ping_edge/ping_edge_blue_glow.dds",
           "ping_marker/ping_marker-01.dds",
         }) {
      EXPECT_TRUE(Bool(std::string("return Art.IsPing('/textures/ui/common/game/") + ping + "')")) << ping;
    }
    for (const char* const other :
         {"pause-indicator/top.dds", "unit_view_icons/mass.dds", "construct-sm_btn/left_btn_up.dds"}) {
      EXPECT_FALSE(Bool(std::string("return Art.IsPing('/textures/ui/common/game/") + other + "')")) << other;
    }
  }
} // namespace
