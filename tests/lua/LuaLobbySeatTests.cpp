// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// An observer's "become a player" button in the classic lobby (data/scfa/lua/ui/lobby/lobby.lua) lists the open seats;
// the pick goes out as FAF's seat request, and only while that seat is still open. In scfa-re's own lobby screen
// (data/scfa/modules/lua/ui/room/roomview.lua) a double click on an empty seat's row takes it, and a click on its start
// position on the map; a click on any part of a row opens the slot's menu there, and pointing at it lights its start
// position.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbySeat : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      Run(R"(
        observer = true
        function IsObserver() return observer end
        gameInfo.firstUpdateAvailableSlotsDone = true
        restoring = false
        lobbyImports['/scfa/modules/lua/ui/lobby/restore.lua'] = { Active = function() return restoring end }
        numOpenSlots = 8
        seats = { 2, 5 }
        lobbyImports['/scfa/modules/lua/ui/room/roomview.lua'] = {
          OpenSeats = function(info, count) return seats end,
          Current = function() return currentView end,
        }
        lobbyImports['/scfa/modules/lua/ui/launcher/widgets.lua'] = {
          Dropdown = function(anchor, items, onPick)
            shown = { anchor = anchor, items = items, pick = onPick }
            return shown
          end,
        }
        requests = {}
        function DoSlotBehavior(slot, key) table.insert(requests, key .. ' ' .. slot) end
        chat = {}
        function AddChatText(text) table.insert(chat, text) end
        stockClicks = 0
        GUI.becomeObserver = { OnClick = function() stockClicks = stockClicks + 1 end }
        CreateUI(8)
      )");
    }
  };

  TEST_F(
    LuaLobbySeat,
    AnObserverPicksAnOpenSeatAndThePickGoesOutAsASeatRequest
  )
  {
    Run(R"(
      GUI.becomeObserver:OnClick()
      labels = {}
      for i, item in shown.items do labels[i] = item[1] end
      shown.pick(shown.items[2])
    )");
    EXPECT_EQ(Str("return table.concat(labels, ',')"), "Slot 2,Slot 5");
    EXPECT_TRUE(Bool("return shown.anchor == GUI.becomeObserver"));
    EXPECT_EQ(Str("return table.concat(requests, ',')"), "occupy 5");
    EXPECT_EQ(Num("return stockClicks"), 0.0);
  }

  TEST_F(
    LuaLobbySeat,
    ASeatTakenWhileTheListWasOpenSendsNoRequest
  )
  {
    Run(R"(
      GUI.becomeObserver:OnClick()
      seats = { 2 }
      shown.pick(shown.items[2])
    )");
    EXPECT_EQ(Num("return table.getn(requests)"), 0.0);
  }

  TEST_F(
    LuaLobbySeat,
    APlayerGetsFafsButtonAndAFullLobbySaysSo
  )
  {
    Run("observer = false GUI.becomeObserver:OnClick()");
    EXPECT_EQ(Num("return stockClicks"), 1.0);
    EXPECT_TRUE(Bool("return shown == nil"));
    Run("observer = true seats = {} GUI.becomeObserver:OnClick()");
    EXPECT_EQ(Str("return chat[1]"), "No open player slots.");
    EXPECT_TRUE(Bool("return shown == nil"));
  }

  TEST_F(
    LuaLobbySeat,
    BeforeTheFirstSlotUpdateAndInARestoredGameFafsRequestGoesOut
  )
  {
    Run("gameInfo.firstUpdateAvailableSlotsDone = nil GUI.becomeObserver:OnClick()");
    EXPECT_EQ(Num("return stockClicks"), 1.0);
    Run("gameInfo.firstUpdateAvailableSlotsDone = true restoring = true GUI.becomeObserver:OnClick()");
    EXPECT_EQ(Num("return stockClicks"), 2.0);
    EXPECT_TRUE(Bool("return shown == nil"));
  }

  TEST_F(
    LuaLobbySeat,
    InTheRoomViewTheListOpensAtItsObserveButtonAndItsTestCanPick
  )
  {
    Run(R"(
      currentView = { classic = false, observe = { name = 'room observe' } }
      GUI.becomeObserver:OnClick({ Right = true })
      GUI.scfaSeatList.Pick(GUI.scfaSeatList.seats[1])
    )");
    EXPECT_TRUE(Bool("return shown.anchor == currentView.observe"));
    EXPECT_TRUE(Bool("return GUI.scfaSeatList.menu == shown"));
    EXPECT_EQ(Str("return table.concat(requests, ',')"), "occupy 2");
  }

  /**
   * The room's own row of seat 2 and its map with three start positions, over a lobby where this player has seat 1.
   */
  class LuaRoomSeat : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      // Which click of the mouse a press is: the launcher's own function, with the clock standing still.
      std::ifstream widgetsFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/widgets.lua", std::ios::binary);
      const std::string widgets{std::istreambuf_iterator<char>(widgetsFile), std::istreambuf_iterator<char>()};
      const std::size_t from = widgets.find("local pressed = setmetatable");
      const std::size_t to = widgets.find("\nend", from);
      ASSERT_NE(to, std::string::npos);
      Run("function GetSystemTimeSeconds() return 0 end " + widgets.substr(from, to + 4 - from));
      Run(
        R"(
        realClicks = Clicks
        local prop = setmetatable({ Set = function() end }, { __call = function() return 100 end })
        function control()
          return setmetatable({ DisableHitTest = function() end }, { __index = function(_, key)
            return key ~= 'player' and prop or nil
          end })
        end
        function Edge()
          local value
          return setmetatable({ Set = function(_, to) value = to end }, { __call = function() return value() end })
        end
        parts = setmetatable({
          Colors = {}, Scale = function(n) return n end, Touch = function() return touch end,
          HitArea = function(under, handler)
            under.hit = handler
            under.area = { Left = Edge(), Right = Edge(), Top = Edge(), Bottom = Edge(), Depth = prop }
            return under.area
          end,
          Tip = function()
            return { Say = function(_, text) said = text end, Quiet = function() said = nil end }
          end,
          Clicks = realClicks,
          Dropdown = function(anchor, items, pick, opts) menuAnchor, menu, menuPick, menuOpts = anchor, items, pick, opts end,
          Can = function() return friends end, -- Steam friends to invite
          Open = function(anchor, _, _, _, opts) menuAnchor, menu, menuOpts = anchor, 'friends', opts end,
          Button = function(_, _, onPress)
            local button = control()
            button.press = onPress
            return button
          end,
        }, { __index = function() return control end })
        function import() return parts end
        waiting = {}
        function ForkThread(work) table.insert(waiting, work) end
        function WaitSeconds() end
        function IsDestroyed() return false end
      )" +
        source +
        R"(
        info = {
          PlayerOptions = { { Human = true, OwnerID = 'me' } }, ClosedSlots = {}, GameOptions = { TeamSpawn = 'fixed' },
        }
        host, mySlot, asked, fafClicks = false, 1, {}, {}
        room = setmetatable({ api = {
          GameInfo = function() return info end,
          LocalSlot = function() return mySlot end,
          IsHost = function() return host end,
          SlotMenu = function() return menuKeys, menuKeys end,
          SlotAction = function(slot, key, _, meant) table.insert(asked, key .. slot .. tostring(meant)) end,
          LocalPlayerID = function() return 'me' end,
        } }, LobbyView)
        function LOC(text) return text end
        menuKeys = { 'occupy' }
        row = MakeSlotRow(room, {}, 2, 'wide')
        room.rows = { [2] = row }
        current = room

        markers = {}
        local at = { 50, 70, 300 }
        for index = 1, 3 do
          local slot = index
          local x = at[slot]
          markers[slot] = {
            Left = function() return x end, Right = function() return x + 8 end, Width = function() return 8 end,
            Top = function() return 100 end, Bottom = function() return 110 end, Height = function() return 10 end,
            IsEnabled = function() return not hidden end,
            OnClick = function() table.insert(fafClicks, tostring(slot)) end,
            OnRightClick = function() table.insert(fafClicks, 'right' .. slot) end,
            markerOverlay = { OnRolloverEvent = function(_, state) rollover = state .. slot end,
              Width = function() return drawn or 20 end, Height = function() return 20 end },
          }
        end
        picture = 370
        room.preview = { startPositions = markers, Width = function() return picture end }
      )"
      );
      Run(R"(
        function Mouse(control, kind, button)
          return control:hit({ Type = kind, MouseX = 7, MouseY = 9, Modifiers = { [button or 'Left'] = true } })
        end
        -- The second click of a double one: the open list's cover has it, closes the list and says so.
        function SecondClick()
          menu = nil
          menuOpts.onDoubleClick()
        end
        -- What was waited for is over.
        function Later()
          local due = waiting
          waiting = {}
          for _, work in due do work() end
        end
        function Asked() return table.concat(asked, ',') end
        function FafClicks() return table.concat(fafClicks, ',') end
      )");
    }
  };

  TEST_F(
    LuaRoomSeat,
    OneClickOpensTheMenuAtOnce
  )
  {
    Run("Mouse(row, 'ButtonPress')");
    EXPECT_EQ(Str("return menu and menu[1].key"), "occupy");
    EXPECT_EQ(Num("return table.getn(waiting)"), 0.0) << "nothing stands between the press and the menu";
    EXPECT_EQ(Str("return Asked()"), "");
    Run("menu = nil info.ClosedSlots[2] = true Mouse(row, 'ButtonPress')");
    EXPECT_TRUE(Bool("return menu ~= nil"));
    Run("menu, info.ClosedSlots[2] = nil, nil Mouse(row, 'ButtonPress', 'Right')");
    EXPECT_TRUE(Bool("return menu ~= nil and menuOpts.onDoubleClick == nil"));
  }

  TEST_F(
    LuaRoomSeat,
    TheSecondClickTakesTheSeatOnce
  )
  {
    Run("Mouse(row, 'ButtonPress') SecondClick()");
    EXPECT_EQ(Str("return Asked()"), "occupy2false");
    EXPECT_TRUE(Bool("return menu == nil and said == nil"));
    EXPECT_EQ(Num("return table.getn(waiting)"), 0.0);
  }

  /**
   * A window's cross can lie over the row: the first click closes the window, and the row gets the second.
   */
  TEST_F(
    LuaRoomSeat,
    ASecondClickWhoseFirstWasOnAWindowTakesNoSeat
  )
  {
    Run("Mouse(row, 'ButtonDClick') Later()");
    EXPECT_EQ(Str("return Asked()"), "");
    Run("room:WidenMapMarkers() Mouse(markers[3], 'ButtonDClick')");
    EXPECT_EQ(Str("return FafClicks()"), "");
    EXPECT_TRUE(Bool("return menu == nil and said == nil"));
    // Both on the row, whose menu had nothing to show.
    Run("Mouse(row, 'ButtonPress') menu = nil Mouse(row, 'ButtonDClick')");
    EXPECT_EQ(Str("return Asked()"), "occupy2false");
  }

  TEST_F(
    LuaRoomSeat,
    ASeatTakenBetweenTheClicksIsNotAskedFor
  )
  {
    Run("Mouse(row, 'ButtonPress') info.PlayerOptions[2] = { Human = true } SecondClick()");
    EXPECT_EQ(Str("return Asked()"), "");
    EXPECT_TRUE(Bool("return menu == nil and said == nil"));
    // The same without a menu, whose cover would have had the second click.
    Run("Mouse(row, 'ButtonDClick')");
    EXPECT_EQ(Str("return Asked()"), "");
  }

  TEST_F(
    LuaRoomSeat,
    AReadyPlayerIsToldWhyTheSeatStaysEmpty
  )
  {
    Run("info.PlayerOptions[1].Ready = true Mouse(row, 'ButtonPress') SecondClick()");
    EXPECT_EQ(Str("return Asked()"), "");
    EXPECT_EQ(Str("return said"), "You are ready. Press Not ready first to change your seat.");
    Run("Later()");
    EXPECT_TRUE(Bool("return said == nil")); // it goes by itself
    // FAF leaves a ready guest nothing in the menu: one click says it too.
    Run("menuKeys = {} Mouse(row, 'ButtonPress')");
    EXPECT_EQ(Str("return said"), "You are ready. Press Not ready first to change your seat.");
    Run("said = nil Mouse(row, 'ButtonPress', 'Right')");
    EXPECT_TRUE(Bool("return said ~= nil and menu == nil"));
  }

  /**
   * FAF's own click takes the seat, for a host, a guest and an observer. It would take a second one for the start of a
   * swap of the seat that the first one took.
   */
  TEST_F(
    LuaRoomSeat,
    AClickOnAnEmptyStartPositionIsFafsAndADoubleClickIsOne
  )
  {
    Run("host = true room:WidenMapMarkers() Mouse(markers[2], 'ButtonPress')");
    EXPECT_EQ(Str("return FafClicks()"), "2");
    Run("mySlot, info.PlayerOptions = 2, { [2] = info.PlayerOptions[1] } Mouse(markers[2], 'ButtonDClick')");
    EXPECT_EQ(Str("return FafClicks()"), "2");
    // A guest's second click can come before the host's answer.
    Run("Mouse(markers[3], 'ButtonPress') Mouse(markers[3], 'ButtonDClick')");
    EXPECT_EQ(Str("return FafClicks()"), "2,3");
    // The swap of two players and the host's right click stay FAF's.
    Run("info.PlayerOptions[1] = { Human = true } Mouse(markers[1], 'ButtonPress') Mouse(markers[2], 'ButtonPress')");
    Run("Mouse(markers[3], 'ButtonPress', 'Right') Mouse(markers[3], 'MouseEnter')");
    EXPECT_EQ(Str("return FafClicks()"), "2,3,1,2,right3");
    EXPECT_EQ(Str("return rollover"), "enter3");
    EXPECT_TRUE(Bool("return said == nil"));
  }

  TEST_F(
    LuaRoomSeat,
    AStartPositionThatCannotBeChosenSaysWhy
  )
  {
    Run("room:WidenMapMarkers() info.GameOptions.TeamSpawn = 'random' Mouse(markers[2], 'ButtonPress')");
    EXPECT_EQ(
      Str("return said"),
      "The game picks everyone's start position at launch. You can choose one only with Spawn on Fixed."
    );
    Run("info.PlayerOptions[1].Ready = true Mouse(markers[2], 'ButtonPress')");
    EXPECT_EQ(Str("return said"), "You are ready. Press Not ready first to change your seat.");
    Run("info.ClosedSlots[3] = true Mouse(markers[3], 'ButtonPress')");
    EXPECT_EQ(Str("return said"), "Seat 3 is closed.");
    EXPECT_EQ(Str("return FafClicks()"), "");
    // With teams given out by hand the host's clicks are for those, one after the other.
    Run("said = nil host = true info.GameOptions.AutoTeams = 'manual'");
    Run("Mouse(markers[2], 'ButtonPress') Mouse(markers[2], 'ButtonDClick')");
    EXPECT_EQ(Str("return FafClicks()"), "2,2");
    EXPECT_TRUE(Bool("return said == nil"));
  }

  /**
   * Marks 20 apart share the way between them; one that stands alone has all of it, more of it for a finger and on the
   * large picture of a 4K screen.
   */
  TEST_F(
    LuaRoomSeat,
    AStartPositionIsHitAroundItsMarkAndNeverInTheNextOnesPlace
  )
  {
    Run("room:WidenMapMarkers()");
    EXPECT_EQ(Num("return markers[1].area.Right()"), 64.0);
    EXPECT_EQ(Num("return markers[2].area.Left()"), 64.0);
    EXPECT_EQ(Num("return markers[3].area.Right() - markers[3].area.Left()"), 32.0);
    EXPECT_EQ(Num("return markers[3].area.Bottom() - markers[3].area.Top()"), 32.0);
    Run("touch = true room:WidenMapMarkers()");
    EXPECT_EQ(Num("return markers[3].area.Right() - markers[3].area.Left()"), 44.0);
    Run("picture = 1200 room:WidenMapMarkers()");
    EXPECT_EQ(Num("return markers[3].area.Right() - markers[3].area.Left()"), 100.0);
    EXPECT_EQ(Num("return markers[2].area.Left()"), 64.0);
    // Wherever its picture is seen (a large map's marks).
    Run("drawn = 160 room:WidenMapMarkers()");
    EXPECT_EQ(Num("return markers[3].area.Right() - markers[3].area.Left()"), 160.0);
    Run("hidden = true markers[1].area = nil room:WidenMapMarkers()");
    EXPECT_TRUE(Bool("return markers[1].area == nil")); // a map that hides its marks
  }

  /**
   * Every place of the row that takes the mouse, for an open seat, a computer player and another player.
   */
  constexpr const char* kPartsOfARow = R"(
    rowParts = { row = row, cpu = row.parts.cpu, team = row.parts.team, faction = row.parts.faction,
      colour = row.parts.swatch, ready = row.parts.ready }
    for name, part in rowParts do assert(part.hit, name) end
    function Holds(player) info.PlayerOptions[2], row.player = player, player end
    ai, guest = { Human = false, OwnerID = 'me' }, { Human = true, OwnerID = 'guest' }
  )";

  TEST_F(
    LuaRoomSeat,
    EveryPartOfASlotTakesTheClick
  )
  {
    Run(kPartsOfARow);
    Run(R"(
      for _, player in { false, ai, guest } do
        Holds(player or nil)
        for name, part in rowParts do
          for _, button in { 'Left', 'Right' } do
            menu = nil
            assert(Mouse(part, 'ButtonPress', button) and menu, name .. ' ' .. button)
            assert(menuOpts.mouseX == 7 and menuOpts.mouseY == 9, name .. ' ' .. button)
            assert((menuOpts.onDoubleClick ~= nil) == (not player and button == 'Left'), name .. ' ' .. button)
          end
        end
      end
      -- What the player may change keeps its own left click; the right one opens the menu there too.
      function room:OpenPicker(kind) picked = kind end
      row.can = { team = true }
      menu = nil
      assert(Mouse(row.parts.team, 'ButtonPress') and picked == 'team' and not menu)
      assert(Mouse(row.parts.team, 'ButtonPress', 'Right') and menu)
      -- Nothing to choose: the click stays free, and the arrow isn't there either.
      menuKeys, menu, row.can = {}, nil, nil
      for name, part in rowParts do
        assert(not Mouse(part, 'ButtonPress') and not Mouse(part, 'ButtonPress', 'Right') and not menu, name)
      end
      assert(not room:HasSlotMenu(2))
    )");
  }

  TEST_F(
    LuaRoomSeat,
    TheSlotMenuOpensAtTheArrow
  )
  {
    Run(R"(
      row.parts.menu.press()
      assert(menu and menuAnchor == row.parts.menu and menuOpts.alignRight and not menuOpts.mouseX)
      -- The lists that follow from it open there too, and from a click where it was.
      room.api.CanSetResourceBonus = function() return true end
      room.api.ResourceBonusChoices = function() return { 'scfa_bonus_1' }, { '+100 %' } end
      friends = true
      local function Pick(key)
        for _, item in menu do
          if item.key == key then menuPick(item) return end
        end
        error('no ' .. key)
      end
      row.parts.menu.press() Pick('scfa_steam')
      assert(menu == 'friends' and menuAnchor == row.parts.menu and menuOpts.alignRight and menuOpts.width == 280)
      Mouse(row, 'ButtonPress') Pick('scfa_steam')
      assert(menu == 'friends' and menuOpts.mouseX == 7 and menuOpts.mouseY == 9 and not menuOpts.onDoubleClick)
      info.PlayerOptions[2] = { Human = false, OwnerID = 'me' }
      row.player = info.PlayerOptions[2]
      Mouse(row, 'ButtonPress') Pick('scfa_income')
      assert(menuOpts.mouseX == 7 and menuOpts.mouseY == 9 and not menuOpts.onDoubleClick)
    )");
  }

  /**
   * Pointing at a start position lights its row (LuaLobbyRoomTests.cpp); this is the other way.
   */
  TEST_F(
    LuaRoomSeat,
    PointingAtASlotLightsItsStartPosition
  )
  {
    Run(kPartsOfARow);
    Run(R"(
      room.SimSpeedTip = function() end
      local painted = 0
      function room:PaintSlot(painting) painted, painting.lit = painted + 1, room.pointedSlot == painting.slot end
      room.preview.IsHidden = function() return hiddenMap end
      for index = 1, 3 do
        local slot = index
        markers[slot].indicator = {
          Play = function() markers[slot].lit = true end,
          Stop = function() markers[slot].lit = false end,
        }
      end
      function Lit()
        local text = row.lit and 'row' or ''
        for slot = 1, 3 do text = text .. (markers[slot].lit and slot or '') end
        return text
      end
      for name, part in rowParts do
        Mouse(part, 'MouseEnter')
        assert(Lit() == 'row2', name .. ': ' .. Lit())
        Mouse(part, 'MouseExit')
        assert(Lit() == '', name .. ': ' .. Lit())
      end
      row.parts.menu.onHover(true)
      assert(Lit() == 'row2')
      row.parts.menu.onHover(false)
      assert(Lit() == '')

      -- From the name to the team: the engine tells the one left first. A late exit of another slot changes nothing.
      Mouse(row, 'MouseEnter') Mouse(row, 'MouseExit') Mouse(row.parts.team, 'MouseEnter')
      assert(Lit() == 'row2' and row.overPart == 'team')
      room:PointAway(3)
      assert(Lit() == 'row2')
      painted = 0
      room:PointAt(3) -- its row isn't there
      assert(Lit() == '3' and painted == 1 and rawget(row, 'overPart') == nil)
      room:PointAt(nil)
      assert(Lit() == '')

      -- The numbers name no place then, and nothing may draw over the page that stands where the map was.
      info.GameOptions.TeamSpawn = 'random'
      Mouse(row, 'MouseEnter')
      assert(Lit() == 'row')
      Mouse(row, 'MouseExit')
      info.GameOptions.TeamSpawn, hiddenMap = 'fixed', true
      Mouse(row, 'MouseEnter')
      assert(Lit() == 'row')
      Mouse(row, 'MouseExit')
      -- A map without a mark for the slot, and no map at all.
      hiddenMap, markers[2] = false, nil
      Mouse(row, 'MouseEnter')
      assert(Lit() == 'row')
      Mouse(row, 'MouseExit')
      room.preview = nil
      Mouse(row, 'MouseEnter')
      assert(row.lit)
    )");
  }
} // namespace
