// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What FAF's tooltips say to a touch screen (data/scfa/modules/lua/ui/core/touchtips.lua, and the end of the hook
// data/scfa/lua/ui/game/tooltip.lua): that one shows, and whether its control's right click does something of its own.
// The engine appends the hook to FAF's file, so the test runs a stand-in for it with the hook after it.

#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/TouchMouse.h"
#include "platform/PlatformDefines.h"

namespace
{
  std::string Text(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  int ReadsRightButton(
    lua_State* const lua
  )
  {
    lua_pushboolean(lua, moho::touch::mouse::ReadsRightButton(lua, 1) ? 1 : 0);
    return 1;
  }

  class LuaTouchTips : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        said = 'nothing yet'
        function Touch_TipShown(shown, rightClicks)
          said = (shown and 'a tip' or 'none') .. (rightClicks and ', right clicks' or '')
        end)");
      state.GetGlobals().Register("Touch_ReadsRightButton", ReadsRightButton, 0);
      Run(Text(std::string(SCFA_HOOK_LUA_DIR) + "/../modules/lua/ui/core/touchtips.lua"));
      // FAF's tooltip.lua, as far as its hover tooltips go through the functions the hook takes.
      Run(
        R"(
        local touchtips = {ShowsAsItFadesIn = ShowsAsItFadesIn, RightClicks = RightClicks}
        function import(name)
          return name == '/scfa/modules/lua/ui/core/touchtips.lua' and touchtips or {}
        end
        local function Tip()
          local tip = nextTip or {}
          tip.SetPlacement = function(self, scale, x, y) placed = scale .. ' ' .. x .. ' ' .. y end
          for key, value in {
            OnDestroy = function(self) end,
            Destroy = function(self) self:OnDestroy() end,
            SetAlpha = function(self, alpha, children) self.drawn = {alpha, children} end,
          } do
            tip[key] = value
          end
          return tip
        end
        local mouseoverDisplay = false
        off = false
        function IsDestroyed(control) return control.gone or false end
        function CreateToolTip(parent, text) return Tip() end
        function CreateExtendedToolTip(parent, text, desc) return Tip() end
        function DestroyMouseoverDisplay()
          if mouseoverDisplay then mouseoverDisplay:Destroy() end
          mouseoverDisplay = false
        end
        function CreateMouseoverDisplay(parent, ID, delay, extended, width)
          DestroyMouseoverDisplay()
          if off then return end
          widthSeen = width
          mouseoverDisplay = extended and CreateExtendedToolTip(parent, ID, '') or CreateToolTip(parent, ID)
          mouseoverDisplay:SetAlpha(0, true)
        end
        -- A frame of the tooltip's: FAF draws nothing of it until the options' delay is over, then fades it in.
        function Frame(alpha)
          mouseoverDisplay:SetAlpha(alpha, true)
          return mouseoverDisplay.drawn[1] == alpha and mouseoverDisplay.drawn[2] == true
        end
        )" +
        Text(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/tooltip.lua")
      );
    }

    /**
     * What the engine heard as the tooltip `key` of `control`, Lua values, came.
     */
    std::string Said(
      const std::string& key,
      const std::string& control = "{}"
    )
    {
      Run("CreateMouseoverDisplay(" + control + ", " + key + ", nil, true) if not off then Frame(0.1) end");
      return Str("return said");
    }
  };
} // namespace

TEST_F(
  LuaTouchTips,
  ATooltipSaysWhenItShowsAndGoes
)
{
  EXPECT_EQ(Said("'stop'"), "a tip");
  Run("DestroyMouseoverDisplay()");
  EXPECT_EQ(Str("return said"), "none");
  // FAF's option without tooltips makes none.
  Run("off = true said = 'nothing'");
  EXPECT_EQ(Said("'stop'"), "nothing");
}

/**
 * The options' delay (tooltip_delay) is one of FAF's: until it is over the tooltip is there and nothing of it is drawn,
 * so a finger reads nothing yet.
 */
