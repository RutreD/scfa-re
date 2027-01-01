// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The marks on the lobby's map picture (data/scfa/modules/lua/ui/room/mapmarks.lua): their share of the picture and
// their places, on pictures of every width the room makes: https://github.com/Draiget/scfa-re/issues/1424

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  std::string RoomFile(
    const char* const name
  )
  {
    std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/" + name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  class LuaMapMarks : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        scale = 1
        function ScaleNumber(n) return math.floor(n * scale) end
        -- An edge or a side as MAUI's: a number, or worked out from others when it is read.
        function Var(value)
          return setmetatable({ Set = function(_, to) value = to end }, { __call = function()
            return type(value) == 'function' and value() or value
          end })
        end
        function Control(wide, high)
          local control = { Left = Var(0), Top = Var(0), Width = Var(wide or 0), Height = Var(high or 0) }
          control.Right = Var(function() return control.Left() + control.Width() end)
          control.Bottom = Var(function() return control.Top() + control.Height() end)
          function control:SetFont(family, size) self.family, self.size = family, size end
          return control
        end
        local function Center(control, parent)
          control.Left:Set(function() return math.floor(parent.Left() + (parent.Width() - control.Width()) / 2) end)
        end
        layout = {
          ScaleNumber = ScaleNumber,
          AtTopIn = function(control, parent, down)
            control.Top:Set(function() return math.floor(parent.Top() + down * scale) end)
          end,
          AnchorToRight = function(control, parent, beside)
            control.Left:Set(function() return math.floor(parent.Right() + beside * scale) end)
          end,
          CenteredAbove = function(control, parent, above)
            Center(control, parent)
            control.Top:Set(function() return math.floor(parent.Top() - control.Height() - above * scale) end)
          end,
        }
        function layout.AtLeftTopIn(control, parent, left, top)
          control.Left:Set(function() return math.floor(parent.Left() + left * scale) end)
          layout.AtTopIn(control, parent, top)
        end
        function import(path)
          if path == '/lua/maui/layouthelpers.lua' then return layout end
          if path == '/lua/ui/uiutil.lua' then return { bodyFont = 'body' } end
          return { Scale = ScaleNumber }
        end
      )");
      Run(RoomFile("mapmarks.lua"));
      Run(R"(
        -- FAF's control with marks at these shares of the map (resmappreview.lua, SetScenario): `size` units wide, its
        -- masses and hydrocarbons `mass` and `hydro` units.
        places = { { 0.1, 0.2 }, { 0.5, 0.5 }, { 0.93, 0.71 } }
        function Picture(size, mass, hydro, mapWide, mapHigh)
          local preview = { mapPreview = Control(ScaleNumber(size), ScaleNumber(size)), massmarkers = {},
            hydromarkers = {}, wreckagemarkers = {}, startPositions = {}, ratingLabel = {}, at = {} }
          local picture = preview.mapPreview
          picture.Left:Set(311)
          picture.Top:Set(57)
          -- An oblong map lies in the middle of the square picture.
          local wide = math.min(1, mapWide / mapHigh)
          local high = math.min(1, mapHigh / mapWide)
          for index, place in places do
            local x, y = ((1 - wide) / 2 + place[1] * wide) * size, ((1 - high) / 2 + place[2] * high) * size
            preview.at[index] = { 311 + x * scale, 57 + y * scale }
            local function Mark(side, half)
              local mark = Control(ScaleNumber(side), ScaleNumber(side))
              layout.AtLeftTopIn(mark, picture, x - half, y - half)
              return mark
            end
            preview.massmarkers[index] = Mark(mass, ScaleNumber(mass) / 2)
            preview.hydromarkers[index] = Mark(hydro, ScaleNumber(hydro) / 2)
            preview.wreckagemarkers[index] = Mark(6, 0)
            local start = Control(ScaleNumber(8), ScaleNumber(10))
            layout.AtLeftTopIn(start, picture, x - start.Width() / 2, y - start.Height() / 2)
            start.marker, start.textOverlay = Control(), Control()
            for name, side in { markerOverlay = 16, teamIndicator = 16, indicator = 128 } do
              start[name] = Control()
              start[name].BitmapWidth, start[name].BitmapHeight = Var(side), Var(side)
            end
            preview.startPositions[index] = start
            preview.ratingLabel[index] = Control(40, 12)
          end
          return preview
        end
        function Middle(mark)
          return mark.Left() + mark.Width() / 2, mark.Top() + mark.Height() / 2
        end
        function CheckMiddles(preview, marks, what)
          for index, mark in marks do
            local x, y = Middle(mark)
            local at = preview.at[index]
            assert(math.abs(x - at[1]) <= 1.5 and math.abs(y - at[2]) <= 1.5,
              what .. index .. ': ' .. x .. ' ' .. y .. ' for ' .. at[1] .. ' ' .. at[2])
          end
        end
      )");
    }
  };

  TEST_F(
    LuaMapMarks,
    MapMarksKeepTheirShareOfThePicture
  )
  {
    Run(R"(
      local faf = { mass = 3, hydro = 5, wreck = 6, startWide = 8, startHigh = 10, name = 10, nameAbove = 5, closed = 20,
        teamDown = 5, teamBeside = 1 }
      for width = 60, 1300 do
        local sizes = Sizes(width)
        for name, units in faf do
          local size = sizes[name]
          assert(size == math.floor(size) and size >= units, width .. ' ' .. name)
          if width <= 200 then
            assert(size == units, width .. ' ' .. name)
          else
            assert(size / width >= units / 200 - 0.00001 and size < units * width / 200 + 1, width .. ' ' .. name)
          end
        end
      end
    )");
  }

  TEST_F(
    LuaMapMarks,
    EveryMarkStaysOnItsPlace
  )
  {
    Run(R"(
      for _, shown in { 1, 1.25, 2, 3 } do
        scale = shown
        for _, width in { 60, 200, 400, 720, 1280 } do
          for _, map in { { 1024, 1024 }, { 1024, 512 }, { 256, 512 } } do
            local sizes = Sizes(width)
            local preview = Picture(width, sizes.mass, sizes.hydro, map[1], map[2])
            Fit(preview, sizes)
            local what = shown .. 'x ' .. width .. ' '
            CheckMiddles(preview, preview.massmarkers, what .. 'mass ')
            CheckMiddles(preview, preview.hydromarkers, what .. 'hydro ')
            CheckMiddles(preview, preview.startPositions, what .. 'start ')
            if width > 200 then CheckMiddles(preview, preview.wreckagemarkers, what .. 'wreck ') end
            for slot, start in preview.startPositions do
              assert(start.Width() == ScaleNumber(sizes.startWide) and start.marker.Height() == start.Height())
              assert(start.markerOverlay.Width() == ScaleNumber(16 * sizes.grown))
              local name = preview.ratingLabel[slot]
              assert(name.size == sizes.name and name.Bottom() <= start.Top())
              assert(math.abs(Middle(name) - Middle(start)) <= 1)
            end
          end
        end
      end
    )");
  }

  /**
   * FAF's own marks, in a room whose picture isn't larger than FAF's.
   */
  TEST_F(
    LuaMapMarks,
    ASmallPictureStaysAsItWas
  )
  {
    Run(R"(
      local before, preview = Picture(180, 3, 5, 512, 512), Picture(180, 3, 5, 512, 512)
      Fit(preview, Sizes(180))
      for _, kind in { 'massmarkers', 'hydromarkers', 'wreckagemarkers', 'startPositions' } do
        for index, mark in preview[kind] do
          local was = before[kind][index]
          assert(mark.Width() == was.Width() and mark.Height() == was.Height(), kind)
          assert(math.abs(mark.Left() - was.Left()) <= 1 and math.abs(mark.Top() - was.Top()) <= 1, kind)
        end
      end
    )");
  }

  TEST_F(
    LuaMapMarks,
    TheRoomDrawsItsMapWithTheseSizes
  )
  {
    Run(R"(
      local marks = { Sizes = Sizes, Fit = Fit }
      local prop = setmetatable({ Set = function() end }, { __call = function() return 1300 end })
      local function control()
        return setmetatable({ GetText = function() return '' end }, { __index = function() return prop end })
      end
      local parts = setmetatable({
        Colors = {}, Scale = ScaleNumber, InvScaleNumber = ScaleNumber, Touch = function() return false end,
        ResourceMapPreview = function(_, size, mass, hydro)
          made = size .. ' ' .. mass .. ' ' .. hydro
          return control()
        end,
      }, { __index = function() return control end })
      function import(path)
        return path == '/scfa/modules/lua/ui/room/mapmarks.lua' and marks or parts
      end
    )");
    Run(RoomFile("roomview.lua") + R"(
      room = setmetatable({ mapSize = 1280, columns = true, frameHeight = 1080, api = setmetatable({}, { __index = function()
        return function() return false end
      end }) }, LobbyView)
      pcall(room.BuildMap, room, setmetatable({}, { __index = function() return function() return 1300 end end }))
    )");
    EXPECT_EQ(Str("return made"), "1280 20 32");
  }
} // namespace
