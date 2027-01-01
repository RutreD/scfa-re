// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// FAF's key actions of the touch scheme Griff (data/scfa/modules/lua/ui/griff/griffkeys.lua): what a tap runs and which
// stand in the rail. FAF's controls and layout are stand-ins that take whatever is asked of them.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaGriffKeys : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        local StandIn = {}
        local function New() return setmetatable({}, StandIn) end
        StandIn.__index = New
        StandIn.__call = New

        -- FAF's actions, its Distribute orders, which takes the orders of the unit nearest the mouse, and the profile.
        actions = {
          spreadattack = {action = 'by the mouse'},
          select_air = {action = 'UI_SelectByCategory AIR'},
          select_land = {action = 'UI_SelectByCategory LAND'},
        }
        distribute = {DistributeOrders = function(clear)
          spread = (rawget(distribute, 'GetMouseWorldPos') or GetMouseWorldPos)()
          if broken then error('no such unit') end
        end}
        profile, saves = {}, 0
        -- FAF's command modes, as far as an action waits in one: a click on the map ends the mode, not as a cancel.
        modes = {ends = {}, mode = false, data = false}
        function modes.GetCommandMode() return {modes.mode, modes.data} end
        function modes.AddEndBehavior(behaviour) table.insert(modes.ends, behaviour) end
        function modes.StartCommandMode(mode, data)
          if modes.mode then modes.EndCommandMode(true) end
          modes.mode, modes.data = mode, data
        end
        function modes.EndCommandMode(isCancel)
          if modes.data then modes.data.isCancel = isCancel or false end
          for _, behaviour in modes.ends do behaviour(modes.mode, modes.data) end
          modes.mode, modes.data = false, false
        end
        hud = {Say = function(words) said = words end}
        local files = {
          ['/lua/ui/game/commandmode.lua'] = modes,
          ['/scfa/modules/lua/ui/griff/griffhud.lua'] = hud,
          ['/lua/keymap/keymapper.lua'] = {GetKeyActions = function() return actions end},
          ['/lua/ui/game/hotkeys/distribute-queue.lua'] = distribute,
          ['/lua/ui/controls/popups/popup.lua'] = {Popup = function() return popup end},
          ['/scfa/modules/lua/ui/uiscale.lua'] = {Fitted = function(width, height, build) return build() end},
          ['/lua/user/prefs.lua'] = {
            GetFromCurrentProfile = function(key) return profile[key] end,
            SetToCurrentProfile = function(key, value) profile[key] = value end,
          },
        }
        function import(name) return files[name] or New() end
        -- FAF's popup, as far as the panel closes it.
        popup = {closed = 0, OnClosed = function(self) self.closed = self.closed + 1 end}
        function popup:Close() self:OnClosed() end
        function GetFrame() return New() end
        function SavePreferences() saves = saves + 1 end
        function WARN(text) warned = text end
        function ConExecute(command) ran, ranInMode = command, modes.mode end
        function GetMouseWorldPos() return 'the last finger' end
        categories = {FACTORY = 'factories'}
        function EntityCategoryFilterOut(category, units) return units end
        function GetSelectedUnits() return selected end
        function Unit(place, orders)
          return {
            GetPosition = function() return place end,
            GetCommandQueue = function()
              local queue = {}
              for at = 1, orders do queue[at] = at end
              return queue
            end,
          }
        end
        function Names()
          local names = {}
          for _, action in Pinned() do table.insert(names, action[1]) end
          return table.concat(names, ' ')
        end)");
      const std::string path = std::string(SCFA_GRIFF_LUA_DIR) + "/griffkeys.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }
  };

  TEST_F(
    LuaGriffKeys,
    ATapRunsTheActionAsItsKeyDoes
  )
  {
    Run("Run('select_air')");
    EXPECT_EQ(Str("return ran"), "UI_SelectByCategory AIR");
  }

  /**
   * The mouse is where the last finger was, on the button itself.
   */
  TEST_F(
    LuaGriffKeys,
    SpreadAttackTakesTheOrdersOfTheUnitWithTheMost
  )
  {
    Run("selected = {Unit('near the button', 1), Unit('far', 3), Unit('further', 2)} Run('spreadattack')");
    EXPECT_EQ(Str("return spread"), "far");
    // FAF's own key G keeps the mouse's place, also after a failure here.
    EXPECT_TRUE(Bool("return rawget(distribute, 'GetMouseWorldPos') == nil"));
    Run("broken = true Run('spreadattack')");
    EXPECT_TRUE(Bool("return rawget(distribute, 'GetMouseWorldPos') == nil and warned ~= nil"));
    // Without orders, or a selection, FAF says that there is nothing to distribute.
    Run("broken = false selected = nil Run('spreadattack')");
    EXPECT_EQ(Str("return spread"), "the last finger");
  }

  TEST_F(
    LuaGriffKeys,
    ARestPutsAnActionInTheRailOrTakesItOutAndTheProfileKeepsThem
  )
  {
    EXPECT_EQ(Str("return Names()"), "spreadattack");
    EXPECT_TRUE(Bool("return Pin('select_land')"));
    EXPECT_TRUE(Bool("return Pin('select_air')"));
    EXPECT_EQ(Str("return Names()"), "spreadattack select_land select_air");
    EXPECT_FALSE(Bool("return Pin('spreadattack')"));
    EXPECT_EQ(Str("return Names()"), "select_land select_air");
    EXPECT_EQ(Num("return saves"), 3);
    // With all taken out the rail stays empty: the first ones are only for a profile that chose none yet.
    Run("Pin('select_land') Pin('select_air')");
    EXPECT_EQ(Str("return Names()"), "");
    // An action of the profile's that this FAF or the panel doesn't have is left out.
    Run("profile.scfa_griff_keys = {'select_air', 'gone', 'select_radars'}");
    EXPECT_EQ(Str("return Names()"), "select_air");
  }

  /**
   * Griff Enhanced: an action that acts where the mouse is runs at the next tap on the map, which FAF's ping mode
   * takes.
   */
  TEST_F(
    LuaGriffKeys,
    AnActionAtTheMouseWaitsForTheNextTap
  )
  {
    Run(R"(
      actions.copy_orders = {action = 'copy'}
      actions.cap = {action = 'cap'}
      Run('copy_orders'))");
    EXPECT_TRUE(Bool("return ran == nil and Waiting() == 'copy_orders'"));
    EXPECT_EQ(Str("return said"), "Tap the unit whose orders to copy");
    EXPECT_TRUE(Bool("return Tapped()"));
    EXPECT_TRUE(Bool("return ran == 'copy' and Waiting() == false"));
    EXPECT_TRUE(Bool("return ranInMode == false")) << "FAF's splits start a mode they find anew";
    // The next tap is FAF's again.
    EXPECT_FALSE(Bool("ran = nil return Tapped()"));
    // Two fingers' tap, the cross or an order armed put it away.
    Run("ran = nil Run('copy_orders') modes.EndCommandMode(true)");
    EXPECT_TRUE(Bool("return ran == nil and Waiting() == false"));
    // As does the button's second tap; another action takes its place.
    Run("Run('copy_orders') Run('copy_orders')");
    EXPECT_TRUE(Bool("return ran == nil and Waiting() == false"));
    Run("Run('copy_orders') Run('cap')");
    EXPECT_TRUE(Bool("return ran == nil and Waiting() == 'cap'"));
    Run("Tapped()");
    EXPECT_EQ(Str("return ran"), "cap");
    // A failure of FAF's is told in the log, and the next one works.
    Run("runs = ConExecute ConExecute = function() error('no unit') end Run('cap') Tapped() ConExecute = runs");
    EXPECT_TRUE(Bool("return warned ~= nil and string.find(warned, 'cap') ~= nil"));
    Run("Run('copy_orders') Tapped()");
    EXPECT_EQ(Str("return ran"), "copy");
    // FAF's own pings, and orders, are none of it, and their mode stays for the click.
    Run("ran = nil modes.StartCommandMode('ping', {pingLocation = true}) tapped = Tapped()");
    EXPECT_TRUE(Bool("return ran == nil and not tapped and Waiting() == false and modes.mode == 'ping'"));
    // An open draft with plans comes first (griff.lua): nothing waits, and nothing asks for a tap.
    Run("said = nil modes.StartCommandMode = function() end Run('copy_orders')");
    EXPECT_TRUE(Bool("return said == nil and Waiting() == false"));
  }

  /**
   * A right click, a mouse's click and a change of the selection end FAF's command mode as a click of a ping does, not
   * as a cancel: the action is the tap's alone, so none of them runs it.
   */
  TEST_F(
    LuaGriffKeys,
    AnyOtherEndOfItsModePutsAWaitingActionAway
  )
  {
    Run(R"(
      actions.copy_orders = {action = 'copy'}
      Run('copy_orders')
      modes.EndCommandMode())");
    EXPECT_TRUE(Bool("return ran == nil and Waiting() == false"));
    EXPECT_FALSE(Bool("return Tapped()"));
    EXPECT_TRUE(Bool("return ran == nil"));
  }

  /**
   * The column of those actions is Griff Enhanced's: plain Griff shows none of them in the rail either.
   */
  TEST_F(
    LuaGriffKeys,
    ActionsAtTheMouseAreGriffEnhancedsAlone
  )
  {
    Run("actions.copy_orders = {action = 'copy'} profile.scfa_griff_keys = {'copy_orders', 'select_air'}");
    EXPECT_EQ(Str("return Names()"), "select_air");
    Run("profile.options = {touch_scheme = 'griff'}");
    EXPECT_EQ(Str("return Names()"), "select_air");
    Run("profile.options.touch_scheme = 'griff_enhanced'");
    EXPECT_EQ(Str("return Names()"), "copy_orders select_air");
  }

  /**
   * FAF hides its UI while a mission's scene runs (griffhud.lua, Frame), and the panel lay over the prologue.
   */
  TEST_F(
    LuaGriffKeys,
    TheOpenPanelIsPutAwayOnce
  )
  {
    Run("Close()");
    EXPECT_EQ(Num("return popup.closed"), 0.0);
    Run("actions = {} Open(function() end) Close() Close()");
    EXPECT_EQ(Num("return popup.closed"), 1.0);
  }

  TEST_F(
    LuaGriffKeys,
    AFullRailTakesNoMore
  )
  {
    Run(R"(
      profile.scfa_griff_keys = {}
      for _, name in {'soft_stop', 'rename', 'suicide', 'select_all', 'select_naval', 'track_unit', 'cam_free'} do
        actions[name] = {action = name}
        Pin(name)
      end)");
    EXPECT_FALSE(Bool("return Pin('select_air')"));
    EXPECT_EQ(Str("return Names()"), "soft_stop rename suicide select_all select_naval track_unit cam_free");
  }
} // namespace