TEST_F(
  LuaTouchTips,
  ATooltipShowsFromTheFirstFrameThatDrawsIt
)
{
  Run("CreateMouseoverDisplay({}, 'stop', nil, true)");
  EXPECT_TRUE(Bool("return Frame(0)"));
  EXPECT_EQ(Str("return said"), "nothing yet");
  // One that went before said nothing at all.
  Run("DestroyMouseoverDisplay()");
  EXPECT_EQ(Str("return said"), "nothing yet");

  Run("CreateMouseoverDisplay({}, 'overcharge', nil, true)");
  EXPECT_TRUE(Bool("return Frame(0) and Frame(0.1)"));
  EXPECT_EQ(Str("return said"), "a tip, right clicks");
  // It says so once, and FAF's fade goes on.
  Run("said = 'nothing more'");
  EXPECT_TRUE(Bool("return Frame(0.5) and Frame(1)"));
  EXPECT_EQ(Str("return said"), "nothing more");
  Run("DestroyMouseoverDisplay()");
  EXPECT_EQ(Str("return said"), "none");
}

TEST_F(
  LuaTouchTips,
  AControlWithARightClickOfItsOwnSaysSo
)
{
  EXPECT_EQ(Said("'overcharge'"), "a tip, right clicks");
  // The next tooltip is another control's.
  EXPECT_EQ(Said("'move'"), "a tip");
  // An order in its automatic mode has a tooltip of its own.
  EXPECT_EQ(Said("'overcharge_auto'"), "a tip, right clicks");
  EXPECT_EQ(Said("'build_tactical_auto'"), "a tip, right clicks");
  Run("DestroyMouseoverDisplay()");
  EXPECT_EQ(Str("return said"), "none");
  // The lobby's and the options' tooltips can be texts of their own.
  EXPECT_EQ(Said("{text = 'overcharge', body = ''}"), "a tip");
  EXPECT_EQ(Said("{text = '<LOC uiunitmanager_18>Another text', body = ''}"), "a tip");
  // The Mods Manager's star clears the favourites by a right click, and its text has no key.
  EXPECT_EQ(Said("{text = '<LOC uiunitmanager_20>Activate Favorite Mods', body = ''}"), "a tip, right clicks");
}

/**
 * Its tooltips are the units' descriptions, which are no keys: what the button holds says it.
 */
TEST_F(
  LuaTouchTips,
  TheConstructionPanelsUnitsHaveARightClickOfTheirOwn
)
{
  for (const char* const type : {"item", "queuestack", "unitstack", "templates"}) {
    EXPECT_EQ(Said("'Light Assault Bot'", "{Data = {type = '" + std::string(type) + "'}}"), "a tip, right clicks")
      << type;
  }
  // An enhancement's right click orders it as its left one does, and an attached unit's does nothing.
  for (const char* const type : {"enhancement", "attachedunit"}) {
    EXPECT_EQ(Said("'Light Assault Bot'", "{Data = {type = '" + std::string(type) + "'}}"), "a tip") << type;
    // Also with the handler that all of them share, which reads the right button for the others.
    EXPECT_EQ(
      Said(
        "'Teleporter'", "{Data = {type = '" + std::string(type) + "'}, OnClick = function(_, m) return m.Right end}"
      ),
      "a tip"
    ) << type;
  }
  // Another control's Data is its own affair.
  EXPECT_EQ(Said("'stop'", "{Data = 5}"), "a tip");
}

/**
 * A mod's controls are in no list: what their handler of a click reads says it, wherever the control has it.
 */
TEST_F(
  LuaTouchTips,
  AModsControlKeepsTheRightClickItsHandlerReads
)
{
  Run(R"(
    local given, asked = {}, {}
    -- As a score board's: a left click gives the ally mass, a right click asks for it.
    function Share(control, event)
      if event.Type == 'ButtonPress' then
        if event.Modifiers.Left then
          table.insert(given, control)
        elseif event.Modifiers.Right then
          table.insert(asked, control)
        end
        return true
      end
    end
    function Buy(button, modifiers) if modifiers.Right then given = {} end end
    -- These have no right click: one that takes any button, and one that closes a list at a click beside it.
    function Take(control, event) if event.Type == 'ButtonPress' then table.insert(given, control) end end
    function Open(button, modifiers)
      given.close = function(event) return event.x > button.Right() end
    end)");
  const std::string tip = "{text = '', body = 'By right click requests mass'}";
  EXPECT_EQ(Said(tip, "{HandleEvent = Share}"), "a tip, right clicks");
  // FAF's AddControlTooltip puts a handler of its own before the control's.
  EXPECT_EQ(Said(tip, "{HandleEvent = function() end, oldHandleEvent = Share}"), "a tip, right clicks");
  EXPECT_EQ(Said("'Jump'", "{HandleEvent = Take, OnClick = Buy}"), "a tip, right clicks");
  // A tooltip the mod makes and fades in by itself.
  Run("DestroyMouseoverDisplay() own = CreateExtendedToolTip({HandleEvent = Share}, 'Upgrades', '')");
  Run("own:SetAlpha(0.1, true)");
  EXPECT_EQ(Str("return said"), "a tip, right clicks");
  Run("own:Destroy()");
  EXPECT_EQ(Str("return said"), "none");

  for (const char* const control : {
         "{}", "{HandleEvent = Take}", "{HandleEvent = Take, OnClick = Open}", "{HandleEvent = print, OnClick = 'none'}"
       }) {
    EXPECT_EQ(Said(tip, control), "a tip") << control;
  }
}

