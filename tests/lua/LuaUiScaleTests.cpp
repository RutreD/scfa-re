// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Run the launcher's and game's scale transitions without a window.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaUiScale : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      module = TextOf("/../uiscale.lua");
      Run(R"(
        profile = 1
        options = { ui_scale = 1.25, ui_scale_auto = false }
        active = false
        function SessionIsActive() return active end
        function GetNumRootFrames() return 0 end
        function LOG() end
        others = {} -- what a profile has beside its options
        threads = {}
        function ForkThread(callback) table.insert(threads, callback) end
        function WaitSeconds() end
        battleOwnsScreen = false
        leaves = {}
        optionsDialog = {}
        inBattle, battleLoading, launcherRebuilds = false, false, 0
        -- LayoutHelpers.ScaleNumber rounds down after applying the layout scale.
        function PointSize(points) return math.floor(layout * FontSize(points)) end
        function import(path)
          if path == '/lua/user/prefs.lua' then
            return {
              GetCurrentProfile = function() return profile and others end,
              GetFromCurrentProfile = function(key)
                if key == 'options' then return profile and options end
                return others[key]
              end,
              SetToCurrentProfile = function(key, value)
                if key == 'options' then options = value else others[key] = value end
              end,
            }
          elseif path == '/scfa/modules/lua/ui/launcher/battle.lua' then
            return {
              Leave = function(page)
                table.insert(leaves, page)
                return battleOwnsScreen
              end,
              InBattle = function() return inBattle end,
              Loading = function() return battleLoading end,
              RebuildLauncher = function()
                launcherRebuilds = launcherRebuilds + 1
                return inBattle
              end,
            }
          elseif path == '/scfa/modules/lua/ui/launcher/launcher.lua' then
            return { Current = function() return launcher end }
          elseif path == '/lua/maui/layouthelpers.lua' then
            return {
              GetPixelScaleFactor = function() return layout end,
              ScaleNumber = function(number) return math.floor(number * layout) end,
              SetPixelScaleFactor = function(value) layout = value end,
            }
          elseif path == '/lua/ui/dialogs/hotstats.lua' then
            return { SetPixelScaleFactor = function(value) charts = value end }
          elseif path == '/lua/ui/dialogs/options.lua' then
            return optionsDialog
          end
          return {}
        end
      )");
      Start();
    }

    /**
     * The Lua file at `path` from the launcher's folder.
     */
    static std::string TextOf(
      const std::string& path
    )
    {
      std::ifstream in(SCFA_LAUNCHER_LUA_DIR + path, std::ios::binary);
      EXPECT_TRUE(in.good()) << path;
      return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    /**
     * The Lua file at `path` from the hook folder (data/scfa/lua).
     */
    static std::string HookTextOf(
      const std::string& path
    )
    {
      std::ifstream in(SCFA_HOOK_LUA_DIR + path, std::ios::binary);
      EXPECT_TRUE(in.good()) << path;
      return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    /**
     * Loads the module anew, as the game's start does.
     */
    void Start()
    {
      Run(module);
      Run("layout = StartupScale()");
    }

    std::string module;
  };

  /**
   * A window of 2316 by 1080 pixels on a phone that draws everything at 2.8125 of its size, and one of 3088 by 1440 at
   * 3.75: the same glass, sharper.
   */
  constexpr const char* kPhone = R"(
    function Touch_Screen() return true end
    function Window(wide, high, display)
      function GetFrame() return { Width = function() return wide end, Height = function() return high end } end
      function GetDisplayScale() return display end
    end
    Window(2316, 1080, 2.8125)
    options = {}
  )";

  constexpr const char* kControls = R"(
    -- A control with a computed width of 100 units, as FAF's LayoutHelpers make it: slot 4 is the function.
    function Control(children)
      local width = { [4] = function() return 100 * layout end }
      function width:SetFunction(compute) self[4] = compute end
      local control = { Width = width, children = children or {} }
      function control:IsHidden() return self.hidden == true end
      function control:ApplyFunction(call)
        call(self)
        for _, child in self.children do child:ApplyFunction(call) end
      end
      return control
    end
    function Width(control) return rawget(control, 'Width')[4]() end
  )";

  TEST_F(
    LuaUiScale,
    WheelOnTabletUsesOnlyAutomaticMatchScale
  )
  {
    Run(kPhone);
    Run(R"(
      Window(2560, 1536, 1.875)
      options.touch_scheme='griff_radial'
      function Touch_SetHud(value) hud=value end
    )");
    Start();
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.75);
    EXPECT_EQ(Num("return hud"), 1.75);
    EXPECT_EQ(Num("return options.ui_scale"), 1.25);
    Run("options.touch_scheme='griff_enhanced' BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.25);
    Run("options.touch_scheme='griff_radial' options.ui_scale_auto=false BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.25);
  }

  TEST_F(
    LuaUiScale,
    ExistingProfileInheritsTheOldScaleOnlyOnce
  )
  {
    EXPECT_EQ(Num("return options.menu_scale"), 1.25);
    EXPECT_EQ(Num("return PointSize(16)"), 20);
    Run("options.ui_scale = 1");
    EXPECT_EQ(Num("return StartupScale()"), 1.25);
    Run("active = true");
    EXPECT_EQ(Num("return StartupScale()"), 1);
  }

  TEST_F(
    LuaUiScale,
    BackgroundBattleUsesMenuTextAndMatchRestoresHudEvenAtTheSameLayoutScale
  )
  {
    Run("active = true options.menu_text_scale = 1.5 BeginScreen(true)");
    EXPECT_EQ(Num("return PointSize(14)"), 21);
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return PointSize(14)"), 17);
    Run("BeginScreen(true)");
    EXPECT_EQ(Num("return PointSize(14)"), 21);
  }

  TEST_F(
    LuaUiScale,
    MenuTextFitsTheRowsAndCanFollowTheLayoutAgain
  )
  {
    Run("options.menu_scale = 1 options.menu_text_scale = 2 BeginScreen(true)");
    EXPECT_EQ(Num("return PointSize(14)"), 21);
    Run("options.menu_text_scale = 0 BeginScreen(true)");
    EXPECT_EQ(Num("return PointSize(14)"), 14);
    // A hand-edited profile: values that aren't numbers count as unset.
    Run("options.menu_scale = 'big' options.menu_text_scale = 'x' BeginScreen(true)");
    EXPECT_EQ(Num("return layout"), 1.25);
    EXPECT_EQ(Num("return PointSize(14)"), 17);
    EXPECT_EQ(Num("return options.ui_scale"), 1.25);
  }

  /**
   * The options dialog calls the `set` of both pre-game sizes when Apply is pressed: one rebuild follows, a frame
   * later, and none at startup or in a match; over a loading or running background battle the scale applies in place
   * without leaving the battle.
   */
  TEST_F(
    LuaUiScale,
    AChosenMenuSizeAppliesOnceAndOnlyInTheMenus
  )
  {
    Run("OnMenuChosen('menu_scale', 1.5, true)");
    EXPECT_EQ(Num("return table.getn(threads)"), 0.0);
    Run("BeginScreen(false) OnMenuChosen('menu_scale', 1.5)");
    EXPECT_EQ(Num("return table.getn(threads)"), 0.0);

    Run("BeginScreen(true) options.menu_scale = 1.5");
    Run("OnMenuChosen('menu_scale', 1.5) OnMenuChosen('menu_text_scale', 0)");
    EXPECT_EQ(Num("return table.getn(threads)"), 1.0);
    Run("threads[1]()");
    EXPECT_EQ(Str("return table.concat(leaves, ',')"), "");
    EXPECT_EQ(Num("return layout"), 1.5);
    EXPECT_EQ(Num("return launcherRebuilds"), 0.0);

    // Over a running background battle the launcher rebuilds in place without calling Battle.Leave.
    Run("threads = {} active = true inBattle = true options.menu_scale = 1 OnMenuChosen('menu_scale', 1) threads[1]()");
    EXPECT_EQ(Str("return table.concat(leaves, ',')"), "");
    EXPECT_EQ(Num("return layout"), 1.0);
    EXPECT_EQ(Num("return launcherRebuilds"), 1.0);

    // While the background battle is still loading the new scale is saved without tearing down the load.
    Run(
      "threads = {} active = false inBattle = false battleLoading = true launcherRebuilds = 0 "
      "options.menu_scale = 1.25 OnMenuChosen('menu_scale', 1.25) threads[1]()"
    );
    EXPECT_EQ(Str("return table.concat(leaves, ',')"), "");
    EXPECT_EQ(Num("return layout"), 1.25);
    EXPECT_EQ(Num("return launcherRebuilds"), 0.0);
  }

  TEST_F(
    LuaUiScale,
    APhonesFirstStartGetsItsSystemsScaleHoweverSharpItsScreenIs
  )
  {
    Run(kPhone);
    Start();
    // The profile keeps the step nearest the display's scale, the layout takes the largest the window has room for.
    EXPECT_EQ(Num("return options.menu_scale"), 3);
    EXPECT_EQ(Num("return layout"), 2.5);
    Run("options = {} Window(3088, 1440, 3.75)");
    Start();
    EXPECT_EQ(Num("return layout"), 3.5);
    // Without a touch screen the steps are FAF's, up to 200 %.
    Run("options = {} function Touch_Screen() return false end");
    Start();
    EXPECT_EQ(Num("return layout"), 2);
  }

  /**
   * A first start has no profile until the launcher's page has made one: nothing can be kept yet, and the page is
   * already as large as the player will find it afterwards.
   */
  TEST_F(
    LuaUiScale,
    BeforeAProfileTheDisplayDecidesAndTheNewProfileKeepsIt
  )
  {
    Run(kPhone);
    Run("profile = nil");
    Start();
    EXPECT_EQ(Num("return layout"), 2.5);
    EXPECT_TRUE(Bool("return options.ui_scale == nil"));
    Run("profile = 1 Seed()");
    EXPECT_EQ(Num("return options.ui_scale"), 1.75)
      << "two thirds of the display's 2.8125, the lower of two steps as near";
    EXPECT_EQ(Num("return options.menu_scale"), 3);
    EXPECT_TRUE(Bool("return options.ui_scale_auto"));
    // What the player chose since stays.
    Run("options.menu_scale = 2 options.ui_scale_auto = false options.ui_scale = 1.5 Seed()");
    EXPECT_EQ(Num("return options.menu_scale"), 2);
    EXPECT_EQ(Num("return options.ui_scale"), 1.5);
  }

  /**
   * FAF's panels covered most of a phone's map at the scale its menus have.
   */
  TEST_F(
    LuaUiScale,
    ATouchScreensMatchIsAtTwoThirdsOfTheMenusScale
  )
  {
    Run(kPhone);
    Run("Window(1544, 720, 1.875)");
    Start();
    EXPECT_EQ(Num("return layout"), 1.75);
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.25);
    EXPECT_EQ(Num("return options.ui_scale"), 1.25);
    // The same glass, drawn twice as fine.
    Run("options = {} Window(3088, 1440, 3.75)");
    Start();
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 2.5);
    // A screen of another sharpness, and the player's own choice, which stays.
    Run("OnDisplayScaleChanged(1.875)");
    EXPECT_EQ(Num("return layout"), 1.25);
    Run("options.ui_scale = 2 OnChosen(2) threads[table.getn(threads)]()");
    EXPECT_EQ(Num("return layout"), 2);
    EXPECT_FALSE(Bool("return options.ui_scale_auto"));
    // With a mouse the match has the display's scale, as the menus.
    Run("options = {} function Touch_Screen() return false end Window(3840, 2160, 1.5)");
    Start();
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.5);
    EXPECT_EQ(Num("return options.menu_scale"), 1.5);
  }

  /**
   * A phone's profile from before the match had a scale of its own followed the display at the menus' scale: the next
   * start gives the match two thirds of it and leaves the menus as they were.
   */
  TEST_F(
    LuaUiScale,
    APhonesProfileThatFollowsTheDisplayTakesTheMatchsScaleAtTheNextStart
  )
  {
    Run(kPhone);
    Run("options = { ui_scale = 3, menu_scale = 3, ui_scale_auto = true }");
    Start();
    Run("Seed()");
    EXPECT_EQ(Num("return options.ui_scale"), 1.75);
    EXPECT_EQ(Num("return options.menu_scale"), 3);
    EXPECT_TRUE(Bool("return options.ui_scale_auto"));
    // 1080 lines at 1.75 are 617 of FAF's pixels: not a low window (the campaign speaker's hook asks for touch too).
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1.75);
  }

  TEST_F(
    LuaUiScale,
    TheScoreScreenGetsAScaleThatFitsItAndTheNextScreenTheChosenOne
  )
  {
    Run(kPhone);
    Start();
    Run("BeginScreen(false) BeginScore()");
    EXPECT_FLOAT_EQ(Num("return layout"), 1080.0 / 768.0);
    EXPECT_TRUE(Bool("return charts == layout"));
    Run("BeginScreen(true)");
    EXPECT_EQ(Num("return layout"), 2.5);
    // A window with room for it keeps the player's scale.
    Run("Window(3840, 2160, 2) options.ui_scale = 2 BeginScreen(false) BeginScore()");
    EXPECT_EQ(Num("return layout"), 2);
  }

  /**
   * FAF's dialogs with one layout for every window are laid out at the scale that fits and keep it, whatever is worked
   * out later and whatever scale the interface has then.
   */
  TEST_F(
    LuaUiScale,
    ADialogLargerThanTheWindowIsLaidOutToFitAndStaysSo
  )
  {
    Run(kPhone);
    Run(kControls);
    Start();
    Run("button = Control() dialog = Fitted(800, 600, function() built = layout return Control({ button }) end)");
    EXPECT_FLOAT_EQ(Num("return built"), 1.8);
    EXPECT_EQ(Num("return layout"), 2.5);
    EXPECT_EQ(Num("return Width(dialog)"), 180);
    EXPECT_EQ(Num("return Width(button)"), 180);
    Run("layout = 1");
    EXPECT_EQ(Num("return Width(button)"), 180);

    // What FAF adds to it a frame later gets the same scale.
    Run("AddFitted(dialog, function() late = Control() table.insert(dialog.children, late) end)");
    EXPECT_EQ(Num("return Width(late)"), 180);

    // With room for it, and in a dialog that had it, the interface's scale stays.
    Run("layout = 2 roomy = Fitted(400, 300, function() return Control() end)");
    Run("AddFitted(roomy, function() table.insert(roomy.children, Control()) end)");
    EXPECT_EQ(Num("return Width(roomy)"), 200);
    EXPECT_EQ(Num("return Width(roomy.children[1])"), 200);
  }

  /**
   * The orders panel has one grid for the whole match. Its items kept the old scale's size, so at a smaller one the
   * second row, Overcharge among it, no longer fitted.
   */
  TEST_F(
    LuaUiScale,
    AGridShowsAsManyItemsAtASmallerScale
  )
  {
    Run(kControls);
    Run("options.ui_scale = 1.5 BeginScreen(false)");
    // What FAF's grid.lua does with the items' size, and the hook after it.
    Run(R"(
      ScaleNumber = import('/lua/maui/layouthelpers.lua').ScaleNumber
      Grid = {
        __init = function(self, parent, width, height)
          self._itemWidth, self._itemHeight = ScaleNumber(width), ScaleNumber(height)
        end,
        EndBatch = function(self) self.shown = math.floor(Width(self) / self._itemWidth) end,
      }
    )");
    Run(TextOf("/../../../../lua/maui/grid.lua"));
    Run(R"(
      grid = Control()
      for name, method in Grid do grid[name] = method end
      grid:__init(nil, 50, 50)
      grid:EndBatch()
    )");
    EXPECT_EQ(Num("return grid.shown"), 2);

    Run("function GetNumRootFrames() return 1 end function GetFrame() return Control({ grid }) end");
    Run("options.ui_scale = 1.25 Apply(1.25)");
    EXPECT_EQ(Num("return layout"), 1.25);
    EXPECT_EQ(Num("return grid._itemWidth"), 62);
    EXPECT_EQ(Num("return grid.shown"), 2);
  }

  /**
   * A grid of a fixed size keeps how many items fit cached, and a hidden grid's items would draw over its hidden panel.
   */
  TEST_F(
    LuaUiScale,
    AFixedSizeGridCountsItsItemsAgainAndAHiddenOneIsLaidOutWhenShown
  )
  {
    Run(kControls);
    Run("options.ui_scale = 1.5 BeginScreen(false)");
    // FAF's grid.lua as far as the count goes: lazy vars that work it out when set and then tell OnDirty, which lays
    // the items out.
    Run(R"(
      ScaleNumber = import('/lua/maui/layouthelpers.lua').ScaleNumber
      function Cached(compute)
        local var = {}
        function var:Set(f)
          self.value = f()
          if self.OnDirty then self:OnDirty() end
        end
        var:Set(compute)
        return var
      end
      Grid = {
        __init = function(self, parent, width, height)
          self._itemWidth, self._itemHeight = ScaleNumber(width), ScaleNumber(height)
          self._visible = {
            Horz = Cached(function() return math.floor(self.Width() / self._itemWidth) end),
            Vert = Cached(function() return math.floor(self.Height() / self._itemHeight) end),
          }
          self._visible.Horz.OnDirty = function() self.laidOut = (self.laidOut or 0) + 1 end
        end,
        EndBatch = function(self) self.shown = self._visible.Horz.value end,
      }
    )");
    Run(TextOf("/../../../../lua/maui/grid.lua"));
    Run(R"(
      function Fixed(size) return setmetatable({ size }, { __call = function(var) return var[1] end }) end
      function FixedGrid()
        local grid = Control()
        grid.Width, grid.Height = Fixed(150), Fixed(40)
        for name, method in Grid do grid[name] = method end
        grid:__init(nil, 40, 40)
        grid:EndBatch()
        return grid
      end
      shown, hidden = FixedGrid(), FixedGrid()
      hidden.hidden = true
    )");
    EXPECT_EQ(Num("return shown.shown"), 2); // 150 / 60

    Run("function GetNumRootFrames() return 1 end function GetFrame() return Control({ shown, hidden }) end");
    Run("options.ui_scale = 1.25 Apply(1.25)");
    EXPECT_EQ(Num("return shown.shown"), 3); // 150 / 50
    EXPECT_EQ(Num("return hidden._visible.Horz.value"), 3);
    EXPECT_EQ(Num("return hidden.shown"), 2) << "laid out only once it is shown";
    EXPECT_EQ(Num("return hidden.laidOut or 0"), 0);
  }

  /**
   * FAF's orders panel hides itself in the five frames after a layout pass, and units selected by then left it hidden.
   */
  TEST_F(
    LuaUiScale,
    TheSelectionComesBackOnceTheLastLayoutPassShowsTheOrders
  )
  {
    Run(R"(
      function IsDestroyed(unit) return unit.destroyed == true end
      unit = { IsDead = function() return false end }
      selection, selects = { unit }, 0
      function GetSelectedUnits() return selection end
      function SelectUnits(units)
        selection = units
        if units then selects = selects + 1 end
      end
      function WaitFrames(frames) waited = frames end
      KeepSelection(function() during = selection end)
      KeepSelection(function() end) -- a resize that changes the scale as well
      threads[1]()
    )");
    EXPECT_EQ(Num("return during and 1 or 0"), 0);
    EXPECT_EQ(Num("return selects"), 0);
    Run("threads[2]()");
    EXPECT_EQ(Num("return selects"), 1);
    EXPECT_EQ(Num("return selection[1] == unit and 1 or 0"), 1);
    EXPECT_GT(Num("return waited"), 5);

    // What the player selected in the meantime stays.
    Run("KeepSelection(function() end) other = {} selection = { other } threads[3]()");
    EXPECT_EQ(Num("return selection[1] == other and 1 or 0"), 1);

    // A unit of a match that ended during the wait is asked nothing, and the next pass doesn't keep it.
    Run(R"(
      gone = { destroyed = true, IsDead = function() error('a destroyed unit was asked') end }
      selection = { gone }
      KeepSelection(function() end)
      threads[4]()
      KeepSelection(function() end)
    )");
    EXPECT_TRUE(Bool("return selection == nil"));
    EXPECT_EQ(Num("return table.getn(threads)"), 4);
  }

  TEST_F(
    LuaUiScale,
    ADialogThatFailsToBuildLeavesTheInterfacesScale
  )
  {
    Run(kPhone);
    Start();
    EXPECT_NE(ErrorOf("Fitted(800, 600, function() error('no file') end)").find("no file"), std::string::npos);
    EXPECT_EQ(Num("return layout"), 2.5);
  }
  TEST_F(
    LuaUiScale,
    TheMainMenuIsBuiltAgainOnceFafsOptionsDialogHasClosed
  )
  {
    // FAF's options dialog, left open by its Apply button: the menu under it waits for it (its hook queues the work).
    Run(R"(
      starts, queued, dialogOpen = 0, {}, true
      function EngineStartFrontEndUI() starts = starts + 1 end
      optionsDialog = { ScfaWhenClosed = function(work)
        if not dialogOpen then return false end
        table.insert(queued, work)
        return true
      end }
      SetMainMenuVisible(true))");
    EXPECT_TRUE(Bool("return RebuildMenus()"));
    EXPECT_EQ(Num("return starts"), 0.0);
    Run("dialogOpen = false for _, work in queued do work() end");
    EXPECT_EQ(Num("return starts"), 1.0);
    EXPECT_TRUE(Bool("return RebuildMenus()"));
    EXPECT_EQ(Num("return starts"), 2.0);
  }
  TEST_F(
    LuaUiScale,
    TheMenusCanBeBuiltAgainOverTheBattleAndOnFafsMainMenuOnly
  )
  {
    Run("function EngineStartFrontEndUI() end");
    Run("SetMainMenuVisible(true)");
    EXPECT_TRUE(Bool("return CanRebuildMenus()"));
    Run("SetMainMenuVisible(false)"); // a lobby or the replays over it
    EXPECT_FALSE(Bool("return CanRebuildMenus()"));
    Run("SetOptionsFromMainMenu(true)");
    EXPECT_TRUE(Bool("return CanRebuildMenus()"));
    Run("SetOptionsFromMainMenu(false) active = true"); // a match
    EXPECT_FALSE(Bool("return CanRebuildMenus()"));
    Run("inBattle = true"); // the launcher over its battle
    EXPECT_TRUE(Bool("return CanRebuildMenus()"));
    EXPECT_TRUE(Bool("return RebuildMenus()"));
    EXPECT_EQ(Num("return launcherRebuilds"), 1.0);
    // While the battle loads, the launcher is built over it afterwards: nothing to build now.
    Run("inBattle, battleLoading, active = false, true, false SetMainMenuVisible(false)");
    EXPECT_TRUE(Bool("return CanRebuildMenus()"));
    EXPECT_TRUE(Bool("return RebuildMenus()"));
    EXPECT_EQ(Num("return launcherRebuilds"), 1.0);
  }

  TEST_F(
    LuaUiScale,
    DefaultMenuScaleAndSeedNewProfileFollowDisplay
  )
  {
    EXPECT_EQ(Num("return DefaultMenuScale()"), 1.0);
    EXPECT_EQ(Num("return DefaultGameScale()"), 1.0);
    Run(kPhone);
    Start();
    EXPECT_EQ(Num("return DefaultMenuScale()"), 3.0);
    EXPECT_EQ(Num("return DefaultGameScale()"), 1.75);
    EXPECT_TRUE(Bool("return Fitted(640, 480, function() return nil end) == nil"));
    Run("options = { ui_scale = 1, menu_scale = 1, ui_scale_auto = false }");
    Run("SeedNewProfile()");
    EXPECT_EQ(Num("return options.menu_scale"), 3.0);
    EXPECT_EQ(Num("return options.ui_scale"), 1.75);
    EXPECT_TRUE(Bool("return options.ui_scale_auto"));
  }

  /**
   * What the options show beside "On" is what the match gets, not the display's scale alone.
   */
  TEST_F(
    LuaUiScale,
    TheFollowedSizeIsTheOneThatTheMatchGets
  )
  {
    EXPECT_TRUE(Bool("return FollowedScale() == nil")) << "no scale known";
    Run(kPhone);
    Run("function Touch_Screen() return false end");
    for (const char* const window :
         {"3840, 2160, 1.5", "1280, 720, 1.5", "1024, 768, 2", "640, 400, 1", "1920, 1080, 1"}) {
      Run(std::string("options = { ui_scale_auto = true } Window(") + window + ")");
      Start();
      Run("shown = FollowedScale() BeginScreen(false)");
      EXPECT_EQ(Num("return shown"), Num("return layout")) << window;
      Run("options.ui_scale_auto = false options.ui_scale = 0.8");
      EXPECT_EQ(Num("return FollowedScale()"), Num("return shown")) << window << ": what it would come to";
    }
  }

  /**
   * The menus keep their size when the display's scale changes, but an open Options page names the match's.
   */
  TEST_F(
    LuaUiScale,
    AnOpenOptionsPageFollowsTheDisplayToo
  )
  {
    Run(kPhone);
    Run(R"(
      function Touch_Screen() return false end
      options = { ui_scale = 1, ui_scale_auto = true, menu_scale = 1 }
      Window(3840, 2160, 1)
      unsaved, calls = 0, ''
      launcher = { page = 'options', optionsView = {
        Changed = function() return unsaved end,
        Load = function() calls = calls .. 'load ' end,
        Refresh = function() calls = calls .. 'refresh ' end,
      } }
    )");
    Start();
    Run("OnDisplayScaleChanged(1.5)");
    EXPECT_EQ(Num("return options.ui_scale"), 1.5);
    EXPECT_EQ(Str("return calls"), "load refresh ");
    // What the player changed and did not apply yet stays.
    Run("unsaved, calls = 1, '' OnDisplayScaleChanged(2)");
    EXPECT_EQ(Str("return calls"), "refresh ");
    Run("calls = '' launcher.page = 'play' OnDisplayScaleChanged(1)");
    EXPECT_EQ(Str("return calls"), "");
    Run("launcher = nil OnDisplayScaleChanged(1.5)");
    EXPECT_EQ(Num("return options.ui_scale"), 1.5);
  }

  TEST_F(
    LuaUiScale,
    PrefsHookSeedsFreshlyCreatedProfileForDisplay
  )
  {
    Run(kPhone);
    Start();
    Run(R"(
      local baseImport = import
      function import(path)
        if path == '/scfa/modules/lua/ui/uiscale.lua' then
          return { SeedNewProfile = SeedNewProfile }
        end
        return baseImport(path)
      end
      function WARN(msg) error(msg) end
      function CreateProfile(name)
        options = { ui_scale = 1, menu_scale = 1, ui_scale_auto = false }
        return true
      end
    )");
    Run(HookTextOf("/user/prefs.lua"));
    EXPECT_TRUE(Bool("return CreateProfile('Second')"));
    EXPECT_EQ(Num("return options.menu_scale"), 3.0);
    EXPECT_EQ(Num("return options.ui_scale"), 1.75);
    EXPECT_TRUE(Bool("return options.ui_scale_auto"));
  }

  TEST_F(
    LuaUiScale,
    OptionsHookRoutesToGameMenuWhenOwnOptionsIsTrueAndFitsClassicFallback
  )
  {
    Run(R"(
      ownOptions = true
      profileOpen = true
      openedTab, openedOpts = 'unset', nil
      fittedArgs = nil
      classicBuilt = false
      local baseImport = import
      function import(path)
        if path == '/scfa/modules/lua/ui/game/gamemenu.lua' then
          return {
            OwnOptions = function() return ownOptions end,
            OpenOptions = function(tab, opts)
              openedTab = tab
              openedOpts = opts
              return {}
            end,
          }
        elseif path == '/lua/ui/dialogs/profile.lua' then
          return { ScfaIsOpen = function() return profileOpen end }
        elseif path == '/scfa/modules/lua/ui/uiscale.lua' then
          return {
            Fitted = function(w, h, build)
              fittedArgs = { w = w, h = h }
              return build()
            end,
            AddFitted = function(_, fn) fn() end,
          }
        elseif path == '/lua/ui/uiutil.lua' then
          return { MakeInputModal = function(c) return c end }
        elseif path == '/lua/options/optionslogic.lua' then
          return {
            GetOptionsData = function() end,
            SetSummonRestartDialogCallback = function() end,
          }
        elseif path == '/lua/options/options.lua' then
          return { options = {} }
        elseif path == '/scfa/modules/lua/ui/restart.lua' then
          return { Listed = function(data) return data end }
        end
        return baseImport(path)
      end
      function WARN(msg) error(msg) end
      function CreateDialog(over, exitBehavior)
        classicBuilt = true
        local modal = { OnDestroy = nil }
        import('/lua/ui/uiutil.lua').MakeInputModal(modal)
      end
    )");
    Run(HookTextOf("/ui/dialogs/options.lua"));
    Run("closed = false CreateDialog({}, function() closed = true end)");
    EXPECT_FALSE(Bool("return classicBuilt"));
    EXPECT_TRUE(Bool("return openedTab == nil and openedOpts ~= nil and openedOpts.noProfile == true"));
    Run("openedOpts.onClose()");
    EXPECT_TRUE(Bool("return closed"));

    Run("ownOptions = false classicBuilt = false fittedArgs = nil CreateDialog({}, nil)");
    EXPECT_TRUE(Bool("return classicBuilt"));
    EXPECT_EQ(Num("return fittedArgs.w"), 780.0);
    EXPECT_EQ(Num("return fittedArgs.h"), 620.0);
  }

  TEST_F(
    LuaUiScale,
    ProfileHookFitsDialogAndTracksOpenState
  )
  {
    Run(R"(
      fittedArgs = nil
      local baseImport = import
      function import(path)
        if path == '/scfa/modules/lua/ui/uiscale.lua' then
          return {
            Fitted = function(w, h, build)
              fittedArgs = { w = w, h = h }
              return build()
            end,
          }
        elseif path == '/scfa/modules/lua/ui/windowlook.lua' then
          return { Now = function() return 'original' end }
        elseif path == '/lua/ui/uiutil.lua' then
          return { MakeInputModal = function(c) return c end }
        end
        return baseImport(path)
      end
      function CreateDialog(exitBehavior, parent)
        gotParent = parent
        if returnNil then return nil end
        return { OnDestroy = nil }
      end
      function CreationDialog(parent, cb)
        local bg = {}
        import('/lua/ui/uiutil.lua').MakeInputModal(bg)
      end
    )");
    Run(HookTextOf("/ui/dialogs/profile.lua"));
    EXPECT_FALSE(Bool("return ScfaIsOpen()"));
    Run("returnNil = true dlg = CreateDialog(nil, 'host_panel')");
    EXPECT_TRUE(Bool("return dlg == nil and gotParent == 'host_panel'"));
    EXPECT_FALSE(Bool("return ScfaIsOpen()"));
    Run("returnNil = false gotParent = nil dlg = CreateDialog(nil, 'host_panel')");
    EXPECT_EQ(Num("return fittedArgs.w"), 640.0);
    EXPECT_EQ(Num("return fittedArgs.h"), 480.0);
    EXPECT_TRUE(Bool("return gotParent == 'host_panel'"));
    EXPECT_TRUE(Bool("return ScfaIsOpen()"));
    Run("dlg:OnDestroy() dlg:OnDestroy()");
    EXPECT_FALSE(Bool("return ScfaIsOpen()"));
  }

  /**
   * The options window (game/windowspot.lua) on a picture of 2560 by 1536 pixels.
   */
  constexpr const char* kSpot = R"(
    local baseImport = import
    function import(path)
      local module = baseImport(path)
      if path == '/lua/maui/layouthelpers.lua' then
        module.InvScaleNumber = function(number) return math.ceil(number / layout) end
      end
      return module
    end
    function Pixels(value)
      return setmetatable({ Set = function(self, to) self.value = to end, value = value },
        { __call = function(self) return self.value end })
    end
    root = { Left = Pixels(0), Top = Pixels(0), Width = Pixels(2560), Height = Pixels(1536) }
    panel = { Left = Pixels(0), Top = Pixels(0), Width = Pixels(0), Height = Pixels(0) }
    function Rests()
      return panel.Left() .. ' ' .. panel.Top() .. ' ' .. panel.Width() .. ' ' .. panel.Height()
    end
  )";

  TEST_F(
    LuaUiScale,
    TheOptionsWindowStaysOnTheScreenAtALargerScale
  )
  {
    Run(kSpot);
    Run(TextOf("/../game/windowspot.lua"));
    // In the middle at 125 %, then larger about it.
    Run("layout = 1.25 spot = New(832, 576, 608, 326) Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "760 407 1040 720");
    Run("layout = 2 Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "448 191 1664 1152");
    // As large as the screen at most, and back to its own size.
    Run("layout = 3 Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "32 0 2496 1536");
    Run("layout = 1.25 Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "760 408 1040 720");
    // The player put it into the lower right corner: it grows from there.
    Run("Move(spot, root, 1520, 816, 1040, 720) layout = 2 Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "896 384 1664 1152");
    // And resized it: that size counts from then on.
    Run("Move(spot, root, 0, 0, 1800, 1000) layout = 1 Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "450 250 900 500");
    // A smaller window of the game.
    Run("root.Width, root.Height = Pixels(860), Pixels(410) Fit(spot, root, panel)");
    EXPECT_EQ(Str("return Rests()"), "0 0 860 410");
    // Moved where it is as large as the screen: its own size is kept for the next opening. A new width is only that.
    Run("function Kept() local l, t, w, h = Units(spot) return l .. ' ' .. t .. ' ' .. w .. ' ' .. h end");
    Run("Move(spot, root, 10, 20, 860, 410)");
    EXPECT_EQ(Str("return Kept()"), "10 20 900 500");
    Run("Move(spot, root, 10, 20, 700, 410)");
    EXPECT_EQ(Str("return Kept()"), "10 20 700 500");
  }

  TEST_F(
    LuaUiScale,
    TheOpenOptionsWindowHearsOfEachNewScaleAndWindowSize
  )
  {
    Run(R"(
      fitted, laid = 0, 0
      local baseImport = import
      function import(path)
        if path == '/lua/ui/uiutil.lua' then
          return { currentLayout = 'bottom' }
        elseif path == '/lua/ui/game/gamemain.lua' then
          return { SetLayout = function() laid = laid + 1 end }
        end
        return baseImport(path)
      end
      function GetNumRootFrames() return 1 end
      function GetFrame()
        return { ApplyFunction = function() end, Width = function() return 2560 end, Height = function() return 1536 end }
      end
      function GetSelectedUnits() end
      function WorldIsLoading() return false end
      active = true
      BeginScreen(false)
    )");
    // Nothing of the game's menu is loaded yet.
    Run("Apply(1)");
    EXPECT_EQ(Num("return laid"), 1.0);
    // After the HUD's layout pass, which goes over the whole interface.
    Run(R"(
      __modules = { ['/scfa/modules/lua/ui/game/gamemenu.lua'] = {
        RefitOptions = function() fitted = fitted + 1 laidBefore = laid end } }
      Apply(2)
    )");
    EXPECT_EQ(Num("return fitted"), 1.0);
    EXPECT_EQ(Num("return laidBefore"), 2.0);
    // The window's size changed and its scale didn't, then both did.
    Run("options.ui_scale = 2 OnWindowResized()");
    EXPECT_EQ(Num("return fitted"), 2.0);
    Run("options.ui_scale = 1.5 OnWindowResized()");
    EXPECT_EQ(Num("return fitted"), 3.0);
    // Over a lobby: no game, and no main menu that a new scale builds again.
    Run("active = false BeginScreen(true) options.menu_scale = 1 Apply(1)");
    EXPECT_EQ(Num("return fitted"), 4.0);
    EXPECT_EQ(Num("return laid"), 3.0);
  }

  /**
   * An engine that draws each unit of the interface as `size` pixels: its frame is as many units wide as fit in.
   */
  constexpr const char* kEngineUnits = R"(
    size, wide, high = 1, 3840, 2160
    function ScfaUi_InterfaceSize(...)
      if arg.n > 0 then size = arg[1] end
      return size
    end
    function GetFrame()
      return { Width = function() return wide / size end, Height = function() return high / size end }
    end
  )";

  /**
   * FAF's sizes and a mod's stay as they were written, whatever size the player picks.
   */
  TEST_F(
    LuaUiScale,
    TheEngineEnlargesAndLuasOwnFactorStaysOne
  )
  {
    Run(kEngineUnits);
    Run("options = { ui_scale = 1.5, menu_scale = 2, ui_scale_auto = false }");
    Start();
    EXPECT_EQ(Num("return layout"), 1);
    EXPECT_EQ(Num("return size"), 2);
    Run("BeginScreen(false)");
    EXPECT_EQ(Num("return layout"), 1);
    EXPECT_EQ(Num("return size"), 1.5);
    EXPECT_EQ(Num("return GetFrame(0).Width()"), 2560);
    EXPECT_EQ(Num("return OfMatch()"), 1);
    // The menus measure the match's interface in their own, larger units.
    Run("BeginScreen(true)");
    EXPECT_EQ(Num("return OfMatch()"), 0.75);
    // The same size again changes nothing.
    EXPECT_FALSE(Bool("return Apply(1.5)"));
    EXPECT_EQ(Num("return size"), 2);
  }

  /**
   * Whether the window has room is asked in pixels: in units, a size would be too large one moment and fit the next.
   */
  TEST_F(
    LuaUiScale,
    ASmallWindowGetsTheSameSizeFromTheEngineAsFromLua
  )
  {
    Run("function GetFrame() return { Width = function() return 1280 end, Height = function() return 720 end } end");
    Run("options = { ui_scale = 2, menu_scale = 2, ui_scale_auto = false }");
    Start();
    Run("BeginScreen(false)");
    const double before = Num("return layout");
    EXPECT_LT(before, 2);
    Run(kEngineUnits);
    Run("wide, high = 1280, 720");
    Start();
    for (int i = 0; i < 3; ++i) {
      Run("BeginScreen(true) BeginScreen(false) OnWindowResized()");
      EXPECT_EQ(Num("return size"), before);
      EXPECT_EQ(Num("return layout"), 1);
    }
    Run("wide, high = 3840, 2160 OnWindowResized()");
    EXPECT_EQ(Num("return size"), 2);
  }

  /**
   * A window's place is saved as it was counted: in pixels by FAF and by our older versions, in units since.
   */
  TEST_F(
    LuaUiScale,
    AWindowOpensWhereItWasWhateverTheUnitIs
  )
  {
    Run(R"(
      places = { chat = { left = 300, top = 600, right = 900, bottom = 750, width = 400, height = 100 } }
      unit = 1.5
      function IsDestroyed(control) return control.gone end
      function Edge(value)
        local edge = { value = value }
        edge.Set = function(self, to) self.value = to end
        return setmetatable(edge, { __call = function(self) return self.value end })
      end
      function import(path)
        if path == '/scfa/modules/lua/ui/uiscale.lua' then
          return { PixelsPerUnit = function() return unit end }
        end
        return {
          GetFromCurrentProfile = function(key) return places[key] end,
          SetToCurrentProfile = function(key, value) places[key] = value end,
        }
      end
      -- FAF's own two, as far as the place goes.
      Window = {
        __init = function(self, parent, title, icon, pin, config, lockSize, lockPosition, pref)
          self._pref = pref
          for _, edge in {'Left', 'Top', 'Right', 'Bottom'} do
            self[edge] = Edge(pref and places[pref] and places[pref][string.lower(edge)] or 0)
          end
          self.Width = function() return self.Right() - self.Left() end
          self.Height = function() return self.Bottom() - self.Top() end
          parent.Width.OnDirty = function()
            if self.Right() > parent.Width() then
              local width = self.Width()
              self.Right:Set(parent.Width())
              self.Left:Set(parent.Width() - width)
            end
            self:SaveWindowLocation()
          end
        end,
        SaveWindowLocation = function(self)
          if self._pref then
            places[self._pref] = {
              left = self.Left(), top = self.Top(), right = self.Right(), bottom = self.Bottom(),
              width = self.Width(), height = self.Height()
            }
          end
        end,
      }
    )");
    Run(HookTextOf("/maui/window.lua"));
    Run(R"(
      function Open(pref)
        parent = { Left = Edge(0), Top = Edge(0), Width = Edge(1920 / unit), Height = Edge(1080 / unit) }
        parent.Right, parent.Bottom = parent.Width, parent.Height
        window = setmetatable({}, { __index = Window })
        Window.__init(window, parent, 'title', false, true, true, false, false, pref)
        return { left = window.Left(), top = window.Top(), right = window.Right(), width = window.Width() }
      end
      -- As CUIManager::SetPixelsPerUnit does it: first the unit, then the size of the frame.
      function Resize(pixels)
        unit = pixels
        parent.Width:Set(1920 / unit)
        parent.Width:OnDirty()
        parent.Height:Set(1080 / unit)
        parent.Height:OnDirty()
      end
    )");
    EXPECT_EQ(Num("return Open('chat').left"), 200);
    EXPECT_EQ(Num("return Open('chat').top"), 400);
    EXPECT_EQ(Num("return Open('chat').right"), 600); // FAF counts a size in units already
    EXPECT_TRUE(Bool("return Open().left == 0 and Open('never_saved').left == 0"));
    // A place saved in a larger window is moved into this one; a window larger than it starts at its corner.
    Run("places.far = { left = 3000, top = 1900, right = 3600, bottom = 2050, width = 400, height = 100 }");
    EXPECT_EQ(Num("return Open('far').right"), 1280);
    EXPECT_EQ(Num("return window.Bottom()"), 720);
    EXPECT_EQ(Num("return window.Width()"), 400);
    Run("places.far = { left = -50, top = 30, right = 3600, bottom = 180 }"); // as older versions saved it
    EXPECT_EQ(Num("return Open('far').left"), 0);
    EXPECT_EQ(Num("return window.Top()"), 20);
    EXPECT_NEAR(Num("return window.Height()"), 100, 0.001);
    // The size changes while the window is open: it stays at its pixel and is as many units wide, and so it is saved.
    Run("Open('chat') Resize(2)");
    EXPECT_EQ(Num("return window.Left()"), 150);
    EXPECT_EQ(Num("return window.Width()"), 400);
    EXPECT_EQ(Num("return places.chat.left"), 300);
    EXPECT_EQ(Num("return places.chat.width"), 400);
    Run("Resize(1)");
    EXPECT_EQ(Num("return window.Left()"), 300);
    EXPECT_EQ(Num("return places.chat.left"), 300);
    // One that no longer fits is moved into the window, as FAF does it.
    Run("window.Left:Set(1500) window.Right:Set(1900) Resize(1.5)");
    EXPECT_EQ(Num("return window.Right()"), 1280);
    EXPECT_EQ(Num("return places.chat.left"), 1320);
    // Moved by the player, then opened at another size.
    Run("window.Left:Set(100) window.Right:Set(500) window:SaveWindowLocation()");
    EXPECT_EQ(Num("return places.chat.left"), 150);
    Run("unit = 1");
    EXPECT_EQ(Num("return Open('chat').left"), 150);
    // A closed one is left alone.
    Run("window.gone = true Resize(2)");
    EXPECT_EQ(Num("return window.Left()"), 150);
  }

  /**
   * A mod reads the option to multiply its own sizes by it, which would enlarge them a second time.
   */
  TEST_F(
    LuaUiScale,
    AScriptThatAsksForTheSizeGetsWhatItHasToMultiplyBy
  )
  {
    Run(R"(
      factor = 1
      profile = { ['options.ui_scale'] = 1.5, options = { ui_scale = 1.5 } }
      function GetFromCurrentProfile(key) return profile[key] end
      function import() return { GetPixelScaleFactor = function() return factor end } end
    )");
    Run(HookTextOf("/user/prefs.lua"));
    EXPECT_EQ(Num("return GetFromCurrentProfile('options.ui_scale')"), 1);
    EXPECT_EQ(Num("return GetFromCurrentProfile('options').ui_scale"), 1.5); // the player's choice stays readable
    Run("factor = 1.5");
    EXPECT_EQ(Num("return GetFromCurrentProfile('options.ui_scale')"), 1.5);
    Run("profile = {}");
    EXPECT_TRUE(Bool("return GetFromCurrentProfile('options.ui_scale') == nil"));
  }

  /**
   * FAF widens a line painted on the map by the layout's factor, which the engine's units leave at 1.
   */
  TEST_F(
    LuaUiScale,
    APaintedLineIsAsWideAsTheInterfaceIsLarge
  )
  {
    Run(R"(
      factor, unit = 1, 1.5
      BrushStroke = {}
      math.clamp = math.clamp or function(value, low, high) return math.max(low, math.min(high, value)) end
      function import(path)
        return path == '/lua/maui/layouthelpers.lua' and { GetPixelScaleFactor = function() return factor end }
          or { PicturePixelsPerUnit = function() return unit end }
      end
    )");
    Run(HookTextOf("/ui/game/painting/BrushStroke.lua"));
    EXPECT_EQ(Num("return BrushStroke:GetBrushWidth()"), 0.25);
    Run("factor, unit = 1.5, 1");
    EXPECT_EQ(Num("return BrushStroke:GetBrushWidth()"), 0.25);
    Run("factor, unit = 1, 4");
    EXPECT_EQ(Num("return BrushStroke:GetBrushWidth()"), 1);
  }

  /**
   * The economy overlay's pictures and font are picked for the layout's factor, and drawn in pixels.
   */
  TEST_F(
    LuaUiScale,
    TheEconomyOverlayIsAsLargeAsTheInterface
  )
  {
    Run(R"(
      factor, unit, files = 1, 1, {}
      function import(path)
        return path == '/lua/maui/layouthelpers.lua' and { GetPixelScaleFactor = function() return factor end }
          or { PicturePixelsPerUnit = function() return unit end }
      end
      function DiskGetFileInfo(path) return files[path] end
      for _, side in {'l', 'm', 'r'} do
        for _, size in {'', '_0.8x', '_1.25x', '_1.5x', '_1.75x', '_2.0x'} do
          files['/ui/econ_bmp_' .. side .. size .. '.dds'] = true
        end
      end
      function Params(size, font, energy, mass)
        return { positiveColor = 'FF00D000', fontName = 'Ariel', leftTexture = '/ui/econ_bmp_l' .. size .. '.dds',
          midTexture = '/ui/econ_bmp_m' .. size .. '.dds', rightTexture = '/ui/econ_bmp_r' .. size .. '.dds',
          fontSize = font, energyTopOffset = energy, massTopOffset = mass }
      end
      function Same(a, b)
        for key, value in a do if b[key] ~= value then return false end end
        for key, value in b do if a[key] ~= value then return false end end
        return true
      end
      EconOverlayParams = Params('', 9, 13, 1)
    )");
    Run(HookTextOf("/ui/game/econoverlayparams.lua"));
    EXPECT_TRUE(Bool("return ParamsInPixels() == EconOverlayParams"));
    Run("unit = 1.5"); // what FAF's file makes of an interface size of 150 %
    EXPECT_TRUE(Bool("return Same(ParamsInPixels(), Params('_1.5x', 13, 19, 1))"));
    Run("unit = 2"); // changed in a match
    EXPECT_TRUE(Bool("return Same(ParamsInPixels(), Params('_2.0x', 18, 26, 2))"));
    Run("unit = 0.8");
    EXPECT_TRUE(Bool("return Same(ParamsInPixels(), Params('_0.8x', 7, 10, 0))"));
    Run("unit = 3"); // the largest there is
    EXPECT_TRUE(Bool("return Same(ParamsInPixels(), Params('_2.0x', 18, 26, 2))"));
    EXPECT_TRUE(Bool("return Same(EconOverlayParams, Params('', 9, 13, 1))")); // FAF's own stay as they are
    // pictures of a mod, in one size
    Run("files['/ui/econ_bmp_m_1.5x.dds'], unit = nil, 1.5");
    EXPECT_TRUE(Bool("return ParamsInPixels() == EconOverlayParams"));
    Run("EconOverlayParams.midTexture = nil"); // or without one of them
    EXPECT_TRUE(Bool("return ParamsInPixels() == EconOverlayParams"));
    // Lua enlarged the interface as the file was loaded, and the engine does since (ui_EngineUnits)
    Run(
      "files['/ui/econ_bmp_m_1.5x.dds'], factor, unit = true, 1.5, 1  EconOverlayParams = Params('_1.5x', 13, 19, 1)"
    );
    Run(HookTextOf("/ui/game/econoverlayparams.lua"));
    EXPECT_TRUE(Bool("return ParamsInPixels() == EconOverlayParams"));
    Run("factor, unit = 1, 1.5");
    EXPECT_TRUE(Bool("return ParamsInPixels() == EconOverlayParams"));
    Run("unit = 1");
    EXPECT_TRUE(Bool("return ParamsInPixels().leftTexture == '/ui/econ_bmp_l.dds' and ParamsInPixels().fontSize == 8"));
  }

  TEST_F(
    LuaUiScale,
    ADialogTooLargeForTheWindowIsMadeSmallerThanTheEnginesUnits
  )
  {
    Run(kEngineUnits);
    Run("wide, high = 1920, 1080 options = { ui_scale = 2, menu_scale = 2, ui_scale_auto = false }");
    Start();
    EXPECT_EQ(Num("return size"), 2);
    Run("Fitted(960, 540, function() fitted = layout end)");
    EXPECT_EQ(Num("return fitted"), 1);
    Run("Fitted(1920, 540, function() fitted = layout end)");
    EXPECT_EQ(Num("return fitted"), 0.5);
  }

  /**
   * With ui_EngineUnits off it answers nil and takes nothing; a touch screen's wheel counts in pixels and never asks.
   */
  TEST_F(
    LuaUiScale,
    LuaMultipliesWhereTheEngineDoesNot
  )
  {
    Run(kEngineUnits);
    Run("options = { ui_scale = 1.5, menu_scale = 1.5, ui_scale_auto = false }");
    Run("function ScfaUi_InterfaceSize() return nil end");
    Start();
    EXPECT_EQ(Num("return layout"), 1.5);
    Run(kEngineUnits);
    Run("function Touch_Screen() return true end");
    Start();
    EXPECT_EQ(Num("return layout"), 1.5);
    EXPECT_EQ(Num("return size"), 1);
  }

  /**
   * An older build enlarged the interface with the picture. What a player chose at a saved smaller resolution then is
   * as large in the display's pixels, once; a size that follows the display stays the display's.
   */
  TEST_F(
    LuaUiScale,
    ASizeChosenAtASmallerResolutionKeepsWhatItCameTo
  )
  {
    Run(kEngineUnits);
    const auto start = [this](const char* const saved) {
      Run("others = {} " + std::string(saved));
      Start();
    };
    start(
      "options = { ui_scale = 0.8, menu_scale = 1, menu_text_scale = 0.9, ui_scale_auto = false, "
      "primary_adapter = '1920,1080,60' }"
    );
    Run("OnPictureFitted(1280, 720, 1)"); // the window before it is full screen
    EXPECT_FLOAT_EQ(static_cast<float>(Num("return options.ui_scale")), 0.8f);
    Run("others.chat_window = { left = 100, top = 50, right = 400, bottom = 250.5, width = 300 }");
    Run("OnPictureFitted(1920, 1080, 2)");
    EXPECT_EQ(Num("return options.ui_scale"), 1.5); // 1.6, by the steps there are
    EXPECT_EQ(Num("return others.chat_window.left"), 200) << "a window stays where it was on the screen";
    EXPECT_EQ(Num("return others.chat_window.top"), 100);
    EXPECT_EQ(Num("return others.chat_window.right"), 800);
    EXPECT_EQ(Num("return others.chat_window.bottom"), 501);
    EXPECT_EQ(Num("return others.chat_window.width"), 300) << "counts in units";
    EXPECT_EQ(Num("return options.menu_scale"), 2);
    EXPECT_EQ(Num("return options.menu_text_scale"), 1.75);
    EXPECT_EQ(Num("return size"), 2) << "the menus at once";
    Run("options.ui_scale = 1 OnPictureFitted(1280, 720, 1) OnPictureFitted(1920, 1080, 2)");
    EXPECT_EQ(Num("return options.ui_scale"), 1) << "once";
    EXPECT_FALSE(Bool("return options.ui_scale_auto"));
    EXPECT_EQ(Num("return others.chat_window.left"), 200);

    // Another profile of an older build is taken into use meanwhile.
    Run("others = {} options = { ui_scale = 1, ui_scale_auto = false, primary_adapter = '1920,1080,60' }");
    Run("OnProfileUsed()");
    EXPECT_EQ(Num("return options.ui_scale"), 2);

    // A new profile, and a size that is chosen before any smaller resolution was seen, count in the display's pixels.
    for (const char* const first :
         {"SeedNewProfile()", "OnChosen(1) threads[table.getn(threads)]()", "OnMenuChosen('menu_scale', 1)"}) {
      start("options = { ui_scale = 1, menu_scale = 1, primary_adapter = '1920,1080,60' }");
      Run(first);
      Run("options.ui_scale, options.ui_scale_auto = 1, false OnPictureFitted(1920, 1080, 2)");
      EXPECT_EQ(Num("return options.ui_scale"), 1) << first;
    }

    // Follows the display: its own scale, whatever the resolution is.
    start("options = { ui_scale = 1, ui_scale_auto = true, primary_adapter = '1920,1080,60' }");
    Run("OnPictureFitted(1920, 1080, 2) OnPictureFitted(1280, 720, 3)");
    EXPECT_EQ(Num("return options.ui_scale"), 1);

    // A resolution that is chosen later enlarges nothing, also where the display's own or FAF's first one was saved.
    for (const char* const first : {"3840,2160,60", "1024,768,60", "windowed"}) {
      start("options = { ui_scale = 1.25, ui_scale_auto = false }");
      Run("options.primary_adapter = '" + std::string(first) + "' OnPictureFitted(3840, 2160, 1)");
      Run("options.primary_adapter = '1920,1080,60' OnPictureFitted(1920, 1080, 2)");
      EXPECT_EQ(Num("return options.ui_scale"), 1.25) << first;
      Run("options.primary_adapter = '1024,768,60' OnPictureFitted(1024, 768, 2.8)");
      EXPECT_EQ(Num("return options.ui_scale"), 1.25) << first;
    }

    // Nothing to keep where Lua multiplies: there the picture still enlarges the interface.
    start("options = { ui_scale = 1.25, ui_scale_auto = false, primary_adapter = '1920,1080,60' }");
    Run("function ScfaUi_InterfaceSize() return nil end OnPictureFitted(1920, 1080, 2)");
    EXPECT_EQ(Num("return options.ui_scale"), 1.25);
    EXPECT_TRUE(Bool("return others.scfa_interface_own_pixels == nil"));
  }

  /**
   * ui_EngineUnits 0 on the command line comes after the menus were laid out; on again in the game comes any time.
   */
  TEST_F(
    LuaUiScale,
    TheSwitchChangesWhoEnlargesAtOnce
  )
  {
    Run(kEngineUnits);
    Run(R"(
      switch = true
      function ScfaUi_InterfaceSize(...)
        if arg.n > 0 then size = switch and arg[1] or 1 end
        if not switch and size == 1 then return nil end
        return size, switch
      end
      options = { ui_scale = 1.5, menu_scale = 1.5, ui_scale_auto = false }
    )");
    Start();
    EXPECT_EQ(Num("return size"), 1.5);
    EXPECT_EQ(Num("return layout"), 1);
    Run("switch = false OnEngineUnitsChanged()");
    EXPECT_EQ(Num("return size"), 1);
    EXPECT_EQ(Num("return layout"), 1.5);
    EXPECT_FALSE(Bool("return Apply(1.5)"));
    Run("switch = true OnEngineUnitsChanged()");
    EXPECT_EQ(Num("return size"), 1.5);
    EXPECT_EQ(Num("return layout"), 1);
  }
} // namespace
