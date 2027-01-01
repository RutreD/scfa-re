// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The buttons of the touch scheme Griff in FAF's UI (data/scfa/modules/lua/ui/griff/griffhud.lua): Time and a replay's
// timeline bar, the key actions' rows, the draft's tick with Plus's + and a pressed button's glow. FAF's controls,
// layout and skin are stand-ins that take whatever is asked of them.

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaGriffHud : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        local StandIn = {}
        local function New() return setmetatable({}, StandIn) end
        buttons = {}
        StandIn.__index = New
        StandIn.__call = New
        StandIn.__newindex = function(control, key, value)
          rawset(control, key, value)
          if key == 'name' then buttons[value] = control end
        end

        -- FAF's bar (replay_timeline.lua), which comes up while the mouse is at the screen's bottom or it is pinned.
        bar = {pinned = false}
        function bar.Toggle() bar.pinned = not bar.pinned end
        function MouseSeenByTheBar() return (rawget(bar, 'GetMouseScreenPos') or GetMouseScreenPos)()[2] end

        -- the player's own places (hud/places.lua): none, and nothing is being arranged
        places = {
          arranging = false,
          own = {},
          Arranging = function() return places.arranging end,
          PlaceOf = function(part) return places.own[part] end,
          Fixed = function(part) return places.arranging or places.own[part] ~= nil end,
        }
        local opened = setmetatable({OnScreen = function() return 0, 0, 0, 0 end}, StandIn)
        local files = {
          ['/lua/ui/game/replay_timeline.lua'] = bar,
          ['/scfa/modules/lua/ui/hud/places.lua'] = places,
          ['/scfa/modules/lua/ui/griff/opened.lua'] = opened,
        }
        function DiskGetFileInfo(name) return files[name] end
        function import(name) return files[name] or New() end
        function SessionIsReplay() return true end
        function GetMouseScreenPos() return {800, 1070} end
        function Griff_Wanted() return griff end
        function Sound() end
        function PlaySound() end)");
      LoadHud();
      Run("griff = true Create(import('the parent'))");
    }

    /**
     * Loads griffhud.lua, which imports what `import` gives at that time.
     */
    void LoadHud()
    {
      const std::string path = std::string(SCFA_GRIFF_LUA_DIR) + "/griffhud.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }

    /**
     * Stand-ins for what Frame asks of the touch layer and the layout; the rail's looks are `looks`.
     */
    void StandInsForFrame()
    {
      Run(R"(
        -- The layout's sizes are stand-ins too, and so is the map's corner the tick stands at without the panels'
        -- anchors: what is reckoned with them is a stand-in.
        getmetatable(import('a size')).__sub = function(size) return size end
        looks = 0
        function Griff_Hud() return looks, 0, 0 end
        function Griff_DraftPlans() return 0 end
        function Griff_Escapes() return false end
        function Griff_Marked() end
        function Griff_HudPlaces(...) said = arg end
        anchors = {top = -1, left = -1})");
    }
  };

  /**
   * Each texture of the engine's own that the HUD names (/scfa/...) is in data/scfa, which the game mounts at /scfa:
   * without it a button is a plain square.
   */
  TEST_F(
    LuaGriffHud,
    TheEnginesOwnTexturesAreInItsData
  )
  {
    Run(R"(
      named = {}
      local others = import
      local bitmaps = {
        Bitmap = function(parent, texture)
          if type(texture) == 'string' and string.find(texture, '^/scfa/') then
            named[texture] = true
          end
          return others('a bitmap')
        end,
      }
      function import(name)
        if name == '/lua/maui/bitmap.lua' then return bitmaps end
        return others(name)
      end)");
    LoadHud();
    Run("Create(import('the parent'))");
    std::istringstream names(
      Str("local list = {} for name in named do table.insert(list, name) end return table.concat(list, ';')")
    );
    const std::filesystem::path data = std::filesystem::path(SCFA_GRIFF_LUA_DIR) / ".." / ".." / ".." / "..";
    int found = 0;
    for (std::string name; std::getline(names, name, ';'); ++found) {
      EXPECT_TRUE(std::filesystem::is_regular_file(data / name.substr(std::string("/scfa/").size()))) << name;
    }
    EXPECT_GT(found, 0) << "the buttons' key frame";
  }

  TEST_F(
    LuaGriffHud,
    GroupsShowsTheVisibilityOfTheCountsAndOnlySwitchesOnPress
  )
  {
    Run(R"(
      local others = import
      local function Bitmap(parent, texture)
        local control = others('bitmap')
        control.texture = texture
        function control:SetTexture(value) self.texture = value end
        function control:DisableHitTest() self.passesTaps = true end
        return control
      end
      drawings = 0
      local function Symbol(name)
        drawings = drawings + 1
        return name
      end
      function import(name)
        if name == '/lua/maui/bitmap.lua' then return {Bitmap = Bitmap} end
        if name == '/scfa/modules/lua/ui/remaster/signs.lua' then return {Symbol = Symbol} end
        return others(name)
      end)");
    LoadHud();
    Run("Create(import('parent')) key = buttons.groups");
    StandInsForFrame();
    Run("Frame({}, 0.1, anchors, false, false)");
    EXPECT_TRUE(Bool("return key.lit == false")) << "the order's edge would cover the symbol";
    EXPECT_TRUE(Bool("return GroupsShown() and key.icon.passesTaps and key.icon.texture == 'groups'"));
    Run("key:HandleEvent({Type = 'ButtonPress'}) key:HandleEvent({Type = 'ButtonRelease'})");
    EXPECT_TRUE(Bool("return not GroupsShown() and key.icon.texture == 'groupsHidden'"));
    Run("key:HandleEvent({Type = 'ButtonDClick'})");
    EXPECT_TRUE(Bool("return GroupsShown() and key.icon.texture == 'groups'"));
    EXPECT_EQ(Num("return drawings"), 2);
  }

  /**
   * The mouse is where the last finger was, so a map moved down to the screen's bottom opened the bar.
   */
  TEST_F(
    LuaGriffHud,
    AFingerAtTheBottomLeavesTheTimelineBarAlone
  )
  {
    EXPECT_EQ(Num("return MouseSeenByTheBar()"), 0);
    // The scheme that plays the fingers as the mouse has no Time: there the bottom opens the bar.
    Run("griff = false");
    EXPECT_EQ(Num("return MouseSeenByTheBar()"), 1070);
  }

  TEST_F(
    LuaGriffHud,
    TimeOpensTheTimelineBarAndPutsItAway
  )
  {
    Run("buttons.timeline:HandleEvent({Type = 'ButtonPress'})");
    EXPECT_TRUE(Bool("return bar.pinned"));
    Run("buttons.timeline:HandleEvent({Type = 'ButtonRelease'})");
    EXPECT_TRUE(Bool("return bar.pinned"));
    Run("buttons.timeline:HandleEvent({Type = 'ButtonPress'})");
    EXPECT_FALSE(Bool("return bar.pinned"));
  }

  /**
   * Putting an action in or out makes the key actions' rows anew; a failure there costs them alone, as when the rail
   * is made, instead of leaving destroyed rows for each frame to show, which stops the rail.
   */
  TEST_F(
    LuaGriffHud,
    KeyActionsThatFailWhenMadeAnewCostThemAlone
  )
  {
    Run(R"(
      local others = import
      keys = {
        Pinned = function()
          if failing then error('no actions') end
          return {}
        end,
        Open = function(changed) changed() end,
      }
      function import(name)
        if name == '/scfa/modules/lua/ui/griff/griffkeys.lua' then return keys end
        return others(name)
      end
      function WARN(text) warned = text end)");
    LoadHud();
    Run("Create(import('the parent'))");
    Run("failing = true buttons.keys:HandleEvent({Type = 'ButtonPress'})");
    EXPECT_TRUE(Bool("return warned ~= nil and string.find(warned, 'no actions') ~= nil"));
  }

  /**
   * The touch layer does not know the builders' orders: where the tick with Plus's + does not show, the HUD says it
   * aside, which leaves a finger on its place to the map.
   */
  TEST_F(
    LuaGriffHud,
    TheTickWithPlusTakesAFingerOnlyWhereItShows
  )
  {
    StandInsForFrame();
    Run(R"(
      local tickPlus = buttons.tickplus
      function tickPlus:Show() self.shown = true end
      function tickPlus:Hide() self.shown = false end)");
    Run("Frame({}, 0.1, anchors, false, false)");
    EXPECT_EQ(Num("return said.n"), 30);
    EXPECT_EQ(Num("return said[30]"), 1) << "the plans it queued would never be built";
    EXPECT_EQ(Num("return said[20]"), 0) << "the tick takes the finger";
    EXPECT_FALSE(Bool("return buttons.tickplus.shown"));
    Run("Frame({}, 0.1, anchors, false, true)");
    EXPECT_EQ(Num("return said[30]"), 0);
    EXPECT_TRUE(Bool("return buttons.tickplus.shown"));
  }

  /**
   * While the interface is arranged (hud/editor.lua) there is no draft, but its buttons have to be seen to be placed;
   * and they stand still then, as where the player puts them is measured from there.
   */
  TEST_F(
    LuaGriffHud,
    TheDraftsButtonsShowWhileTheInterfaceIsArranged
  )
  {
    StandInsForFrame();
    Run(R"(
      function IsDestroyed() return false end
      function Griff_DraftPlans() return -1 end
      for _, name in {'tick', 'cross', 'tickplus'} do
        local button = buttons[name]
        button.Show = function(self) self.shown = true end
        button.Hide = function(self) self.shown = false end
      end
      function Shown() return tostring(buttons.tick.shown) .. tostring(buttons.cross.shown) .. tostring(buttons.tickplus.shown) end
      Frame({}, 0.1, anchors, false, false))");
    EXPECT_EQ(Str("return Shown()"), "falsefalsefalse");
    Run("places.arranging = true Frame({}, 0.1, anchors, false, false)");
    EXPECT_EQ(Str("return Shown()"), "truetruetrue");
    EXPECT_EQ(Num("return table.getn(Pieces('draft'))"), 3);
    EXPECT_EQ(Num("return table.getn(Pieces('rail'))"), 2);
  }

  /**
   * A key action runs at the press, which the touch layer doesn't hold: the press lights FAF's glow over its button at
   * its brightest, and it fades within a third of a second, so that the player sees the tap was taken.
   */
  TEST_F(
    LuaGriffHud,
    AKeyActionLightsUpAtATapAndFades
  )
  {
    Run(R"(
      local others = import
      keys = {
        Pinned = function() return {{'spreadattack', 'Spread', 'attack'}} end,
        Run = function(name) ran = name end,
        Waiting = function() return waiting end,
      }
      function import(name)
        if name == '/scfa/modules/lua/ui/griff/griffkeys.lua' then return keys end
        return others(name)
      end)");
    LoadHud();
    Run("Create(import('the parent'))");
    StandInsForFrame();
    Run(R"(
      glow = buttons.spreadattack.glow
      function glow:SetAlpha(alpha) self.alpha = alpha end
      buttons.spreadattack:HandleEvent({Type = 'ButtonPress'}))");
    EXPECT_EQ(Str("return ran"), "spreadattack");
    EXPECT_NEAR(Num("return glow.alpha"), 0.4, 1e-6) << "the tap shows at once";
    Run("Frame({}, 0.1, anchors, false, false)");
    EXPECT_NEAR(Num("return glow.alpha"), 0.28, 1e-6) << "it fades";
    Run("for i = 1, 3 do Frame({}, 0.1, anchors, false, false) end");
    EXPECT_EQ(Num("return glow.alpha"), 0.0);
    // An action that waits for a tap on the map lights its button, or Keys where it has none in the rail.
    Run("waiting = 'spreadattack' Frame({}, 0.1, anchors, false, false)");
    EXPECT_TRUE(Bool("return buttons.spreadattack.lit == true and buttons.keys.lit == false"));
    Run("waiting = 'cap' Frame({}, 0.1, anchors, false, false)");
    EXPECT_TRUE(Bool("return buttons.spreadattack.lit == false and buttons.keys.lit == true"));
    Run("waiting = false Frame({}, 0.1, anchors, false, false)");
    EXPECT_TRUE(Bool("return buttons.spreadattack.lit == false and buttons.keys.lit == false"));
  }

  /**
   * A finger on Box lights its glow at its brightest at once, which a quick tap wouldn't reach rising from nothing, and
   * after the lift it fades from where it was.
   */
  TEST_F(
    LuaGriffHud,
    AFingerOnBoxLightsItAtOnceAndItFadesAfterTheLift
  )
  {
    StandInsForFrame();
    Run(R"(
      glow = buttons.box.glow
      function glow:SetAlpha(alpha) self.alpha = alpha end
      looks = 1 -- a finger on Box
      Frame({}, 0.1, anchors, false, false))");
    EXPECT_NEAR(Num("return glow.alpha"), 0.4, 1e-6);
    Run("Frame({}, 0.1, anchors, false, false)");
    EXPECT_NEAR(Num("return glow.alpha"), 0.28, 1e-6) << "held, it pulses as FAF's";
    Run("looks = 0 Frame({}, 0.1, anchors, false, false)");
    EXPECT_NEAR(Num("return glow.alpha"), 0.16, 1e-6) << "lifted, it fades from where it was";
    Run("for i = 1, 2 do Frame({}, 0.1, anchors, false, false) end");
    EXPECT_EQ(Num("return glow.alpha"), 0.0);
  }

  /**
   * The rail is 212 by 150 at (10, 145), on a picture of 1280 by 768 whose lowest 120 are FAF's panels'.
   */
  TEST_F(
    LuaGriffHud,
    TheRailStandsBesideAWindowOnItsPlace
  )
  {
    Run(R"(
      function Rail(windows, right, bottom, kept)
        local left, top = Stand(10, 145, 212, 150, 2, windows, kept or {{}}, right or 1280, bottom or 648)
        return left .. ' ' .. top
      end)");
    EXPECT_EQ(Str("return Rail({})"), "10 145");
    // The minimap where FAF opens it: the rail goes under it.
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365})"), "10 367");
    // On a phone's low picture there is no room under it: right of it.
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365}, 1280, 480)"), "252 145");
    // One that the player dragged away leaves it alone, also where it only touches it.
    EXPECT_EQ(Str("return Rail({800, 160, 1050, 365})"), "10 145");
    EXPECT_EQ(Str("return Rail({222, 160, 472, 365})"), "10 145");
    // Under the minimap lies the chat: right of the minimap, and with a third there under the chat.
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365, 0, 370, 400, 600})"), "252 145");
    EXPECT_EQ(Str("return Rail({0, 160, 250, 300, 0, 310, 400, 480, 260, 100, 700, 290})"), "10 482");
    // A window over all of it: it stays, and its pieces step aside.
    EXPECT_EQ(Str("return Rail({0, 0, 1280, 768})"), "10 145");
    // A mission's speaker under the minimap, and the unit view under the rail's place there: right of the minimap.
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365}, 1280, 648, {{0, 373, 250, 480}})"), "252 145");
    // Where the unit view may come leaves no place: it goes where that isn't now, and stays where it is.
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365}, 1280, 648, {{0, 200, 700, 648}, {}})"), "10 367");
    EXPECT_EQ(Str("return Rail({0, 160, 250, 365}, 1280, 648, {{0, 200, 700, 648}, {0, 200, 700, 648}})"), "10 145");
  }

  /**
   * The rail in a layout that reckons: FAF's edges as MAUI's, values or functions of others, at a scale of its own.
   */
  TEST_F(
    LuaGriffHud,
    TheRailMovesForTheMinimapAndGoesBackAtTheScaleOfThen
  )
  {
    Run(R"(
      scale = 1
      local others = import
      local Any = getmetatable(others('any'))
      local function Edge(value)
        return setmetatable({Set = function(edge, to) edge.value = to end},
          {__index = {value = value or 0}, __call = function(edge)
            return type(edge.value) == 'number' and edge.value or edge.value()
          end})
      end
      groups = {}
      local function Control()
        local control = {Left = Edge(), Top = Edge(), Width = Edge(), Height = Edge()}
        control.Right = Edge(function() return control.Left() + control.Width() end)
        control.Bottom = Edge(function() return control.Top() + control.Height() end)
        setmetatable(control, {__index = Any.__index, __newindex = Any.__newindex})
        return control
      end
      local layout = setmetatable({
        ScaleNumber = function(units) return units * scale end,
        AtLeftTopIn = function(control, parent, left, top)
          control.Left:Set(function() return parent.Left() + (left or 0) * scale end)
          control.Top:Set(function() return parent.Top() + (top or 0) * scale end)
        end,
        RightOf = function(control, left, gap)
          control.Left:Set(function() return left.Right() + (gap or 0) * scale end)
          control.Top:Set(left.Top)
        end,
        Below = function(control, above, gap)
          control.Left:Set(above.Left)
          control.Top:Set(function() return above.Bottom() + (gap or 0) * scale end)
        end,
        SetDimensions = function(control, width, height)
          control.Width:Set(function() return width * scale end)
          control.Height:Set(function() return height * scale end)
        end,
      }, {__index = Any.__index})
      unitView = Control()
      unitView.Width:Set(330)
      unitView.Height:Set(130)
      function IsDestroyed() return false end
      function import(name)
        if name == '/lua/maui/layouthelpers.lua' then return layout end
        if name == '/lua/maui/group.lua' then
          return {Group = function() table.insert(groups, Control()) return groups[table.getn(groups)] end}
        end
        if name == '/lua/maui/bitmap.lua' then return {Bitmap = Control} end
        if name == '/lua/ui/game/missiontext.lua' then return {controls = {movieBrackets = speaker or false}} end
        if name == '/lua/ui/game/unitview.lua' then return {controls = {bg = unitView}} end
        if name == '/scfa/modules/lua/ui/griff/griffkeys.lua' then
          return {Pinned = function() return {} end, Waiting = function() return false end}
        end
        if name == '/scfa/modules/lua/ui/griff/opened.lua' then
          return {
            Shows = function(control) return control.shown == true end,
            OnScreen = function(control)
              if control == unitView and movedUnit then return unpack(movedUnit) end
              return control.Left(), control.Top(), control.Right(), control.Bottom()
            end,
          }
        end
        return others(name)
      end)");
    LoadHud();
    StandInsForFrame();
    Run(R"(
      function Griff_DraftPlans() return -1 end
      picture = import('/lua/maui/group.lua').Group()
      picture.Width:Set(1280)
      picture.Height:Set(768)
      Create(picture)
      row = groups[2]
      function At(windows)
        Frame(windows or {}, 0.1, anchors, false, false, windows)
        return row.Left() .. ' ' .. row.Top()
      end
      minimap = {0, 160, 250, 365})");
    EXPECT_EQ(Str("return At()"), "10 145");
    EXPECT_EQ(Str("return At(minimap)"), "10 367");
    // Where the player put it, it stays (hud/places.lua).
    EXPECT_EQ(Str("places.own.rail = true return At(minimap)"), "10 145");
    EXPECT_EQ(Str("places.own.rail = nil return At(minimap)"), "10 367");
    // The view of a unit that the player put under the minimap may come up there.
    EXPECT_EQ(Str("places.own.unit, movedUnit = true, {10, 380, 340, 510} return At(minimap)"), "252 145");
    EXPECT_EQ(Str("places.own.unit, movedUnit = nil, nil return At(minimap)"), "10 367");
    // A mission's speaker comes up under the minimap, and goes.
    EXPECT_EQ(
      Str(
        "speaker = import('/lua/maui/group.lua').Group() speaker.shown = true speaker.Top:Set(373) "
        "speaker.Width:Set(250) speaker.Height:Set(110) return At(minimap)"
      ),
      "252 145"
    );
    EXPECT_EQ(Str("speaker.shown = false return At(minimap)"), "10 367");
    // The minimap closed: the rail's own place, which goes with the interface's scale as before.
    EXPECT_EQ(Str("return At()"), "10 145");
    EXPECT_EQ(Str("scale = 2 return At()"), "20 290");
  }

  /**
   * opened.lua: the minimap is a window the player may keep open, a popup is not.
   */
  TEST_F(
    LuaGriffHud,
    WhatThePlayerOpenedTellsItsWindowsApart
  )
  {
    const std::string path = std::string(SCFA_GRIFF_LUA_DIR) + "/opened.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    Run(R"(
      function IsDestroyed() return false end
      function import() return {ModalBoxes = function() return {} end} end
      function Opened(left, top, right, bottom)
        local function Edge(at) return function() return at end end
        return {hidden = false, IsHidden = function(self) return self.hidden end, GetParent = function() end,
          Left = Edge(left), Top = Edge(top), Right = Edge(right), Bottom = Edge(bottom)}
      end
      minimap, popup = Opened(0, 160, 250, 365), Opened(400, 200, 800, 500)
      Add(minimap, false, true)
      Add(popup)
      function Said()
        local boxes, windows = Boxes()
        local text = table.getn(boxes) / 4 .. ' opened, windows'
        for _, value in windows do text = text .. ' ' .. value end
        return text
      end)");
    EXPECT_EQ(Str("return Said()"), "2 opened, windows 0 160 250 365");
    EXPECT_EQ(Str("minimap.hidden = true return Said()"), "1 opened, windows");
  }

  /**
   * The hook of FAF's windows: the rail moves beside each but the chat's, by the names FAF gives them.
   */
  TEST_F(
    LuaGriffHud,
    TheChatIsNoWindowTheRailMovesBeside
  )
  {
    const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/maui/window.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    Run("Window = {__init = function() end}");
    Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    Run(R"(
      function import()
        return {Add = function(_, covers, window) beside = window end, PixelsPerUnit = function() return 1 end}
      end
      function Beside(name)
        beside = nil
        Window.__init({}, { Width = {}, Height = {} }, 'title', false, true, true, false, false, name)
        return tostring(beside)
      end)");
    EXPECT_EQ(Str("return Beside('mini_ui_minimap')"), "true");
    EXPECT_EQ(Str("return Beside()"), "true");
    EXPECT_EQ(Str("return Beside('chat_window_v2')"), "false");
    EXPECT_EQ(Str("return Beside('chat_window')"), "false");
  }

  /**
   * opened.lua MenuBoxes includes modal/dropdown covers and opened panels, excluding noMenu windows (minimap) and
   * fading-out panels (`scfaLeaving`).
   */
  TEST_F(
    LuaGriffHud,
    OpenedMenuBoxesIncludesDialogsAndDropdownsAndExcludesMinimap
  )
  {
    const std::string path = std::string(SCFA_GRIFF_LUA_DIR) + "/opened.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    Run(R"(
      function IsDestroyed() return false end
      function import() return {MenuCoverBoxes = function() return {10, 20, 300, 400} end} end
      function Opened(left, top, right, bottom)
        local function Edge(at) return function() return at end end
        return {hidden = false, IsHidden = function(self) return self.hidden end, GetParent = function() end,
          Left = Edge(left), Top = Edge(top), Right = Edge(right), Bottom = Edge(bottom)}
      end
      minimap = Opened(0, 160, 250, 365)
      dipl = Opened(400, 120, 836, 540)
      fading = Opened(50, 50, 200, 200)
      fading.scfaLeaving = true
      Add(minimap, false, true, true)
      Add(dipl)
      Add(fading)
      function SaidMenu()
        local out = {}
        for _, value in MenuBoxes() do table.insert(out, tostring(value)) end
        return table.concat(out, ' ')
      end)");
    EXPECT_EQ(Str("return SaidMenu()"), "10 20 300 400 400 120 836 540");
  }

  /**
   * window.lua hook works for Touch_Screen() even when Griff_Wanted() is false, and marks only minimap as noMenu.
   */
  TEST_F(
    LuaGriffHud,
    WindowHookExcludesOnlyMinimapFromMenuBoxesAndWorksWithoutGriff
  )
  {
    const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/maui/window.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    Run("Window = {__init = function() end}");
    Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    Run(R"(
      Griff_Wanted = function() return false end
      Touch_Screen = function() return true end
      function import() return {PixelsPerUnit = function() return 1 end, Add = function(_, covers, window, noMenu)
        lastBeside = tostring(window)
        lastNoMenu = tostring(noMenu)
      end} end
      function Check(name)
        lastBeside, lastNoMenu = nil, nil
        Window.__init({}, { Width = {}, Height = {} }, 'title', false, true, true, false, false, name)
        return tostring(lastBeside) .. ':' .. tostring(lastNoMenu)
      end)");
    EXPECT_EQ(Str("return Check('mini_ui_minimap')"), "true:true");
    EXPECT_EQ(Str("return Check('chat_window_v2')"), "false:false");
    EXPECT_EQ(Str("return Check('some_window')"), "true:false");
    // What it is moved and sized by takes a finger along at once; its content scrolls.
    Run(R"(
      window = {TitleGroup = {}, tl = {}, br = {}, ClientGroup = {}}
      Window.__init(window, { Width = {}, Height = {} }, 'title', false, true, true, false, false, 'some_window')
    )");
    EXPECT_TRUE(Bool("return window.TitleGroup.TouchHandle and window.tl.TouchHandle and window.br.TouchHandle"));
    EXPECT_TRUE(Bool("return window.ClientGroup.TouchHandle == nil and window.TouchHandle == nil"));
  }
  class LuaGriffWheel : public scfa_lua_tests::LuaFixture
  {
  protected:
    void LoadFile(
      const std::string& path,
      const std::string& prefix = {}
    )
    {
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(prefix + std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }

    void SetUp() override
    {
      Run(R"(
        mode = _G
        selection = {}
        function GetSelectedUnits() return selection end
        function IsDestroyed(c) return c.destroyed end
        function Griff_Wanted() return true end
        function Touch_Screen() return true end
        function GetOptions(k) return 'griff_radial' end
        function Griff_DraftPlans() return -1 end
        function LOC(t) return t end
        function metric(v)
            local m = {n=v or 0}
            function m:Set(x) self.n=x end
            return setmetatable(m, {__call=function(self) return self.n end})
        end
        function DiskGetFileInfo(file) return true end
        function Control(parent, text)
            local c = {Left=metric(), Top=metric(), Width=metric(), Height=metric(), Depth=metric(), text=text}
            function c.Right() return c.Left() + c.Width() end
            function c.Bottom() return c.Top() + c.Height() end
            -- CMauiControl::SetHidden propagates to all children, even on a repeated Show.
            c.children={}
            if parent then table.insert(parent.children,c) end
            function c:SetHidden(value)
                self.hidden=value
                for _, child in self.children do child:SetHidden(value) end
            end
            function c:Hide() self:SetHidden(true) end
            function c:Show() self:SetHidden(false) end
            function c:GetAlpha() return self.alpha or 1 end
            function c:GetStringAdvance(t) return string.len(t)*6 end
            function c:IsHidden() return self.hidden end
            function c:IsDisabled() return self.disabled end
            function c:Destroy() self.destroyed=true end
            function c:SetText(t) self.text=t end
            function c:SetTexture(t) self.texture=t end
            function c:DisableHitTest() end
            function c:SetSolidColor() end
            function c:SetColor() end
            function c:SetDropShadow() end
            function c:GetRootFrame() return root end
            return c
        end
        function Click(c) assert(not c:IsHidden()) c:HandleEvent({Type='ButtonPress', MouseX=c.Left()+c.Width()/2,
            MouseY=c.Top()+c.Height()/2, Modifiers={Shift=true}}) end
        function PostDragger(parent, key, d) dragger=d end
        root=Control()
        root.Width:Set(1100)
        root.Height:Set(600)
        grid = {GetDimensions=function() return 7,2 end, GetItem=function(self,x,y) return self[x+(y-1)*7] end}
        blocks=0
        view=Control()
        function view:IsInputLocked() return self.locked end
        function view:HandleEvent() forwarded=true return false end
        function StartWheel()
            ui=Create(root)
            Frame({},false)
        end
        function OpenWheel()
            Click(ui.dock)
            Frame({},false)
        end
        function Unit(id)
            return {GetEntityId=function() return id end,
                GetBlueprint=function() return {BlueprintId='u', Description='Test', Defense={}} end}
        end
        local stubs = {
            Bitmap=Control, Group=Control, CreateText=Control, Dragger=Control,
            GetPixelScaleFactor=function() return 1 end,
            AtCenterIn=function() end, AtLeftBottomIn=function() end, AtRightTopIn=function() end,
            SkinnableFile=function(k) return k end, UIFile=function(k) return k end,
            GetCommandMode=function() return {} end, viewLeft=view,
            ToGroup=function(fly) focused=fly end,
            WrapText=function(t) return {t} end,
            controls={orderButtonGrid=grid},
            GriffDetailBlocks=function(bp, measure) blocks=blocks+1 return {} end,
        }
        stock = stubs
        function import(name)
            if string.find(name,'griffmode') then return mode end
            return stubs
        end
        function SelectOne()
            serial=(serial or 0)+1 selection={Unit(serial)}
        end
        function Populate()
            for i=1,10 do
                local c=Control()
                c._order='order'..i
                c._states={normal={unchecked='icon'..i}}
                c._checkState='unchecked'
                c.OnClick=function(self, modifiers) hit=self shift=modifiers.Shift end
                grid[i]=c
            end
        end
      )");
      LoadFile(std::string(SCFA_GRIFF_LUA_DIR) + "/griffmode.lua");
      LoadFile(std::string(SCFA_GRIFF_LUA_DIR) + "/griffwheel.lua");
    }

    void FactoryPanel()
    {
      LoadFile(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/construction.lua", R"(
        function Factory(id, kind)
            local unit = Unit(id)
            function unit:IsInCategory(category) return category == (kind or 'FACTORY') end
            return unit
        end
        function Switch(texture)
            local c = Control()
            c.icon = Control(c)
            c.icon.OnTexture = texture
            c._checkState = 'unchecked'
            function c:IsChecked() return self._checkState == 'checked' end
            function c:OnClick(modifiers)
                self._checkState = self:IsChecked() and 'unchecked' or 'checked'
                hit, shift = self, modifiers.Shift
            end
            return c
        end
        selection = {Factory(1), Factory(2, 'EXTERNALFACTORY')}
        production = {selection=selection}
        tech = {ID='t1'}
        local sortedOptions, activeTab = production, tech
        local nestedTabKey = {t1='construction', t3='construction'}
        local controls = stock.controls
        pause, loop = Switch('pause-icon'), Switch('repeat-icon')
        controls.extraBtn2, controls.extraBtn1 = pause, loop
        controls.constructionTab = Switch('build')
        controls.constructionTab._checkState = 'checked'
      )");
      Run(R"(
        stock.GriffProductionControls = GriffProductionControls
        Populate()
        for i=7,10 do grid[i]=nil end
        root.Height:Set(800)
        StartWheel()
        OpenWheel()
      )");
    }
  };

  TEST_F(
    LuaGriffWheel,
    FactoryUsesLiveProductionButtonsAndShowsTheirStates
  )
  {
    FactoryPanel();
    Run(R"(
      assert(table.getn(ui.orders)==8 and ui.orders[6]==grid[6] and ui.more:IsHidden())
      assert(ui.icons[7].texture=='pause-icon' and ui.icons[8].texture=='repeat-icon')
      assert(ui.icons[7].mark:IsHidden() and ui.icons[8].mark:IsHidden())
      Click(ui.hub)
      dragger:OnRelease(ui.dial.Left()+ui.side/2-ui.radius,ui.dial.Top()+ui.side/2)
      assert(hit==pause and shift and pause:IsChecked() and not ui.open)
      Frame({},false)
      assert(ui.action.caption=='Paused')
      OpenWheel()
      assert(ui.icons[7].name.caption=='Resume' and not ui.icons[7].mark:IsHidden())
      Click(ui.hub)
      dragger:OnRelease(ui.dial.Left()+ui.side/2-ui.radius,ui.dial.Top()+ui.side/2)
      assert(not pause:IsChecked())
      OpenWheel()
      local clickRepeat = {Type='ButtonPress', MouseX=ui.dial.Left()+ui.side/2-80,
          MouseY=ui.dial.Top()+ui.side/2-80, Modifiers={}}
      ui.ring:HandleEvent(clickRepeat)
      assert(hit==loop and loop:IsChecked() and not ui.open)
      OpenWheel()
      assert(not ui.icons[8].mark:IsHidden())
      ui.ring:HandleEvent(clickRepeat)
      assert(not loop:IsChecked())
    )");
  }

  TEST_F(
    LuaGriffWheel,
    NeverForwardsRepeatToSaveTemplateOrAnOldSelection
  )
  {
    FactoryPanel();
    Run(R"(
      Click(ui.hub)
      tech.ID='templates'
      loop.OnClick=function() saved=true end
      dragger:OnRelease(ui.dial.Left()+ui.side/2-80,ui.dial.Top()+ui.side/2-80)
      assert(not saved and not hit)
      Frame({},false)
      assert(ui.orders[7]==pause and not ui.orders[8])
      tech.ID='t3'
      production.selection={Factory(31)}
      Frame({},false)
      assert(table.getn(ui.orders)==6)
      production.selection=selection
      stock.controls.constructionTab._checkState='unchecked'
      Frame({},false)
      assert(table.getn(ui.orders)==6)
    )");
  }

  TEST_F(
    LuaGriffWheel,
    ProductionSkipsUnavailableControlsAndMixedGroups
  )
  {
    FactoryPanel();
    Run(R"(
      pause.disabled=true
      loop:Hide()
      Frame({},false)
      assert(table.getn(ui.orders)==6)
      pause.disabled=false
      loop:Show()
      Populate()
      Frame({},false)
      assert(table.getn(ui.orders)==12 and ui.orders[10]==grid[10])
      Click(ui.more)
      Frame({},false)
      assert(ui.icons[3].texture=='pause-icon' and ui.icons[4].texture=='repeat-icon')
      selection={selection[1],Unit(3)}
      production.selection=selection
      Frame({},false)
      OpenWheel()
      assert(table.getn(ui.orders)==10 and not ui.pause and not ui.loop)
    )");
  }

  TEST_F(
    LuaGriffWheel,
    SecondLayoutInTouchSettingsKeepsTheGriffGestureEngine
  )
  {
    const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua";
    LoadFile(path, R"(
      __language='DE'
      options={gameplay={items={}}}
      function WARN() end
      function Touch_SetScheme(value) scheme=value end
    )");
    Run("entry=options.gameplay.items[1] states=entry.custom.states");
    EXPECT_EQ(Str("return entry.key"), "touch_scheme");
    EXPECT_EQ(Str("return entry.default"), "griff");
    EXPECT_EQ(Str("return states[1].key"), "griff");
    EXPECT_EQ(Str("return states[2].key"), "griff_radial");
    EXPECT_EQ(Str("return states[3].key"), "griff_enhanced");
    EXPECT_EQ(Str("return states[2].text"), "Griff - Command wheel"); // named with the rows (optionhelp.lua)
    Run("entry.set(entry.key,states[2].key,true)");
    EXPECT_TRUE(Bool("return Active() and scheme=='griff'"));
    Run("entry.set(entry.key,states[1].key,false)");
    EXPECT_TRUE(Bool("return not Active() and scheme=='griff'"));
    LoadFile(path, "Touch_Screen=nil options={gameplay={items={}}}\n");
    EXPECT_TRUE(
      Bool("for _,v in options.gameplay.items do if v.key=='touch_scheme' then return false end end return true")
    );
  }

  TEST_F(
    LuaGriffWheel,
    SharesGesturesButNotTheLayoutOrInfoState
  )
  {
    EXPECT_TRUE(Bool("return Active()"));
    EXPECT_EQ(Str("return Set('griff_radial')"), "griff");
    Run("SelectOne() Populate() StartWheel()");
    EXPECT_TRUE(Bool("return running and not info and blocks==0"));
    Run("Click(ui.info) Frame({},false) Frame({},false)");
    EXPECT_TRUE(Bool("return info and blocks==1"));
    Run("Click(ui.close) Frame({},false) SelectOne() Frame({},false)");
    EXPECT_TRUE(Bool("return not info and blocks==1"));
    Run("Click(ui.info) Frame({},false) SelectOne() Frame({},false)");
    EXPECT_TRUE(Bool("return not info and blocks==2"));
    EXPECT_EQ(Str("return Set('griff')"), "griff");
    EXPECT_FALSE(Bool("return Active() or running or info"));
    EXPECT_EQ(Str("return Set('mouse')"), "mouse");
    EXPECT_EQ(Str("return Set('off')"), "off");
  }

  TEST_F(
    LuaGriffWheel,
    OnlyContractsStockOrdersAndStillDispatchesLiveButtons
  )
  {
    Run(R"(
      SelectOne() Populate()
      local bg=Control()
      stock.controls.bg=bg
      stock.Contract=function() bg:Hide() end
      stock.Expand=function() bg:Show() end
      for i=1,10 do table.insert(bg.children,grid[i]) end
      grid[1]:Hide()
      grid[2].disabled=true
      StartWheel()
      assert(bg:IsHidden() and grid[3]:IsHidden())
      OpenWheel()
      assert(ui.orders[1]==grid[3] and table.getn(ui.orders)==8)
      Click(ui.hub)
      local c=ui.hub
      dragger:OnRelease(c.Left()+c.Width()/2,c.Top()+c.Height()/2-100)
      assert(hit==grid[3])
      Close()
      assert(not bg:IsHidden())
    )");
  }

  TEST_F(
    LuaGriffWheel,
    SecondPageAndChangesWithinAGroup
  )
  {
    Run(R"(
      SelectOne() Populate() selection[2]=Unit(20)
      StartWheel() OpenWheel()
      Click(ui.more) Frame({},false)
      selection={Unit(serial),Unit(20)}
      Frame({},false)
      assert(ui.more.label.text=='2 / 2 >' and ui.icons[1].texture=='icon9' and ui.icons[3]:IsHidden())
      Click(ui.hub)
      local c=ui.hub
      dragger:OnRelease(c.Left()+c.Width()/2,c.Top()+c.Height()/2-100)
    )");
    EXPECT_TRUE(Bool("return hit==grid[9] and not info"));
    Run("Click(ui.info) Frame({},false) selection={selection[1],Unit(30)} Frame({},false)");
    EXPECT_FALSE(Bool("return info"));
  }

  TEST_F(
    LuaGriffWheel,
    ReorderingDoesNotResetThePageAndAChangedSelectionCannotIssueAnOldOrder
  )
  {
    Run(R"(
      selection={Unit(1),Unit(2)} Populate() StartWheel() OpenWheel()
      Click(ui.more) Frame({},false)
      selection={Unit(2),Unit(1)} Frame({},false)
      assert(ui.open and ui.bank==1 and ui.icons[1].texture=='icon9')
      Click(ui.hub)
      selection={Unit(3),Unit(2)}
      local c=ui.hub
      dragger:OnRelease(c.Left()+c.Width()/2,c.Top()+c.Height()/2-100)
      Frame({},false)
      assert(not hit and not ui.open)
    )");
  }

  TEST_F(
    LuaGriffWheel,
    CardCanBringTheSelectionBackWithoutIssuingAnOrder
  )
  {
    Run(R"(
      SelectOne() Populate() StartWheel() OpenWheel()
      ui.dock:HandleEvent({Type='ButtonDClick',Modifiers={Left=true}})
      assert(focused==1 and not ui.open and not info and not hit)
      focused=nil
      ui.dock:HandleEvent({Type='ButtonPress',Modifiers={Right=true}})
      assert(focused==1 and not ui.open and not hit)
    )");
  }

  TEST_F(
    LuaGriffWheel,
    LayoutChangeMovesTheShortcutAndCancelsTheOldGesture
  )
  {
    Run(R"(
      SelectOne() Populate() StartWheel() OpenWheel() Click(ui.hub)
      local old=view
      view=Control()
      function view:IsInputLocked() return false end
      stock.viewLeft=view
      Frame({},false)
      dragger:OnRelease(400,200)
      assert(not hit and not ui.open and not ui.dock:IsHidden())
      local event={Type='ButtonPress',MouseX=400,MouseY=200,Modifiers={Ctrl=true,Middle=true}}
      assert(not old:HandleEvent(event) and forwarded)
      assert(view:HandleEvent(event) and ui.open)
    )");
  }

  TEST_F(
    LuaGriffWheel,
    UsesLiveButtonsAndRejectsAnObsoleteGesture
  )
  {
    Run(R"(
      Populate() SelectOne() ui=Create(root)
      grid[1].disabled=true
      grid[2]:Hide()
      Frame({},false)
      function DragNorth()
          local c=ui.hub
          dragger:OnRelease(c.Left()+c.Width()/2, c.Top()+c.Height()/2-100)
      end
      OpenWheel() Click(ui.hub) DragNorth()
    )");
    EXPECT_TRUE(Bool("return hit==grid[3] and shift"));
    Run("hit=nil OpenWheel() Click(ui.hub) Populate() Frame({},false) DragNorth()");
    EXPECT_TRUE(Bool("return hit==nil and table.getn(ReadOrders(grid))==10"));
    Run("Click(ui.hub) SelectOne() DragNorth()");
    EXPECT_TRUE(Bool("return hit==nil"));
    Run("Frame({},false) OpenWheel() Click(ui.hub) Close() DragNorth()");
    EXPECT_TRUE(Bool("return hit==nil and not running"));
    EXPECT_EQ(Num("return Direction(90,0,90)"), 3);
    EXPECT_TRUE(Bool("return Direction(0,0,100)==nil and Direction(500,500,100)==nil"));
  }

  TEST_F(
    LuaGriffWheel,
    AClosedWheelSkipsTheGridAndShowsOnlyRealMixedOrders
  )
  {
    Run(R"(
      Populate() SelectOne()
      root.Width:Set(2560) root.Height:Set(1536)
      local get=grid.GetItem
      grid.GetItem=function() error('scanned closed wheel') end
      StartWheel()
      assert(not ui.dock:IsHidden() and ui.dial:IsHidden() and ui.more:IsHidden())
      grid.GetItem=get
      OpenWheel()
      assert(ui.info.Top() > ui.dial.Bottom() and ui.more.Top() > ui.dial.Bottom())
      grid[2]._mixedIcon=Control()
      grid[4].mixedModeIcon=Control()
      grid[4].mixedModeIcon.alpha=0
      Frame({},false)
    )");
    EXPECT_TRUE(Bool("return ui.icons[1].mixed:IsHidden() and not ui.icons[2].mixed:IsHidden()"));
    EXPECT_TRUE(Bool("return ui.icons[4].mixed:IsHidden()"));
    Run("Click(ui.info) Frame({},false) Frame({},false)");
    EXPECT_TRUE(Bool("return info and not ui.panel:IsHidden() and ui.dial:IsHidden() and ui.previous:IsHidden()"));
    Run("Click(ui.info) Frame({},false)");
    EXPECT_TRUE(Bool("return not info and ui.panel:IsHidden() and ui.dial:IsHidden()"));
  }

  TEST_F(
    LuaGriffWheel,
    MapShortcutAndCancellingLeaveNormalMouseInputAlone
  )
  {
    Run(R"(
      Populate() SelectOne() StartWheel()
      mouse={Type='ButtonPress',MouseX=400, MouseY=200,Modifiers={Middle=true}}
      assert(not view:HandleEvent(mouse) and forwarded)
      mouse.Modifiers.Ctrl=true
      assert(view:HandleEvent(mouse))
      Frame({},false)
      assert(ui.open and not ui.dial:IsHidden())
      assert(view:HandleEvent({Type='ButtonPress',Modifiers={Left=true}}))
    )");
    EXPECT_TRUE(Bool("return not ui.open and not hit"));
    Run("OpenWheel() view.locked=true Frame({},false)");
    EXPECT_TRUE(Bool("return not ui.open and ui.dock:IsHidden()"));
    Run("Close() forwarded=false view:HandleEvent(mouse)");
    EXPECT_TRUE(Bool("return forwarded"));
  }

  TEST_F(
    LuaGriffWheel,
    CompactRolloverReturnsInClassicGriff
  )
  {
    LoadFile(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/unitview.lua", R"(
      local controls={}
      function CreateUI()
          bg={alpha=1}
          function bg:GetAlpha() return self.alpha end
          function bg:SetAlpha(n) self.alpha=n end
          function bg:OnFrame(delta) self.alpha=delta end
          controls.bg=bg
      end
    )");
    Run("CreateUI() running=true bg:OnFrame(1)");
    EXPECT_EQ(Num("return bg.alpha"), 0);
    Run("Set('griff') bg:OnFrame(1)");
    EXPECT_EQ(Num("return bg.alpha"), 1);
  }

  TEST_F(
    LuaGriffWheel,
    DetailCaptureDoesNotOpenOnHoverOrChangeProfileOptions
  )
  {
    LoadFile(std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/unitviewdetail.lua", R"(
      local options = {gui_render_armament_detail=0}
      function OriginalOption() return options.gui_render_armament_detail end
      function Show(bp) shown=bp end
      function CreateLines(c,b) c.stock=b end
      function WrapAndPlaceText(bp,builder,id,c)
          assert(options.gui_render_armament_detail==1)
          if bp.fail then error('fixture') end
          CreateLines(c,{{lines={'DPS'}}})
      end
    )");
    Run("Show('classic') running=true Show('closed')");
    EXPECT_TRUE(Bool("return shown=='classic' and not preview and not info"));
    Run("info=true Show('preview')");
    EXPECT_TRUE(Bool("return preview=='preview' and shown=='classic'"));
    EXPECT_EQ(Str("return GriffDetailBlocks({}, {})[1].lines[1]"), "DPS");
    EXPECT_EQ(Num("return OriginalOption()"), 0);
    Run("ok=pcall(GriffDetailBlocks,{fail=true},{}) stock={} CreateLines(stock,'normal')");
    EXPECT_TRUE(Bool("return not ok and OriginalOption()==0 and stock.stock=='normal'"));
  }
} // namespace
