// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby screen's link and ping columns (data/scfa/modules/lua/ui/room/roomview.lua): the ping of a player FAF's
// lobby has none of, and reconnecting a native peer from the link (ScfaNet_ReconnectPeer in
// src/moho/ui/NetLinksLua.cpp): only the seated player's link, other clicks keep the slot menu.
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/lua/CScrLuaInitForm.h"

namespace
{
  class LuaRoomLinkReconnect : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      Run(
        R"(
        local prop = setmetatable({Set = function() end}, {__call = function() return 100 end})
        local function control()
            return setmetatable({DisableHitTest = function() end}, {__index = function(_, key)
                if key ~= 'player' then return prop end -- an open seat's row has none
            end})
        end
        widgets = setmetatable({
            Colors = {}, Scale = function(n) return n * 2 end,
            HitArea = function(c, handler) c.hit = handler; return control() end,
            Button = function(parent, label, onPress) local c = control() c.press = onPress return c end,
            Dropdown = function(anchor, items, pick) menu = {items = items, pick = pick} end,
        }, {__index = function() return control end})
        function import() return widgets end
      )" +
        source + R"(
        now = 100
        function GetSystemTimeSeconds() return now end
        players = {[2] = {Human = true, OwnerID = 42, PlayerName = 'Guest'}}
        peer = {id = '42', login = 'Guest', connected = true}
        view = setmetatable({
            api = {
                GameInfo = function() return {PlayerOptions = players} end,
                LocalPlayerID = function() return 1 end,
                IsSinglePlayer = function() return false end,
                SlotMenu = function() return {'remove_to_kik'}, {'Kick Player'} end,
            },
            links = {mode = 'peer', links = 'native', peers = {{id = '77', login = 'Other'}, peer}},
            OpenSlotMenu = function(self, slot) slotMenu = slot end,
            AddChat = function(self, name, text) chat = text end,
        }, LobbyView)
        function newRow(layout)
            local row = MakeSlotRow(view, {}, 2, layout or 'wide')
            row.player = players[2]
            return row
        end
        function click(x, layout, left)
            menu, slotMenu, requested, chat = nil, nil, nil, nil
            local row = newRow(layout)
            return row:hit({Type = 'ButtonPress', MouseX = x, Modifiers = {Left = left, Right = not left}})
        end
      )"
      );
    }
  };
} // namespace

TEST_F(
  LuaRoomLinkReconnect,
  TheBindingTakesOnlyAWholeTextId
)
{
  // The binding lives in the client's UI sources; the Linux sim-only test build has no such form.
  moho::CScrLuaInitForm* found = nullptr;
  for (auto* form = moho::SCR_UserLuaInitSet().mForms; form; form = form->mNextInSet) {
    if (form->mName && std::string_view(form->mName) == "ScfaNet_ReconnectPeer") {
      found = form;
      break;
    }
  }
  if (found == nullptr) {
    GTEST_SKIP() << "ScfaNet_ReconnectPeer is not linked into this build";
  }
  found->Run(&state);
  // No live peer: a well-formed ID asks and gets no link; the rest never reach the links.
  Run(R"(
    assert(ScfaNet_ReconnectPeer('42') == false)
    assert(ScfaNet_ReconnectPeer('42x') == false)
    assert(ScfaNet_ReconnectPeer('-1') == false)
    assert(ScfaNet_ReconnectPeer(42) == false)
  )");
}

/**
 * The players' line names the way the game runs, and the chat tells when a link leaves Steam and when it is back.
 */
