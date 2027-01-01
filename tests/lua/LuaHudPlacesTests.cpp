// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The places and sizes that the player gives the parts of the match's interface
// (data/scfa/modules/lua/ui/hud/places.lua). FAF's panels are stand-ins with edges of their own.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaHudPlaces : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        window, scale, menu, layout, profile, saves, followed = { 1600, 900 }, 1, false, 'bottom', {}, 0, {}

        -- A control: its edges, and what SetPlacement gave it last.
        function Control(parent, left, top, right, bottom)
          local control = { _c_object = true, children = {}, parent = parent }
          function control.Left() return control.at[1] end
          function control.Top() return control.at[2] end
          function control.Right() return control.at[3] end
          function control.Bottom() return control.at[4] end
          control.at = { left, top, right, bottom }
          function control:IsHidden() return self.hidden or false end
          function control:GetAlpha() return self.alpha or 1 end
          function control:GetParent() return self.parent end
          function control:SetPlacement(s, x, y) self.placed = s .. ' ' .. x .. ' ' .. y self.times = (self.times or 0) + 1 end
          function control:ApplyFunction(work)
            work(self)
            for _, child in self.children do child:ApplyFunction(work) end
          end
          if parent then table.insert(parent.children, control) end
          return control
        end
        function IsDestroyed(control) return control.gone or false end
        function SessionIsActive() return true end
        function SavePreferences() saves = saves + 1 end
        local frame = { Width = function() return window[1] end, Height = function() return window[2] end }
        function GetFrame() return frame end
        moho = { control_methods = { SetPlacement = true } }

        root = Control(nil, 0, 0, 1600, 900)
        economy = Control(root, 15, 10, 335, 80)
        Control(economy, 5, 0, 355, 88)
        multi = Control(root, 15, 90, 190, 140)
        multi.panel = Control(root, 17, 90, 192, 140)
        multi.parentPanel = economy.children[1] -- another panel's: it hangs elsewhere
        arrow = Control(root, 0, 95, 20, 120)
        function arrow:IsChecked() return self.checked or false end
        orders = Control(root, 0, 770, 420, 900)
        __modules = {
          ['/lua/ui/game/economy.lua'] = { GUI = { bg = economy } },
          ['/lua/ui/game/multifunction.lua'] = { controls = { bg = multi, collapseArrow = arrow } },
          ['/lua/ui/game/orders.lua'] = { controls = { bg = orders } },
        }

        watch = {}
        function watch:DisableHitTest() end
        function watch:SetNeedsFrameUpdate() end
        local modules = {
          ['/lua/maui/group.lua'] = { Group = function() return watch end },
          ['/lua/maui/layouthelpers.lua'] = { GetPixelScaleFactor = function() return scale end,
            AtLeftTopIn = function() end, SetDimensions = function() end },
          ['/lua/user/prefs.lua'] = { GetCurrentProfile = function() return profile end,
            GetFromCurrentProfile = function(key) return profile[key] end,
            SetToCurrentProfile = function(key, value) profile[key] = value end },
          ['/lua/ui/uiutil.lua'] = setmetatable({}, { __index = function(_, key)
            return key == 'currentLayout' and layout or nil end }),
          ['/scfa/modules/lua/ui/uiscale.lua'] = { InMenu = function() return menu end,
            OfMatch = function() return scale end, PixelsPerUnit = function() return pixels or 1 end },
          ['/scfa/modules/lua/ui/remaster/chrome.lua'] = { Follow = function(control, part) followed[control] = part end },
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = { Mark = function(text) return text end },
        }
        function import(name) return modules[name] or error('no ' .. name) end
      )");
      Load();
    }

    void Load()
    {
      LoadModule("Places", SCFA_LAUNCHER_LUA_DIR "/../hud/places.lua");
      Run(R"(
        function Part(id)
          for _, part in Places.Parts do
            if part.id == id then return part end
          end
        end
        -- Brings the part's left and top to x, y at `size`, as the editor does.
        function Bring(id, x, y, size)
          local left, top, right, bottom = Places.Home(Part(id))
          Places.Set(Part(id), Places.To(left, top, right, bottom, x, y, size))
        end
        -- Where the part is on the screen by what its control was given.
        function Seen(id, control)
          local left, top, right, bottom = Places.Home(Part(id))
          local _, _, s, x, y = string.find(control.placed, '^(%S+) (%S+) (%S+)$')
          s, x, y = tonumber(s), tonumber(x), tonumber(y)
          return string.format('%.0f %.0f %.0f %.0f', left * s + x, top * s + y, right * s + x, bottom * s + y)
        end)");
    }
  };

  TEST_F(
    LuaHudPlaces,
    APartGoesWhereItIsBroughtAtTheSizeItIsGiven
  )
  {
    EXPECT_EQ(
      Str("local l, t, r, b = Places.Home(Part('economy')) return l .. ' ' .. t .. ' ' .. r .. ' ' .. b"), "5 0 355 88"
    ) << "all of it that shows";
    Run("Bring('economy', 500, 300, 1)");
    EXPECT_EQ(Str("return Seen('economy', economy)"), "500 300 850 388");
    Run("Bring('economy', 500, 300, 2)");
    EXPECT_EQ(Str("return Seen('economy', economy)"), "500 300 1200 476");
    EXPECT_EQ(Str("return followed[economy]"), "economy") << "its glass goes with it";
    // back to where FAF has it: no place of its own
    Run("Bring('economy', 5, 0, 1)");
    EXPECT_TRUE(Bool("return Places.PlaceOf('economy') == nil"));
    EXPECT_EQ(Str("return economy.placed"), "1 0 0");
  }

  /**
   * Where the engine draws a unit as a pixel and a half, a part still moves by whole pixels.
   */
  TEST_F(
    LuaHudPlaces,
    APartMovesByWholePixels
  )
  {
    Run("pixels = 1.5 Bring('economy', 500, 300, 1) _, _, x, y = string.find(economy.placed, '^1 (%S+) (%S+)$')");
    EXPECT_NEAR(Num("return tonumber(x) * 1.5"), 743, 0.01); // 495 units are 742.5 pixels
    EXPECT_NEAR(Num("return tonumber(y) * 1.5"), 450, 0.01);
  }

  /**
   * FAF lays a panel out by an edge of the window. So is its place: another window keeps it as far from there.
   */
  TEST_F(
    LuaHudPlaces,
    AnotherWindowKeepsThePlaceAtItsEdge
  )
  {
    Run("Bring('orders', 100, 700, 1)"); // 100 right and 70 up of FAF's place at the bottom
    Run("window = { 2560, 1440 } orders.at = { 0, 1310, 420, 1440 } Places.GiveAll()");
    EXPECT_EQ(Str("return Seen('orders', orders)"), "100 1240 520 1370");
    // an interface twice as large: twice as far
    Run("scale = 2 orders.at = { 0, 1180, 840, 1440 } Places.GiveAll()");
    EXPECT_EQ(Str("return Seen('orders', orders)"), "200 1040 1040 1300");
  }

  TEST_F(
    LuaHudPlaces,
    APartStaysInsideTheWindow
  )
  {
    Run("Bring('economy', 5000, -40, 1)");
    EXPECT_EQ(Str("return Seen('economy', economy)"), "1250 0 1600 88");
    Run("Bring('economy', 1250, 800, 1) window = { 1280, 720 } Places.GiveAll()");
    EXPECT_EQ(Str("return Seen('economy', economy)"), "930 632 1280 720");
    EXPECT_EQ(Num("return Places.To(5, 0, 355, 88, 0, 0, 90).scale"), Num("return Places.Most"));
    EXPECT_EQ(Num("return Places.To(5, 0, 355, 88, 0, 0, 0.01).scale"), Num("return Places.Least"));
  }

  /**
   * The multifunction panel's pictures hang beside it, and so do the lists that it opens: they go with it from the
   * first frame, and a list that would open outside the window moves the part so far that it is inside.
   */
  TEST_F(
    LuaHudPlaces,
    WhatHangsBesideAPanelGoesWithItAndStaysInTheWindow
  )
  {
    Run("Places.Start(root) Bring('filters', 1400, 200, 1)");
    EXPECT_EQ(Str("return multi.placed"), "1 1400 110");
    EXPECT_TRUE(Bool("return multi.panel.placed == multi.placed and arrow.placed == multi.placed"));
    EXPECT_TRUE(Bool("return economy.children[1].placed == nil"));
    Run("local list = Control(root, 200, 90, 400, 500) multi.list = list watch:OnFrame(0.001)");
    EXPECT_EQ(Str("return multi.list.placed"), "1 1200 110");
    EXPECT_EQ(Str("return multi.placed"), "1 1200 110");
    Run("multi.list.gone = true multi.list = nil multi.times = 0 root.children = {} watch:OnFrame(0.001)");
    EXPECT_EQ(Str("return multi.placed"), "1 1400 110");
    // nothing new: nothing is given again
    Run("watch:OnFrame(0.3) watch:OnFrame(0.3)");
    EXPECT_EQ(Num("return multi.times"), 1);
    // slid out of the window by its arrow it is left alone, or its arrow would come in
    Run("arrow.checked = true multi.at = { -200, 90, -25, 140 } multi.panel.at = multi.at watch:OnFrame(0.3)");
    EXPECT_EQ(Str("return multi.placed"), "1 1400 110");
  }

  TEST_F(
    LuaHudPlaces,
    AControlMadeAnewGetsThePlace
  )
  {
    Run(R"(
      Places.Start(root)
      Bring('orders', 100, 700, 1)
      again = Control(root, 0, 770, 420, 900)
      __modules['/lua/ui/game/orders.lua'].controls.bg = again
      watch:OnFrame(0.1))");
    EXPECT_TRUE(Bool("return again.placed == nil"));
    Run("watch:OnFrame(0.2)");
    EXPECT_EQ(Str("return again.placed"), "1 100 -70");
  }

  /**
   * Each of FAF's layouts puts the parts at other edges, so each has places of its own, kept in the profile.
   */
  TEST_F(
    LuaHudPlaces,
    TheProfileKeepsThePlacesOfEachLayout
  )
  {
    Run("Bring('orders', 100, 700, 1.5) Places.Save()");
    EXPECT_EQ(Num("return saves"), 1);
    Run("layout = 'left' Places.GiveAll()");
    EXPECT_EQ(Str("return orders.placed"), "1 0 0");
    Run("Bring('economy', 40, 40, 1) Places.Save()");
    Load();
    Run("Places.Start(root)");
    EXPECT_EQ(Str("return economy.placed .. ' | ' .. orders.placed"), "1 35 40 | 1 0 0");
    Run("layout = 'bottom'");
    Load();
    Run("Places.Start(root)");
    EXPECT_EQ(Str("return Seen('orders', orders)"), "100 700 730 895");
    // Reset all takes the layout's entry out again.
    Run("Places.Set(Part('orders'), nil) Places.Save()");
    EXPECT_TRUE(Bool("return profile.scfa_hud_places.bottom == nil and profile.scfa_hud_places.left ~= nil"));
  }

  /**
   * The layout key changes FAF's layout during a match (Alt and an arrow): what was moved in the old one goes back.
   */
  TEST_F(
    LuaHudPlaces,
    TheLayoutKeyBringsThePlacesOfTheNewLayout
  )
  {
    Run("Places.Start(root) Bring('orders', 100, 700, 1) Places.Save()");
    EXPECT_EQ(Str("return orders.placed"), "1 100 -70");
    Run("layout = 'left' watch:OnFrame(0.001)");
    EXPECT_EQ(Str("return orders.placed"), "1 0 0");
    Run("layout = 'bottom' watch:OnFrame(0.001)");
    EXPECT_EQ(Str("return orders.placed"), "1 100 -70");
    // Cancel after the key gives the new layout nothing of the old one's.
    Run("before, laid = Places.Copy() layout = 'left' Places.Restore(before, laid)");
    EXPECT_TRUE(Bool("return Places.PlaceOf('orders') == nil"));
    EXPECT_EQ(Str("return orders.placed"), "1 0 0");
  }

  /**
   * The profile is a file that a player can edit.
   */
  TEST_F(
    LuaHudPlaces,
    APlaceThatMakesNoSenseIsNone
  )
  {
    Run(R"(
      profile.scfa_hud_places = { bottom = {
        economy = { scale = 0, x = 0, y = 0, h = 0, v = 0 },
        orders = { scale = 1, x = 'far', y = 0, h = 0, v = 0 },
        filters = 7,
        unknown = { scale = 1, x = 0, y = 0, h = 0, v = 0 },
      } })");
    Load();
    for (const char* const id : {"economy", "orders", "filters", "unknown"}) {
      EXPECT_TRUE(Bool(std::string("return Places.PlaceOf('") + id + "') == nil")) << id;
    }
    Run("profile.scfa_hud_places = 'gone'");
    Load();
    EXPECT_TRUE(Bool("return Places.PlaceOf('economy') == nil"));
  }

  TEST_F(
    LuaHudPlaces,
    CancelBringsBackWhatWasThere
  )
  {
    Run("Bring('economy', 500, 300, 1) before, laid = Places.Copy()");
    Run("Bring('economy', 700, 300, 2) Bring('orders', 100, 700, 1) Places.Restore(before, laid)");
    EXPECT_EQ(Str("return Seen('economy', economy)"), "500 300 850 388");
    EXPECT_EQ(Str("return orders.placed"), "1 0 0");
  }

  /**
   * The menus have no match's interface: the parts are where FAF's layouts put them, and only their places are kept.
   * The launcher's battle has panels, but they are not to be touched.
   */
  TEST_F(
    LuaHudPlaces,
    InTheMenusOnlyThePlacesAreKept
  )
  {
    Run("menu = true Places.Start(root)");
    EXPECT_TRUE(Bool("return watch.OnFrame == nil"));
    EXPECT_EQ(
      Str("local l, t, r, b = Places.Home(Part('orders')) return l .. ' ' .. t .. ' ' .. r .. ' ' .. b"),
      "0 771 424 900"
    );
    Run("Bring('orders', 100, 700, 1) Places.Save()");
    EXPECT_TRUE(Bool("return orders.placed == nil"));
    Run("menu = false");
    Load();
    Run("Places.Start(root)");
    EXPECT_EQ(Str("return orders.placed"), "1 100 -71");
  }
} // namespace
