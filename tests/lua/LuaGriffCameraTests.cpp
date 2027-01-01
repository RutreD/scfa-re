// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The camera under the fingers of the touch scheme Griff (data/scfa/modules/lua/ui/griff/griff.lua): two fingers move
// and zoom it, but not while the game holds the view's input, as in a mission's cutscene. FAF's controls are stand-ins
// that take whatever is asked of them; the camera looks straight down, a pixel of the picture to a unit at a zoom of
// 100.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaGriffCamera : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        local StandIn = {}
        function New() return setmetatable({}, StandIn) end
        StandIn.__index = New
        StandIn.__call = New

        camera = {focus = {0, 0, 0}, zoom = 100, moves = 0}
        function camera:SaveSettings() return {Focus = self.focus, Zoom = self.zoom} end
        function camera:RestoreSettings(settings)
          self.focus, self.zoom, self.moves = settings.Focus, settings.Zoom, self.moves + 1
        end
        function camera:GetMinZoom() return 10 end
        function camera:GetMaxZoom() return 1000 end
        function GetCamera() return camera end
        view = {locked = false}
        function view:IsInputLocked() return self.locked end
        function Vector(x, y, z) return {x, y, z} end
        function UnProject(_, place)
          local scale = camera.zoom / 100
          return {camera.focus[1] + place[1] * scale, 0, camera.focus[3] + place[2] * scale}
        end

        -- The controls Griff makes: what it does in a frame is their OnFrame.
        controls = {}
        files = {
          ['/lua/maui/group.lua'] = {
            Group = function()
              table.insert(controls, New())
              return controls[table.getn(controls)]
            end,
          },
          ['/lua/ui/game/worldview.lua'] = {viewLeft = view},
          ['/lua/ui/game/gamemain.lua'] = {gameUIHidden = true},
        }
        function import(name) return files[name] or New() end
        -- Of what Griff warns, the camera's matters here: the rest comes from what the stand-ins lack.
        function WARN(text)
          if string.find(text, 'camera') then
            warned = text
          end
        end
        for _, name in {'Box', 'Frame', 'Escapes', 'Ended', 'Opened', 'Groups', 'Selection'} do
          _G['Griff_' .. name] = function() end
        end
        function Griff_Wanted() return true end
        function Griff_DraftPlans() return -1 end)");
      const std::string path = std::string(SCFA_GRIFF_LUA_DIR) + "/griff.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
      Run(R"(
        Start(New())
        function Frame()
          for _, control in controls do
            local OnFrame = rawget(control, 'OnFrame')
            if OnFrame then
              OnFrame(control, 0.1)
            end
          end
        end
        Frame())");
    }
  };

  TEST_F(
    LuaGriffCamera,
    TwoFingersMoveAndZoomTheCamera
  )
  {
    Run("PinchStart(50, 0, 100, 1) Pinch(60, 0, 100)");
    EXPECT_TRUE(Bool("return camera.focus[1] == -10")) << "what was under the fingers is under them again";
    EXPECT_TRUE(Bool("return camera.zoom == 100"));
    Run("Frame() Pinch(60, 0, 200)");
    EXPECT_TRUE(Bool("return camera.zoom == 50")) << "twice as far apart: twice as near";
  }

  TEST_F(
    LuaGriffCamera,
    NoFingerTakesTheCameraOfACutscene
  )
  {
    Run("view.locked = true Frame() PinchStart(50, 0, 100, 1) Pinch(60, 0, 200)");
    EXPECT_TRUE(Bool("return camera.moves == 0"));
    // Fingers that were down before it, and stay down after it.
    Run("view.locked = false Frame() PinchStart(50, 0, 100, 1) view.locked = true Pinch(60, 0, 200)");
    Run("view.locked = false Frame() Pinch(70, 0, 300)");
    EXPECT_TRUE(Bool("return camera.moves == 0"));
    EXPECT_TRUE(Bool("return warned == nil")) << Str("return tostring(warned)");
  }

  /**
   * Griff Enhanced: two fingers' second tap brings the selection back and runs FAF's zoom-pop at the fingers' place.
   */
  TEST_F(
    LuaGriffCamera,
    TwoFingersSecondTapPopsAtTheirPlaceWithTheSelectionBack
  )
  {
    Run(R"(
      selected = {'tank'}
      function GetSelectedUnits() return selected end
      function SelectUnits(units) selected = units end
      -- FAF's module, whose functions take what it lacks from the globals.
      popper = setmetatable({}, {__index = _G})
      function popper.ToggleZoomPop() popped = (popped or 0) + 1 at = popper.GetMouseWorldPos() end
      files['/lua/ui/game/zoompopper.lua'] = popper
      function GetMouseWorldPos() return 'the mouse' end)");
    Run("Deselect()");
    EXPECT_TRUE(Bool("return selected == nil"));
    Run("ZoomPop(50, 20, 1)");
    EXPECT_TRUE(Bool("return selected[1] == 'tank'"));
    EXPECT_TRUE(Bool("return popped == 1 and at[1] == 50 and at[3] == 20"));
    EXPECT_TRUE(Bool("return popper.GetMouseWorldPos() == 'the mouse'")) << "the key goes on popping at the mouse";
    // An order let go in place of the selection, which is there still: nothing older comes back over it.
    Run("Deselect() selected = {'boat'} EndCommandMode() ZoomPop(0, 0, 1)");
    EXPECT_TRUE(Bool("return selected[1] == 'boat' and popped == 2"));
    // Units selected with nothing let go before: the next double tap brings nothing older.
    Run("selected = nil Deselect() ZoomPop(0, 0, 1)");
    EXPECT_TRUE(Bool("return selected == nil and popped == 3"));
    // An error of FAF's leaves the key its mouse.
    Run("function popper.ToggleZoomPop() error('no camera') end ZoomPop(0, 0, 1)");
    EXPECT_TRUE(Bool("return popper.GetMouseWorldPos() == 'the mouse'"));
    // A cutscene's camera is the game's.
    Run("function popper.ToggleZoomPop() popped = popped + 1 end view.locked = true ZoomPop(0, 0, 1)");
    EXPECT_TRUE(Bool("return popped == 3"));
  }

  /**
   * The jump to the selection, the group's double tap, leaves a cutscene's camera alone too.
   */
  TEST_F(
    LuaGriffCamera,
    TheJumpToTheGroupWaitsForTheCutscene
  )
  {
    Run(R"(
      local unit = {}
      function unit:GetPosition() return {30, 0, 40} end
      function GetSelectedUnits() return {unit} end
      function EntityCategoryFilterDown(_, units) return units end
      categories = {})");
    Run("view.locked = true ToGroup(0)");
    EXPECT_TRUE(Bool("return camera.moves == 0"));
    Run("view.locked = false ToGroup(0)");
    EXPECT_TRUE(Bool("return camera.moves == 1 and camera.focus[1] == 30 and camera.focus[3] == 40"));
  }

  /**
   * The selection's box on the screen, which the handle stands beside, holds a tall unit's body, not the ground about
   * its feet alone. Here the camera leans: ten pixels a length across, and up eight for one of height, with the head
   * shifted by two; what is 30 up or higher is behind it.
   */
  TEST_F(
    LuaGriffCamera,
    ATallUnitsBoxHoldsItsBody
  )
  {
    Run(R"(
      asked = 0
      function Lean(_, place)
        asked = asked + 1
        local up = place[2] >= 30 and -9 or place[2]
        return {place[1] * 10 + up * 2, place[3] * 10 - up * 8}
      end
      function Unit(blueprint, x, z)
        return {GetPosition = function() return {x or 10, 0, z or 20} end, GetBlueprint = function() return blueprint end}
      end
      -- Looking steeply down: low on the screen a head is a little below the feet, in front of the camera.
      function Steep(_, place)
        asked = asked + 1
        return {place[1] * 10, place[3] * 10 + place[2]}
      end
      function Seen(blueprint, project, scale)
        asked = 0
        local view = {Project = project or Lean, Top = function() return 40 end, Bottom = function() return 540 end}
        return string.format('%.1f %.1f box %.1f %.1f %.1f %.1f', Extent(view, Unit(blueprint), scale or 10)) ..
          ' asked ' .. asked
      end
      factory = {SizeX = 4.2, SizeY = 0.6, SizeZ = 4.4, Physics = {MeshExtentsY = 4.5}}
      colossus = {SizeX = 3, SizeY = 7, SizeZ = 1.9, CollisionOffsetY = 0.3, Physics = {MeshExtentsY = 6.75}}
      tank = {SizeX = 0.7, SizeY = 0.5, SizeZ = 1.1, Physics = {MeshExtentsY = 0.35}})");
    // 7.3 lengths up to a Galactic Colossus' head: 58.4 pixels above its feet, and 14.6 to the right.
    EXPECT_EQ(Str("return Seen(colossus)"), "100.0 200.0 box 65.0 141.6 135.0 235.0 asked 2");
    // A tank is flat: the ground about it holds it, and its head isn't asked for.
    EXPECT_EQ(Str("return Seen(tank)"), "100.0 200.0 box 94.5 194.5 105.5 205.5 asked 1");
    // A UEF land factory is hit up to 0.6 and drawn up to 4.5.
    EXPECT_EQ(Str("return Seen(factory)"), "100.0 200.0 box 78.0 164.0 131.0 222.0 asked 2");
    // Zoomed out its head is below its feet too, and its box doesn't go up to the view's top for that.
    EXPECT_EQ(Str("return Seen(factory, Steep)"), "100.0 200.0 box 78.0 178.0 122.0 222.0 asked 5");
    // The head behind the camera, which projects below the feet: the body goes on past the view's top.
    EXPECT_EQ(Str("return Seen({SizeX = 3, SizeY = 30, SizeZ = 3})"), "100.0 200.0 box -50.0 0.0 250.0 350.0 asked 5");
    // Also where the selection's first unit, whose scale it is, stands further away.
    EXPECT_EQ(
      Str("return Seen({SizeX = 3, SizeY = 30, SizeZ = 3}, nil, 5)"), "100.0 200.0 box 25.0 0.0 175.0 275.0 asked 5"
    );
  }

  /**
   * The box as the engine gets it each frame, on a view that begins at (40, 30) of the picture.
   */
  TEST_F(
    LuaGriffCamera,
    TheReportHoldsAllOfTheSelectionInThePicture
  )
  {
    Run(R"(
      function At(value) return function() return value end end
      view.Left, view.Top, view.Right, view.Bottom = At(40), At(30), At(1040), At(830)
      function view:Project(place) return {place[1] * 10 + place[2] * 2, place[3] * 10 - place[2] * 8} end
      files['/lua/ui/game/gamemain.lua'].gameUIHidden = false
      categories = {MOBILE = 'mobile'}
      function EntityCategoryFilterDown(_, units) return units end
      function Unit(blueprint, x, z)
        return {GetPosition = function() return {x, 0, z} end, GetBlueprint = function() return blueprint end}
      end
      selected = {
        Unit({SizeX = 3, SizeY = 7, SizeZ = 1.9, CollisionOffsetY = 0.3}, 10, 20),
        Unit({SizeX = 0.7, SizeY = 0.5, SizeZ = 1.1}, 30, 24),
      }
      function GetSelectedUnits() return selected end
      function Griff_Box(...) box = arg end
      controls = {}
      Start(New())
      Frame()
      words = {}
      for at = 1, 11 do table.insert(words, string.format('%.1f', box[at])) end)");
    // Two units about (200, 220) of the view, from the Colossus' head to the tank's right.
    EXPECT_EQ(Str("return table.concat(words, ' ')"), "2.0 240.0 250.0 105.0 171.6 345.5 275.5 40.0 30.0 1040.0 830.0");
  }

  TEST_F(
    LuaGriffCamera,
    WheelReceivesTheWholeSelectionWhileTheRouteFollowsMobiles
  )
  {
    Run(R"(
      view.Left, view.Top = function() return 0 end, function() return 0 end
      view.Right, view.Bottom = function() return 1200 end, function() return 800 end
      function view:Project(p) return {p[1],p[3]} end
      files['/lua/ui/game/gamemain.lua'].gameUIHidden = false
      categories = {MOBILE = 'mobile'}
      factory = {GetPosition=function() return {300,0,320} end, GetBlueprint=function() return {} end}
      tank = {GetPosition=function() return {100,0,150} end, GetBlueprint=function() return {} end}
      selected = {factory,tank}
      function GetSelectedUnits() return selected end
      function EntityCategoryFilterDown(cat, units) return {tank} end
      function Griff_Box(...) box=arg end
      files['/scfa/modules/lua/ui/griff/griffmode.lua'] = {running=true, Active=function() return true end}
      files['/scfa/modules/lua/ui/griff/griffwheel.lua'] = {
          Create=function() end,
          Frame=function(opened, hidden, delta, units) reported=units end
      }
      controls={}
      Start(New())
      Frame()
    )");
    EXPECT_TRUE(Bool("return box[1]==1 and box[2]==100 and box[3]==150 and box[12]==true"));
    EXPECT_TRUE(Bool("return reported[1]==factory and reported[2]==tank"));
  }
} // namespace