TEST_F(
  LuaRoomLinkReconnect,
  AGameOverSteamSaysSoAndTellsWhenALinkLeavesSteam
)
{
  Run(R"(
    function widgets.SetText(control, text) line = text end
    function widgets.SetColor() end
    players.pairs = function() return pairs({ players[2] }) end
    function Look(path, connected)
        chat, peer.path, peer.connected = nil, path, connected ~= false
        view:RefreshNetwork({ PlayerOptions = players })
        return line .. ' | ' .. tostring(chat)
    end
    view.networkNote, view.links.steam = {}, true
  )");
  EXPECT_EQ(Str("return Look('', false)"), "P2P (Steam)  -  1 linking | nil");
  EXPECT_EQ(Str("return Look('steam')"), "P2P (Steam)  -  1 over Steam | nil");
  EXPECT_EQ(Str("return Look('direct')"), "P2P (Steam)  -  1 direct | Guest is linked directly now");
  EXPECT_EQ(Str("return Look('steam')"), "P2P (Steam)  -  1 over Steam | Guest is linked over Steam now");
  // It is down for a moment on the way.
  EXPECT_EQ(Str("return Look('', false)"), "P2P (Steam)  -  1 linking | nil");
  EXPECT_EQ(Str("return Look('direct')"), "P2P (Steam)  -  1 direct | Guest is linked directly now");
  EXPECT_EQ(Str("return Look('', false)"), "P2P (Steam)  -  1 linking | nil");
  EXPECT_EQ(Str("return Look('steam')"), "P2P (Steam)  -  1 over Steam | Guest is linked over Steam now");
  // Another player joins: the ordinary link is up before Steam's, which is no news.
  Run("players[2], peer.id = {Human = true, OwnerID = 43, PlayerName = 'Late'}, '43'");
  EXPECT_EQ(Str("return Look('', false)"), "P2P (Steam)  -  1 linking | nil");
  EXPECT_EQ(Str("return Look('direct')"), "P2P (Steam)  -  1 direct | nil");
  EXPECT_EQ(Str("return Look('steam')"), "P2P (Steam)  -  1 over Steam | nil");
  Run("players[2], peer.id = {Human = true, OwnerID = 42, PlayerName = 'Guest'}, '42' view.links.steam = false");
  EXPECT_EQ(Str("return Look('direct')"), "P2P (ICE)  -  1 direct | Guest is linked directly now");
  Run("players.pairs = function() return pairs({}) end"); // nobody else yet
  EXPECT_EQ(Str("return Look('direct')"), "P2P (ICE)  -  waiting for players | nil");
  Run("view.links.steam = true");
  EXPECT_EQ(Str("return Look('direct')"), "P2P (Steam)  -  waiting for players | nil");
  Run("view.links.steam, view.links.links = false, 'none'"); // a LAN game
  EXPECT_EQ(Str("return Look('direct')"), "P2P  -  waiting for players | nil");
}

/**
 * The seat can change hands while the menu is open, so the choice names the player too:
 * https://github.com/Draiget/scfa-re/issues/976
 */
TEST_F(
  LuaRoomLinkReconnect,
  AChoiceInTheSlotMenuNamesThePlayerWhomTheMenuShowed
)
{
  Run(R"(
    function LOC(text) return text end
    view.OpenSlotMenu = nil -- the room's own
    view.api.SlotMenu = function() return {'remove_to_kik'}, {'Kick Player'} end
    view.api.SlotAction = function(slot, key, text, meant) chosen = {slot = slot, key = key, meant = meant} end
    local guest = players[2]
    view:OpenSlotMenu(2, {})
    players[2] = nil
    menu.pick(menu.items[1])
    assert(chosen.slot == 2 and chosen.key == 'remove_to_kik' and chosen.meant == guest)
    view:OpenSlotMenu(2, {}) -- an open seat
    menu.pick(menu.items[1])
    assert(chosen.meant == false)
  )");
}

