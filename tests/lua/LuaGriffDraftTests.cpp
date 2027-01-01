// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The tick with Plus's + of the touch scheme Griff's draft (data/scfa/modules/lua/ui/griff/griff.lua): it shows while
// the plans it queues after what the builders do get built, which they are not behind an order that never ends, and
// stays while the builders finish their orders. FAF's controls are stand-ins that take whatever is asked of them; the
// HUD (griffhud.lua) is one that keeps whether each frame shows it.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaGriffDraft : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        local StandIn = {}
        function New() return setmetatable({}, StandIn) end
        StandIn.__index = New
        StandIn.__call = New

        -- A builder with the orders FAF's UI lists for it, by their types; how often they were asked.
        asked = 0
        function Unit(...)
          local unit = {queue = {}}
          for at = 1, arg.n do
            table.insert(unit.queue, {type = arg[at]})
          end
          function unit:GetCommandQueue()
            asked = asked + 1
            if self.failing then
              error('no orders')
            end
            return self.queue
          end
          return unit
        end
        selected = {}
        armed = {}
        function GetSelectedUnits() return selected end
        function EntityCategoryFilterDown(_, units) return units end
        categories = {}

        -- The controls Griff makes: what it does in a frame is their OnFrame.
        controls = {}
        local hud = setmetatable({
          Frame = function(opened, delta, anchors, hidden, queues) shows = queues end,
        }, StandIn)
        local files = {
          ['/lua/maui/group.lua'] = {
            Group = function()
              table.insert(controls, New())
              return controls[table.getn(controls)]
            end,
          },
          ['/scfa/modules/lua/ui/griff/griffhud.lua'] = hud,
          ['/lua/ui/game/gamemain.lua'] = {gameUIHidden = false},
          ['/lua/ui/game/commandmode.lua'] = setmetatable({GetCommandMode = function() return armed end}, StandIn),
        }
        function import(name) return files[name] or New() end
        -- Of what Griff warns, the queues' matters here: the rest comes from what the stand-ins lack.
        function WARN(text)
          if string.find(text, 'queues') then
            warned = text
          end
        end
        for _, name in {'Box', 'Frame', 'Escapes', 'Ended', 'Opened', 'Groups', 'Selection'} do
          _G['Griff_' .. name] = function() end
        end
        function Griff_Wanted() return true end
        plans = -1
        function Griff_DraftPlans() return plans end)");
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
        end)");
    }
  };

  /**
   * A plan queued behind an order that never ends is never built. An engineer's assist, FAF's Guard, ends for the order
   * behind it once it has nothing to help with; an idle builder builds the plans at once, with the tick as well.
   */
  TEST_F(
    LuaGriffDraft,
    PlansFollowOrdersThatEnd
  )
  {
    EXPECT_TRUE(Bool("return PlansCanFollow({Unit('BuildMobile')})"));
    EXPECT_TRUE(Bool("return PlansCanFollow({Unit('Reclaim', 'BuildMobile', 'Move')})"));
    EXPECT_TRUE(Bool("return PlansCanFollow({Unit()})"));
    EXPECT_TRUE(Bool("return PlansCanFollow({Unit('Guard')})")) << "an assist";
    EXPECT_FALSE(Bool("return PlansCanFollow({Unit('BuildMobile', 'Patrol')})"));
    EXPECT_FALSE(Bool("return PlansCanFollow({Unit('FormPatrol')})"));
    EXPECT_FALSE(Bool("return PlansCanFollow({Unit('AssistCommander')})")) << "a drone pod assisting its commander";
    EXPECT_FALSE(Bool("return PlansCanFollow({Unit('AssistCommander'), Unit('Patrol')})"));
    EXPECT_FALSE(Bool("return PlansCanFollow({})")) << "no builder";
    // A unit without a queue, for which FAF's GetCommandQueue gives nil.
    EXPECT_TRUE(Bool("local unit = Unit() unit.queue = nil return PlansCanFollow({unit})"));
    EXPECT_TRUE(Bool("return PlansCanFollow({Unit('Patrol'), Unit('Repair')})")) << "one builder gets to them";
  }

  /**
   * A mode that takes the next click on the map, an order's or a ping's, which the key actions wait in too: the draft
   * would take the tap in its place.
   */
  TEST_F(
    LuaGriffDraft,
    ADraftWithPlansComesBeforeAModeThatTakesTheNextTap
  )
  {
    Run(R"(
      import('/lua/ui/game/commandmode.lua').EndCommandMode = function(isCancel) cancelled = isCancel end
      function Griff_DraftRefused() refused = true end
      function Griff_DraftEnd() ended = true end
      function Arm(mode, count)
        cancelled, refused, ended, plans = nil, nil, nil, count
        ModeWhileDrafting(mode, {})
      end)");
    for (const char* const mode : {"order", "ping"}) {
      Run(("Arm('" + std::string(mode) + "', 2)").c_str());
      EXPECT_TRUE(Bool("return cancelled == true and refused == true and ended == nil")) << mode;
      Run(("Arm('" + std::string(mode) + "', 0)").c_str());
      EXPECT_TRUE(Bool("return cancelled == nil and refused == nil and ended == true")) << mode << ", an empty draft";
      Run(("Arm('" + std::string(mode) + "', -1)").c_str());
      EXPECT_TRUE(Bool("return cancelled == nil and refused == nil and ended == nil")) << mode << ", no draft";
    }
    Run("Arm('build', 2)");
    EXPECT_TRUE(Bool("return cancelled == nil and refused == nil and ended == nil")) << "the draft's own";
  }

  TEST_F(
    LuaGriffDraft,
    TheTickWithPlusShowsWhileThePlansItQueuesGetBuilt
  )
  {
    Run("selected = {Unit('BuildMobile')} Frame()");
    EXPECT_FALSE(Bool("return shows")) << "no draft";
    Run("plans = 0 Frame()");
    EXPECT_TRUE(Bool("return shows")) << "from the draft's first frame";
    Run("selected[1].queue = {{type = 'Guard'}} Frame() Frame() Frame()");
    EXPECT_TRUE(Bool("return shows")) << "the builder went to assist";
    Run("selected[1].queue = {{type = 'Patrol'}} Frame() Frame() Frame()");
    EXPECT_FALSE(Bool("return shows")) << "the builder went to patrol";
    Run("selected[1].queue = {{type = 'BuildMobile'}} Frame() Frame() Frame()");
    EXPECT_TRUE(Bool("return shows"));
    // Seen on the emulator: the commander finished its building as the finger came down on the button, which went, and
    // the tap planned a building where it had stood.
    Run("selected[1].queue = {} Frame() Frame() Frame()");
    EXPECT_TRUE(Bool("return shows")) << "the builder finished its orders";
    Run("plans = -1 Frame()");
    EXPECT_FALSE(Bool("return shows")) << "the draft ended";
  }

  /**
   * GetCommandQueue makes a table of each unit's orders: the frame asks a few times a second, not at each frame.
   */
  TEST_F(
    LuaGriffDraft,
    TheBuildersOrdersAreAskedAFewTimesASecond
  )
  {
    Run("selected = {Unit('BuildMobile')} plans = 0 for _ = 1, 10 do Frame() end");
    EXPECT_GE(Num("return asked"), 2);
    EXPECT_LE(Num("return asked"), 5);
  }

  /**
   * Orders that fail to be read cost the tick with Plus alone, as each of Griff's pieces: the HUD still has its frames.
   */
  TEST_F(
    LuaGriffDraft,
    OrdersThatFailToBeReadCostTheTickWithPlusAlone
  )
  {
    Run("selected = {Unit('BuildMobile')} selected[1].failing = true plans = 0 Frame()");
    EXPECT_TRUE(Bool("return warned ~= nil and string.find(warned, 'no orders') ~= nil"))
      << Str("return tostring(warned)");
    EXPECT_FALSE(Bool("return shows"));
    Run("shows = nil asked = 0 selected[1].failing = false Frame() Frame() Frame()");
    EXPECT_TRUE(Bool("return shows == false"));
    EXPECT_EQ(Num("return asked"), 0);
  }

  /**
   * Griff Enhanced: beside what FAF's cursor counts as on it (moho::UI_SetCursorPull; Griff.cpp kPullsEnemies 1,
   * kPullsWrecks 2), by the orders FAF offers the selection, or by the one armed.
   */
  TEST_F(
    LuaGriffDraft,
    WhatPullsTheCursorGoesByTheOrder
  )
  {
    Run(R"(
      categories = {MOBILE = 'mobile'}
      function EntityCategoryFilterDown(_, units) return factories and {} or units end
      function table.empty(all) return next(all) == nil end
      function GetUnitCommandData() return offered, {}, {} end
      function Griff_Answer(number) answer = number end
      function PullsWith(...)
        offered = arg
        Pulls()
        return answer
      end
      selected = {Unit()})");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Move', 'RULEUCC_Attack', 'RULEUCC_Patrol')"), 1) << "troops";
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Move', 'RULEUCC_Reclaim', 'RULEUCC_Repair')"), 2) << "engineers";
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack', 'RULEUCC_Reclaim')"), 3) << "the commander";
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Move', 'RULEUCC_Transport')"), 0);
    Run("armed = {'order', {name = 'RULEUCC_Reclaim'}}");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack', 'RULEUCC_Reclaim')"), 2) << "the armed order alone";
    Run("armed = {'order', {name = 'RULEUCC_Move'}}");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack', 'RULEUCC_Reclaim')"), 0);
    Run("armed = {'build', {name = 'ueb1101'}}");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack', 'RULEUCC_Reclaim')"), 0);
    Run("armed = {} factories = true");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack')"), 0) << "a rally point stays where the finger is";
    Run("factories = false selected = nil");
    EXPECT_EQ(Num("return PullsWith('RULEUCC_Attack')"), 0) << "nothing selected";
  }
} // namespace
