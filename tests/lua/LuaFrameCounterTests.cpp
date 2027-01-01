// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The score panel's frame counter in the Remastered UI look (data/scfa/modules/lua/ui/remaster/fpsmeter.lua): what it
// counts, when it shows, and that a click opens the performance panel.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaFrameCounter : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        look, opened, tips = true, 0, 0
        function WARN(text) error(text) end
        function ScfaUi_ShapesActive() return shapes end
        -- A value of the interface's layout (lazyvar.lua): a number, or a function that is asked each time.
        local function Value()
          local value = 0
          return setmetatable({ Set = function(self, new) value = new end },
            { __call = function() if type(value) == 'function' then return value() end return value end })
        end
        function Control(parent)
          local c = { hidden = false, hits = true }
          for _, name in { 'Left', 'Right', 'Top', 'Width', 'Height', 'Depth' } do c[name] = Value() end
          function c:Show() self.hidden = false end
          function c:Hide() self.hidden = true end
          function c:IsHidden() return self.hidden end
          function c:EnableHitTest() self.hits = true end
          function c:DisableHitTest() self.hits = false end
          function c:SetNeedsFrameUpdate(on) self.asks = on end
          function c:SetText(text) self.text = text end
          function c:SetColor(color) self.color = color end
          function c:SetClipToWidth() end
          function c:SetPlot(values, top) self.values, self.top = values, top end
          made = made or {}
          table.insert(made, c)
          return c
        end
        local function Nothing() end
        local modules = {
          ['/lua/maui/bitmap.lua'] = { Bitmap = Control },
          ['/lua/maui/group.lua'] = { Group = Control },
          ['/lua/maui/layouthelpers.lua'] = { ScaleNumber = function(n) return n end, SetDimensions = Nothing,
            AtVerticalCenterIn = Nothing, AtLeftTopIn = Nothing },
          ['/lua/ui/uiutil.lua'] = { bodyFont = 'Arial', GetCurrentSkinName = function() return 'uef' end,
            CreateText = function(parent, text) local c = Control() c.text = text return c end },
          ['/scfa/modules/lua/ui/remaster/remaster.lua'] = { Enabled = function() return look end,
            BoldFont = function() return 'Arial Bold' end },
          ['/scfa/modules/lua/ui/remaster/frame.lua'] = { Attach = Nothing },
          ['/scfa/modules/lua/ui/launcher/lang.lua'] = { T = function(text) return text end },
          ['/lua/debug/uidebug.lua'] = { ShowFPS = function() opened = opened + 1 end },
          ['/lua/ui/game/tooltip.lua'] = { AddControlTooltip = function(control)
            assert(control.HandleEvent, 'the tooltip wraps the click, so it comes after it')
            tips = tips + 1
          end },
        }
        function import(path) return assert(modules[path], path) end
      )");
      LoadModule("Meter", SCFA_GAME_UI_LUA_DIR "/../remaster/fpsmeter.lua");
      Run(R"(
        panel, line = Control(), Control()
        line.MapName = Control()
        line.Right:Set(300)
        made = {}
        counter = Meter.Attach(line, panel)
        number = made[2]
        assert(number.text == '--')
        function Frames(count, seconds) for i = 1, count do counter:OnFrame(seconds) end end
        press = { Type = 'ButtonPress', Modifiers = { Left = true } }
      )");
    }
  };

  TEST_F(
    LuaFrameCounter,
    TheNumberIsTheFramesOfTheLastSecond
  )
  {
    Run("Frames(1, 0)"); // the first frame of a game has no time yet
    EXPECT_EQ(Str("return number.text"), "--");
    Run("Frames(200, 1 / 100)");
    EXPECT_EQ(Str("return number.text"), "100");
    // Uneven frames: 50 of 4 ms and 50 of 16 ms are 100 frames in a second, though the mean of their rates is 156.
    Run("for i = 1, 100 do Frames(1, 0.004) Frames(1, 0.016) end");
    EXPECT_EQ(Str("return number.text"), "100");
    // What is older than a second is gone.
    Run("Frames(30, 1 / 25)");
    EXPECT_EQ(Str("return number.text"), "25");
  }

  TEST_F(
    LuaFrameCounter,
    TheColourTellsAGoodRateFromABadOne
  )
  {
    Run("Frames(200, 1 / 100) good = number.color Frames(80, 1 / 40) fair = number.color Frames(40, 1 / 20)");
    EXPECT_TRUE(Bool("return good ~= fair and fair ~= number.color and good ~= number.color"));
    Run("Frames(120, 1 / 59)");
    EXPECT_TRUE(Bool("return number.color == good")) << "a display of 60 Hz does not make the colour flicker";
  }

  TEST_F(
    LuaFrameCounter,
    TheLineHoldsTheLastFramesTheOldestFirst
  )
  {
    Run(R"(
      local c = Meter.NewCounter()
      for i = 1, 40 do c.Add(i / 1000) end
      local times, top = c.Line()
      assert(table.getn(times) == 30, table.getn(times))
      assert(math.abs(times[1] - 0.011) < 1e-6 and math.abs(times[30] - 0.040) < 1e-6, times[1])
      assert(math.abs(top - 0.040) < 1e-6, top)
      c = Meter.NewCounter()
      for i = 1, 3 do c.Add(i / 1000) end
      times = c.Line()
      assert(table.getn(times) == 3 and times[1] < times[2] and times[2] < times[3])
    )");
    Run("Frames(40, 1 / 100)");
    EXPECT_TRUE(Bool("return made[4].values == nil")) << "a renderer without shapes has the number alone";
    Run("shapes = true Frames(40, 1 / 100)");
    EXPECT_EQ(Num("return table.getn(made[4].values)"), 30);
  }

  TEST_F(
    LuaFrameCounter,
    AClickOpensThePerformancePanel
  )
  {
    Run("Frames(1, 0.01)");
    EXPECT_TRUE(Bool("return counter:HandleEvent(press)"));
    EXPECT_EQ(Num("return opened"), 1);
    EXPECT_FALSE(Bool("return counter:HandleEvent({ Type = 'ButtonPress', Modifiers = { Right = true } })"));
    EXPECT_EQ(Num("return opened"), 1);
    EXPECT_EQ(Num("return tips"), 1);
  }

  TEST_F(
    LuaFrameCounter,
    ItShowsWithTheLookAndThePanel
  )
  {
    Run("Frames(1, 0.01)");
    EXPECT_TRUE(Bool("return not number.hidden and counter.hits"));
    EXPECT_EQ(Num("return line.MapName.Right()"), Num("return counter.Left() - 4"));
    Run("look = false Frames(1, 0.01)");
    EXPECT_TRUE(Bool("return number.hidden and not counter.hits"));
    EXPECT_EQ(Num("return line.MapName.Right()"), 300 - 32) << "the name has FAF's room again";
    EXPECT_FALSE(Bool("return counter:HandleEvent(press)"));
    Run("number:Show() Frames(1, 0.01)"); // the panel's Show reaches every child
    EXPECT_TRUE(Bool("return number.hidden"));
    Run("look = true panel:Hide() Frames(1, 0.01)");
    EXPECT_TRUE(Bool("return number.hidden"));
    Run("panel:Show() Frames(1, 0.01)");
    EXPECT_FALSE(Bool("return number.hidden"));
  }
} // namespace