TEST_F(
  LuaRoomLinkReconnect,
  APickCountsOnlyWhileThePlayerItWasOpenedForHasTheSeat
)
{
  Run(R"(
    local picked = {}
    local function control(name)
        return {SetItem = function() end, OnClick = function(_, key) table.insert(picked, name .. key) end}
    end
    local slots = {[2] = {color = control('color'), faction = control('faction'), team = control('team')}}
    view.api.GUI = function() return {slots = slots} end
    view.api.IsColorFree = function() return true end
    widgets.GameColors = {PlayerColors = {}}
    for _, kind in {'color', 'faction', 'team'} do
        players[2], chat = {Human = true, OwnerID = 42}, nil
        view:OpenPicker(kind, 2, {})
        players[2] = {Human = true, OwnerID = 42} -- the same person, told anew by the host
        menu.pick({key = 3})
        assert(table.remove(picked) == kind .. '3' and not chat)
        players[2] = {Human = true, OwnerID = 77}
        menu.pick({key = 3})
        players[2] = nil
        menu.pick({key = 3})
        view:OpenPicker(kind, 2, {}) -- opened as the seat had just been left
        menu.pick({key = 3})
        assert(not picked[1] and chat)

        local computer = {Human = false, OwnerID = 1}
        players[2] = computer
        view:OpenPicker(kind, 2, {})
        menu.pick({key = 3})
        assert(table.remove(picked) == kind .. '3')
        players[2] = {Human = true, OwnerID = 1} -- the host, whose ID a computer player has
        menu.pick({key = 3})
        assert(not picked[1])
    end
  )");
}

TEST_F(
  LuaRoomLinkReconnect,
  APlayerWithoutAFafPingShowsTheLinksRoundTrip
)
{
  Run(
    "view.api.Ping = function(id) return pings[id] end function link() local _, _, l = view:LinkOf(players[2]) return "
    "l end"
  );
  Run("peer.rtt = 47.6 pings = {[42] = 80}");
  EXPECT_EQ(Num("return view:PingOf(players[2], link())"), 80.0);
  Run("pings = {[42] = 0}");
  EXPECT_EQ(Num("return view:PingOf(players[2], link())"), 48.0);
  Run("pings = {}");
  EXPECT_EQ(Num("return view:PingOf(players[2], link())"), 48.0);
  Run("peer.rtt = -1"); // no sample yet
  EXPECT_TRUE(Bool("return view:PingOf(players[2], link()) == nil"));
  EXPECT_TRUE(Bool("return view:PingOf(players[2], nil) == nil"));
}

TEST_F(
  LuaRoomLinkReconnect,
  OnlyReconnectsTheSelectedPeer
)
{
  // Requests are recorded instead of starting a network session.
  Run(R"(
    function ScfaNet_ReconnectPeer(id) requested = id; return true end
    local function check(layout, label)
        assert(view:LinkOf(players[2]) == label)
        assert(click(190, layout) and not slotMenu and not requested)
        assert(menu.items[1][1] == 'Reconnect')
        menu.pick(menu.items[1])
        assert(requested == '42')
        assert(string.find(chat, 'we wait for their next offer', 1, true))
        now = now + 15
    end
    check('wide', 'direct')
    peer.path = 'direct'
    check('wideRated', 'direct')
    peer.path = 'relayed'
    check('narrow', 'relay')
    peer.connected = false
    check('wide', 'linking')
    -- A native link the engine dropped reports 'disconnected' (netlink LinkStateName has no failed state).
    assert(string.find(chat, 'Reconnect requested for Guest', 1, true))
    peer.state = 'disconnected'
    check('wide', 'linking')
    assert(string.find(chat, 'Guest is disconnected.', 1, true))
    assert(click(100))
    players[2] = {Human = true, OwnerID = 77, PlayerName = 'Other'}
    menu.pick(menu.items[1])
    assert(not requested)
  )");
}

/**
 * The lobby changes names, so another player's link can carry the name that this player has in the room.
 */
