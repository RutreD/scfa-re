// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The rows of both lobby screens stand in the order of the seats, whoever has them:
// https://github.com/Draiget/scfa-re/issues/968
// The room (data/scfa/modules/lua/ui/room/roomview.lua) gets its data from the lobby's own script
// (data/scfa/lua/ui/lobby/lobby.lua) here, as in the game.

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbySeatOrder : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    /**
     * What the lobby's script uses of FAF's file.
     */
    const char* BeforeHook() const override
    {
      return R"(
        function CreateSlotsUI(makeLabel) makeLabel('R', 14) end
        numOpenSlots = 6
        lobbyComm = { IsHost = function() return isHost end }
        isHost = true
        function LOC(text) return text end
        function IsLocallyOwned(slot) return gameInfo.PlayerOptions[slot].OwnerID == localPlayerID end
        function GetSlotMenuTables() return { 'remove_to_observer' }, { 'Move to observers' } end
        acted = {}
        function DoSlotBehavior(slot, key) table.insert(acted, slot .. ':' .. key) end
      )";
    }

    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(R"(
        lobbyImports['/scfa/modules/lua/ui/launcher/theme.lua'] = {
          Touch = function() return false end,
          Colors = {}, Scale = function(n) return n end, RepaintAll = function() end,
          SetVisible = function(row, visible) row.visible = visible end,
        }
        LayoutHelpers = { InvScaleNumber = function(n) return n end }
        lobbyImports['/lua/maui/layouthelpers.lua'] = LayoutHelpers
        lobbyImports['/scfa/modules/lua/ui/launcher/widgets.lua'] = {
          Dropdown = function(_, items, pick) menu = { items = items, pick = pick } end,
        }
      )");
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run(R"(
        for i = 1, 100 do
          local name, value = debug.getupvalue(Create, i)
          if name == 'LobbyView' then Room = value end
        end
        function Person(name, rating) return { Human = true, PlayerName = name, OwnerID = name, PL = rating } end
        me = Person('me', 900)
        strong, weak, unrated = Person('strong', 2000), Person('weak', 100), Person('unrated')
        ai = { Human = false, PlayerName = 'ai', OwnerID = 'me' }
        localPlayerID = 'me'

        -- The room makes and places its rows itself; only what is drawn in a row is left out.
        for i = 1, 100 do
          if debug.getupvalue(Room.BuildRows, i) == 'MakeSlotRow' then
            debug.setupvalue(Room.BuildRows, i, function(_, _, slot)
              local row = { slot = slot }
              for _, name in { 'Left', 'Right', 'Width', 'Height', 'Top' } do
                local value
                row[name] = setmetatable({ Set = function(_, to) value = to end }, {
                  __call = function() return type(value) == 'function' and value() or value end,
                })
              end
              row.Destroy = function() end
              return row
            end)
          end
        end
        function Open(fields)
          fields = fields or { frameHeight = 1080 }
          fields.api, fields.rows, fields.rowsEnd = ScfaLobbyApi, {}, { Top = { Set = function() end } }
          fields.rowsArea = { Top = function() return 0 end, Height = function() return 120 end }
          fields.PaintSlot = function(_, row) row.player = gameInfo.PlayerOptions[row.slot] end
          room = setmetatable(fields, Room)
          room:BuildRows()
        end
        function RowAt(position)
          for _, row in room.rows do
            if row.Top() == (position - 1) * room.rowPitch then return row end
          end
        end
        -- Who the rows show from the top down, after the next refresh.
        function Shown()
          room:RefreshRows()
          local text = ''
          for position = 1, numOpenSlots do
            local row = RowAt(position)
            text = text .. (position > 1 and ' ' or '') .. (row.player and row.player.PlayerName or '-')
          end
          return text
        end
        function Seat(seats)
          gameInfo.PlayerOptions = seats
          return Shown()
        end
      )");
      Run("Open()");
    }
  };

  TEST_F(
    LuaLobbySeatOrder,
    ClassicHeaderMovesOnlyTheRowsAndRestoresSeatOrder
  )
  {
    Run(R"(
      GUI.labelGroup = {}
      GUI.slots = {}
      local positions = {}
      LayoutHelpers.Below = function(row, above) positions[row.slot] = (positions[above.slot] or 0) + 1 end
      for i = 1, 6 do GUI.slots[i] = { slot = i, IsHidden = function() return false end } end
      CreateSlotsUI(function()
          return { EnableHitTest = function() end, SetText = function(self, text) self.text = text end }
      end)
      gameInfo.PlayerOptions = {weak, ai, strong}
      local function click()
          GUI.ratingHeader:HandleEvent({Type = 'ButtonPress', Modifiers = {Left = true}})
      end
      click()
      assert(positions[3] == 1 and positions[1] == 2)
      click()
      assert(positions[1] == 1 and positions[3] == 2)
      click()
      assert(positions[2] == 2 and positions[3] == 3 and gameInfo.PlayerOptions[3] == strong)
    )");
  }

  TEST_F(
    LuaLobbySeatOrder,
    RatingHeaderCyclesLocallyAndHoldsTheRowUnderThePointer
  )
  {
    Run(R"(
      local header = { EnableHitTest = function() end, SetText = function(self, text) self.text = text end }
      ScfaLobbyApi.BindRatingHeader(header, 'R')
      local function click()
          header:HandleEvent({Type = 'ButtonPress', Modifiers = {Left = true}})
          return Shown()
      end
      assert(Seat({weak, ai, strong, unrated}) == 'weak ai strong unrated - -')
      assert(click() == 'strong weak unrated ai - -')
      assert(GetPreference('scfa_lobby_rating_order') == 'desc' and RowAt(1).slot == 3)
      room.pointedSlot = 3
      weak.PL = 2500
      assert(Shown() == 'strong weak unrated ai - -')
      room.pointedSlot = nil
      assert(Shown() == 'weak strong unrated ai - -')
      assert(click() == 'strong weak unrated ai - -')
      assert(GetPreference('scfa_lobby_rating_order') == 'asc')
      assert(click() == 'weak ai strong unrated - -')
      assert(GetPreference('scfa_lobby_rating_order') == 'seat')
      assert(gameInfo.PlayerOptions[1] == weak and gameInfo.PlayerOptions[3] == strong)
    )");
  }

  TEST_F(
    LuaLobbySeatOrder,
    TheRatingOrderStaysWhileTheNextMapIsOnItsWay
  )
  {
    // FAF's lobby then opens all of its slots, and the screen keeps the rows of the last map.
    Run(R"(
      local header = { EnableHitTest = function() end, SetText = function(self, text) self.text = text end }
      ScfaLobbyApi.BindRatingHeader(header, 'R')
      Seat({weak, ai, strong})
      header:HandleEvent({Type = 'ButtonPress', Modifiers = {Left = true}})
      assert(Shown() == 'strong weak ai - - -')
      ScfaLobbyApi.NumSlots = function() return 6 end
      numOpenSlots = 16
      room:RefreshRows()
      room:PlaceRows()
      assert(table.getn(room.rows) == 6)
      assert(RowAt(1).slot == 3 and RowAt(2).slot == 1 and RowAt(3).slot == 2)
    )");
  }

  TEST_F(
    LuaLobbySeatOrder,
    APlayerStandsAtTheirSeatAloneToo
  )
  {
    EXPECT_EQ(Str("return Seat({ [1] = me })"), "me - - - - -");
    EXPECT_EQ(Str("return Seat({ [3] = me })"), "- - me - - -");
    EXPECT_EQ(Str("return Seat({ [6] = me })"), "- - - - - me");
  }

  TEST_F(
    LuaLobbySeatOrder,
    NeitherRatingNorBeingAPersonMovesARow
  )
  {
    EXPECT_EQ(Str("return Seat({ weak, ai, strong, unrated, me })"), "weak ai strong unrated me -");
    EXPECT_EQ(Str("return Seat({ [2] = ai, [6] = me })"), "- ai - - - me");
  }

  TEST_F(
    LuaLobbySeatOrder,
    AChangeOfSeatMovesThePlayerAndNobodyElse
  )
  {
    EXPECT_EQ(Str("return Seat({ weak, me, [5] = strong })"), "weak me - - strong -");
    EXPECT_EQ(Str("return Seat({ weak, [4] = me, [5] = strong })"), "weak - - me strong -");
  }

  TEST_F(
    LuaLobbySeatOrder,
    WhoJoinsOrLeavesMovesNobodyElse
  )
  {
    EXPECT_EQ(Str("return Seat({ weak, [3] = me })"), "weak - me - - -");
    EXPECT_EQ(Str("return Seat({ weak, strong, me })"), "weak strong me - - -");
    EXPECT_EQ(Str("return Seat({ [2] = strong, [3] = me })"), "- strong me - - -");
  }

  TEST_F(
    LuaLobbySeatOrder,
    AMapWithFewerOrMoreSeatsKeepsEveryoneAtTheirSeat
  )
  {
    EXPECT_EQ(Str("return Seat({ weak, me, [4] = strong })"), "weak me - strong - -");
    Run("numOpenSlots = 4");
    EXPECT_EQ(Str("return Shown()"), "weak me - strong");
    EXPECT_EQ(Num("return table.getn(room.rows)"), 4.0);
    Run("numOpenSlots = 8");
    EXPECT_EQ(Str("return Shown()"), "weak me - strong - - - -");
  }

  TEST_F(
    LuaLobbySeatOrder,
    AnAiThatComesOrGoesMovesNobody
  )
  {
    EXPECT_EQ(Str("return Seat({ [2] = me, [4] = strong })"), "- me - strong - -");
    EXPECT_EQ(Str("return Seat({ ai, me, [4] = strong })"), "ai me - strong - -");
    EXPECT_EQ(Str("return Seat({ [2] = me, [4] = strong })"), "- me - strong - -");
  }

  TEST_F(
    LuaLobbySeatOrder,
    AClosedSeatKeepsItsPlaceBetweenThePlayers
  )
  {
    Run("gameInfo.ClosedSlots = { [2] = true }");
    EXPECT_EQ(Str("return Seat({ weak, [3] = strong, [4] = me })"), "weak - strong me - -");
    EXPECT_EQ(Num("return RowAt(2).slot"), 2.0);
  }

  /**
   * A low window scrolls the list: its rows lie in a box that moves, and those out of sight are hidden.
   */
  TEST_F(
    LuaLobbySeatOrder,
    AScrolledListHasTheSameOrder
  )
  {
    Run(R"(
      Seat({ weak, [3] = me, [6] = strong })
      Open({
        low = true,
        rowsContent = { SetShift = function(_, px) shift = px end, Top = function() return 0 end },
        slots = { top = 1, Reset = function() end, mark = { Update = function() end } },
      })
      room.slots.top = 3
      room:PlaceRows()
      seen = ''
      for slot, row in ipairs(room.rows) do
        if row.visible then seen = seen .. slot end
      end
    )");
    EXPECT_EQ(Str("return Shown()"), "weak - me - - strong");
    EXPECT_EQ(Str("return seen"), "345");
    EXPECT_TRUE(Bool("return shift == 2 * room.rowPitch"));
  }

  /**
   * A guest's list is filled as the players' options arrive, and the guest is another player.
   */
  TEST_F(
    LuaLobbySeatOrder,
    HostAndGuestSeeTheSameList
  )
  {
    EXPECT_EQ(Str("return Seat({ weak, me, strong, [5] = ai })"), "weak me strong - ai -");
    Run(R"(
      isHost, localPlayerID = false, 'strong'
      gameInfo.PlayerOptions = {}
      gameInfo.PlayerOptions[5] = ai
      gameInfo.PlayerOptions[3] = strong
      gameInfo.PlayerOptions[2] = me
      gameInfo.PlayerOptions[1] = weak
      Open()
    )");
    EXPECT_EQ(Str("return Shown()"), "weak me strong - ai -");
  }

  TEST_F(
    LuaLobbySeatOrder,
    AChoiceOnARowGoesToTheSeatOfThatPlace
  )
  {
    Run(R"(
      Seat({ weak, me, strong, [5] = unrated })
      picked = {}
      GUI.slots = {}
      for i = 1, 6 do
        local slot = i -- in Lua 5.0 the functions of all passes would share the loop's own variable
        GUI.slots[slot] = { team = {
          SetItem = function() end,
          OnClick = function(_, team) table.insert(picked, slot .. ':' .. team) end,
        } }
      end
      for _, position in { 1, 3, 5 } do
        local row = RowAt(position)
        assert(row.player == gameInfo.PlayerOptions[position])
        room:OpenPicker('team', row.slot, row)
        menu.pick({ key = 3 })
        room:OpenSlotMenu(row.slot, row)
        menu.pick(menu.items[1])
      end
      local row = RowAt(3)
      room:OpenSlotMenu(row.slot, row)
      gameInfo.PlayerOptions[4] = Person('late', 3000) -- somebody joins while the menu is open
      room:RefreshRows()
      assert(RowAt(3) == row and row.player == strong)
      menu.pick(menu.items[1])
    )");
    EXPECT_EQ(Str("return table.concat(picked, ' ')"), "1:3 3:3 5:3");
    EXPECT_EQ(
      Str("return table.concat(acted, ' ')"),
      "1:remove_to_observer 3:remove_to_observer 5:remove_to_observer 3:remove_to_observer"
    );
  }

  /**
   * FAF's file puts its rows in the order of the seats when it makes them, and our script leaves them there.
   */
  TEST_F(
    LuaLobbySeatOrder,
    TheClassicListIsLeftAsFafMakesIt
  )
  {
    Run(R"(
      moved = 0
      LayoutHelpers = { Below = function() moved = moved + 1 end }
      GUI.labelGroup = {}
      GUI.slots = {}
      for slot = 1, 6 do
        GUI.slots[slot] = { IsHidden = function() return false end }
      end
      gameInfo.PlayerOptions = { ai, weak, strong }
      UpdateGame()
      refreshObserverList()
      RunThreads()
    )");
    EXPECT_EQ(Num("return moved"), 0.0);
  }
} // namespace