/**
 * They make their tooltip without the function the others go through.
 */
TEST_F(
  LuaTouchTips,
  AnAvatarHasItsTooltipsKeyItself
)
{
  Run("CreateMouseoverDisplay({}, 'stop') DestroyMouseoverDisplay()");
  Run("tip = CreateExtendedToolTip({tooltipKey = 'mfd_idle_engineer'}, 'Idle engineers', '') tip:SetAlpha(0.1, true)");
  EXPECT_EQ(Str("return said"), "a tip, right clicks");
  Run("tip:Destroy() CreateExtendedToolTip({}, 'Reclaim', ''):SetAlpha(0.1, true)");
  EXPECT_EQ(Str("return said"), "a tip");
}

TEST_F(
  LuaTouchTips,
  FafGetsEveryArgumentOfItsTooltip
)
{
  Run("CreateMouseoverDisplay({}, 'stop', nil, true, 320)");
  EXPECT_EQ(Num("return widthSeen"), 320);
}

/**
 * A tooltip hangs in what it is of, so it goes with a panel that the player put elsewhere (hud/places.lua): FAF laid it
 * out for the panel's old place, and it is brought back into the window.
 */
TEST_F(
  LuaTouchTips,
  ATooltipOfAMovedPanelStaysInTheWindow
)
{
  Run(R"(
    function GetFrame() return { Width = function() return 1600 end, Height = function() return 900 end } end
    -- A control laid out at `at` and drawn at `scale`, `x`, `y`.
    function Placed(at, scale, x, y)
      local control = { at = at }
      function control.Left() return at[1] end
      function control.Top() return at[2] end
      function control.Right() return at[3] end
      function control.Bottom() return at[4] end
      function control:GetScreenRect() return at[1] * scale + x, at[2] * scale + y, at[3] * scale + x, at[4] * scale + y end
      return control
    end
    -- FAF's tooltip stands over its control, 100 wide and 40 high.
    function Place(scale, x, y)
      placed = 'as laid out'
      parent = Placed({ 200, 800, 240, 840 }, scale, x, y)
      nextTip = Placed({ 170, 760, 270, 800 }, scale, x, y)
      CreateMouseoverDisplay(parent, 'stop')
      return placed
    end
    )");
  EXPECT_EQ(Str("return Place(1, 0, 0)"), "as laid out");
  EXPECT_EQ(Str("return Place(1, 300, -300)"), "as laid out") << "it is inside there";
  // the panel at the top edge: no room over it, so under it
  EXPECT_EQ(Str("return Place(1, 0, -800)"), "1 0 90");
  // at the right edge, twice as large: as far in as it has to, in the layout's pixels
  EXPECT_EQ(Str("return Place(2, 1160, -900)"), "1 -50 0");
}

#if SCFA_PLATFORM_WINDOWS
/**
 * A UI whose controls went without a word leaves no tip behind, which every rest in the next one would only read.
 */
TEST_F(
  LuaTouchTips,
  ANewUiStartsWithoutATip
)
{
  Run("function import(path) return {SetupUI = function() end} end");
  moho::touch::mouse::TipShown(true, false, 1000);
  ASSERT_TRUE(moho::touch::mouse::RestReadsTip());

  moho::CUIManager manager;
  auto* const previous = std::exchange(moho::g_UIManager, &manager);
  const bool switched = manager.SetNewLuaState(&state);
  moho::g_UIManager = previous;
  EXPECT_TRUE(switched);
  EXPECT_FALSE(moho::touch::mouse::RestReadsTip());
  manager.ClearFrames();
}
#endif