TEST_F(
  LuaRoomLinkReconnect,
  APlayerWithTheNameOfAnotherOnesLinkGetsTheirOwn
)
{
  Run(R"(
    function ScfaNet_ReconnectPeer(id) requested = id; return true end
    table.insert(view.links.peers, 1, {id = '7', login = 'Guest', connected = true, path = 'relayed'})
    assert(view:LinkOf(players[2]) == 'direct')
    assert(click(100) and menu)
    menu.pick(menu.items[1])
    assert(requested == '42')
    players[2] = {Human = true, OwnerID = 9, PlayerName = 'Guest'} -- no link of their own
    local _, _, link = view:LinkOf(players[2])
    assert(link == nil)
  )");
}

TEST_F(
  LuaRoomLinkReconnect,
  OnlySuccessfulRequestsStartACooldownForThatPeer
)
{
  Run(R"(
    function ScfaNet_ReconnectPeer(id) requested = id; return accepted end
    local function retry()
        assert(click(100) and menu)
        menu.pick(menu.items[1])
    end
    accepted = false
    retry()
    assert(requested == '42' and chat == 'That player link is no longer available.')
    accepted = true
    retry()
    assert(requested == '42')
    now = now + 14.5
    peer.connected = false
    retry()
    assert(not requested and chat == 'Wait 1 s before retrying Guest.')
    local guest = players[2]
    players[2] = {Human = true, OwnerID = 77, PlayerName = 'Other'}
    retry()
    assert(requested == '77')
    players[2] = guest
    now = now + 0.5
    retry()
    assert(requested == '42')
  )");
}

TEST_F(
  LuaRoomLinkReconnect,
  AReplacedPeerWithTheSameNameCannotReceiveAStaleClick
)
{
  Run(R"(
    function ScfaNet_ReconnectPeer(id) error('unexpected reconnect') end
    assert(click(100) and menu)
    peer.id = '43'
    menu.pick(menu.items[1])
    assert(chat == 'That player link is no longer available.')
  )");
}

TEST_F(
  LuaRoomLinkReconnect,
  OtherClicksKeepSlotBehaviour
)
{
  Run(R"(
    function ScfaNet_ReconnectPeer(id) error('unexpected reconnect') end
    assert(click(100, 'wide', true) and slotMenu == 2 and not menu) -- the link has no left click of its own
    local function slotClick(x, layout)
        assert(click(x, layout) and slotMenu == 2 and not menu)
    end
    slotClick(99)
    slotClick(216)
    slotClick(100, 'compact')
    view.links.peers[2] = nil
    slotClick(100)
    view.links.peers[2] = peer
    view.links.links = 'adapter'
    slotClick(100)
    view.links.mode, view.links.links = 'server', 'native'
    slotClick(100)
    view.links.mode, view.links.links = 'peer', 'native'
    players[2].Human = false
    slotClick(100)
    players[2].Human, players[2].OwnerID = true, 1
    slotClick(100)
    players[2] = nil
    slotClick(100)
  )");
}

/**
 * The rows are refreshed on the frame after a seat changed hands. A press before that was meant for the player whom the
 * row still shows: https://github.com/Draiget/scfa-re/issues/967
 */
TEST_F(
  LuaRoomLinkReconnect,
  APressOnARowWhoseSeatChangedHandsDoesNothing
)
{
  Run(R"(
    function view:OpenPicker(kind) picker = kind end
    local row = newRow()
    local function press(control, button)
        slotMenu, picker = nil, nil
        control:hit({Type = 'ButtonPress', MouseX = 100, Modifiers = {[button] = true}})
        return slotMenu or picker
    end
    row.can = {color = true}
    assert(press(row, 'Right') == 2)
    assert(press(row.parts.swatch, 'Right') == 2)
    assert(press(row.parts.swatch, 'Left') == 'color')
    slotMenu = nil
    row.parts.menu.press()
    assert(slotMenu == 2)

    players[2] = {Human = true, OwnerID = 77, PlayerName = 'Other'}
    assert(not press(row, 'Right'))
    assert(not press(row.parts.swatch, 'Right'))
    assert(not press(row.parts.swatch, 'Left'))
    row.parts.menu.press()
    assert(not slotMenu)
  )");
}
