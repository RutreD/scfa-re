// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Entering a lobby from the launcher without a live FAF session: only an accepted join loads the room screen ahead
// (data/scfa/modules/lua/ui/launcher/launcher.lua Join), and a new room paints on entry and again on its first frame
// while the classic screen waits until ours is shown (data/scfa/modules/lua/ui/room/roomview.lua Create, ShowScreen),
// and which of the two screens a room shows (roomscreen.lua).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  using LuaLobbyEntry = scfa_lua_tests::LuaFixture;
  using LuaLobbyEntryHook = scfa_lua_tests::LuaLobbyHookFixture;

  [[nodiscard]] std::string ReadLuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  /**
   * A file of the room as a table of the test's, for the imports there.
   */
  [[nodiscard]] std::string RoomModule(
    const std::string& table,
    const std::string& file
  )
  {
    return "do " + table + " = setmetatable({}, { __index = _G })\nlocal function Load()\n" +
      ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/" + file) + "\nend\nsetfenv(Load, " + table +
      ")\nLoad() end\n";
  }

  /**
   * roomscreen.lua and roomactions.lua as `roomScreen` and `roomActions`.
   */
  [[nodiscard]] std::string RoomScreen()
  {
    return RoomModule("roomScreen", "roomscreen.lua") + RoomModule("roomActions", "roomactions.lua");
  }

  /**
   * Rooms of roomview.lua whose update fails while `broken` is set. `stored` is the profile, `writes` counts what is
   * written to it, `buttons` are the last room's by their text, `notes` its texts.
   */
  constexpr const char* kRooms = R"LUA(
    function LOG() end
    function WARN() end
    function IsDestroyed() return false end
    function ForkThread(work) work() end
    function HasCommandLineArg() return false end
    local prop = setmetatable({ Set = function() end }, { __call = function() return 100 end })
    function GetFrame()
      return setmetatable({ SetNeedsFrameUpdate = function() end }, { __index = function() return prop end })
    end
    stored, writes = {}, 0
    function import(path)
      if path == '/scfa/modules/lua/ui/room/roomscreen.lua' then return roomScreen end
      if path == '/scfa/modules/lua/ui/room/roomactions.lua' then return roomActions end
      return setmetatable({
        Colors = {}, Low = function() return false end, FrameUnits = function() return 1600, 900 end,
        Scale = function(n) return n end,
        InvScaleNumber = function(n) return n end,
        GetFromCurrentProfile = function(key) return stored[key] end,
        SetToCurrentProfile = function(key, value) stored[key] = value writes = writes + 1 end,
      }, { __index = function() return GetFrame end })
    end
  )LUA";
  constexpr const char* kRoomsShown = R"LUA(
    function LobbyView:BuildRows() if unbuildable then error('unbuildable') end end
    function LobbyView:BuildMap() self.mapCard = GetFrame() end
    function LobbyView:BuildMapList() end
    function LobbyView:LayoutIsOld() return false end
    function LobbyView:ChatFit() return self.chatFit end
    Theme.Button = function(_, label, onClick)
      local button = GetFrame()
      button.Press = function() onClick(button) end
      button.text = false
      buttons[label] = button
      return button
    end
    Theme.Text = function(_, text)
      local note = GetFrame()
      notes[text] = note
      return note
    end
    Theme.SetVisible = function(control, visible) control.visible = visible end
    function Open(skirmish)
      buttons, notes = {}, {}
      return Create({ GUI = GetFrame, NumSlots = function() return 8 end, IsHost = function() return false end,
        IsSinglePlayer = function() return skirmish end, BindRatingHeader = function() end,
        GameInfo = function() if broken then error('broken') end return { PlayerOptions = {} } end })
    end
    function Ours(room) return room.root.visible and not room.backButton.visible and not room.classic end
    function Fafs(room) return not room.root.visible and room.backButton.visible and room.classic end
    kNote = "Our lobby screen stopped working, so FAF's shows in this room."
  )LUA";

  [[nodiscard]] std::string RoomsShown()
  {
    return ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua") + kRoomsShown;
  }

  TEST_F(
    LuaLobbyEntry,
    JoinLeavesLoadingTheRoomToTheLobby
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function LOG() end
      function GetSystemTimeSeconds() return 0 end
      function SetFrontEndData() end
      function FafOnline_Status() return { loadedMod = 'faf' } end
      function FafOnline_Join() sent = true return accepted, 'refused' end
      function FafOnline_JoinServer() return true end
      function FafOnline_Games() return {} end
      loads = 0
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
        if path == '/scfa/modules/lua/ui/launcher/joinobserve.lua' then
          -- All three requests here join as a player.
          return { Uid = function() return nil end, Pending = function() return false end, Clear = function() end }
        end
        if path == '/scfa/modules/lua/ui/room/roomview.lua' then
          loads = loads + 1
        end
        return { Leave = function() return false end, SimMods = function() return {} end }
      end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local launcher = setmetatable({ Refresh = function() end }, Launcher)
      -- A game on our servers goes through its own join: no room screen to prepare.
      launcher:Join({ uid = '1', source = 'server' })
      assert(loads == 0)
      -- A refused FAF join prepares nothing and says why.
      accepted = false
      launcher:Join({ uid = '2' })
      assert(loads == 0 and launcher.lastError)
      -- Even an accepted join leaves the room import out of the click handler.
      sent, accepted = false, true
      launcher:Join({ uid = '3' })
      assert(sent and loads == 0 and not launcher.lastError)
    )LUA");
  }

  TEST_F(
    LuaLobbyEntry,
    ANewRoomPaintsOnEntryAndOnItsFirstFrameWhileTheClassicScreenWaits
  )
  {
    Run(RoomScreen());
    Run(R"LUA(
      function LOG() end
      local prop = setmetatable({ Set = function() end }, { __call = function() return 100 end })
      function GetFrame()
        return setmetatable({ SetNeedsFrameUpdate = function(self) ticker = self end },
          { __index = function() return prop end })
      end
      function import(path)
        if path == '/scfa/modules/lua/ui/room/roomscreen.lua' then return roomScreen end
        if path == '/scfa/modules/lua/ui/room/roomactions.lua' then return roomActions end
        return setmetatable({
          Colors = {}, Low = function() return false end,
          GetFromCurrentProfile = function() return { shared = classic } end,
          Scale = function(n) return n end,
          Button = function() local button = GetFrame() button.text = false return button end,
          FrameUnits = function() return 1600, 900 end,
          InvScaleNumber = function(n) return n end,
        }, { __index = function() return GetFrame end })
      end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua") + R"LUA(
      function LobbyView:BuildRows() end
      function LobbyView:BuildMap() self.mapCard = GetFrame() end
      function LobbyView:Refresh() paints = paints + 1 end
      local seats = { pairs = pairs }
      local api = { GUI = GetFrame, NumSlots = function() return 8 end, IsHost = function() return false end,
        BindRatingHeader = function(label, text) assert(label and text == 'RATING') end,
        IsSinglePlayer = function() return false end, GameInfo = function() return { PlayerOptions = seats } end }
      -- Our screen: one paint on entry and one on the first frame, which shows what a host's lobby set up after the
      -- screen was built; the next a full refresh interval later.
      paints, classic = 0, false
      local shown = Create(api)
      assert(paints == 1, 'entry paints ' .. paints)
      ticker:OnFrame(0.016)
      assert(paints == 2, 'first frame paints ' .. paints)
      ticker:OnFrame(0.1)
      assert(paints == 2)
      ticker:OnFrame(0.25)
      assert(paints == 3)
      -- A seat that changed hands: the next frame paints, and the one after it does not again.
      seats[1] = {}
      shown.rows = { { slot = 1 } }
      ticker:OnFrame(0.016)
      assert(paints == 4)
      shown.rows[1].player = seats[1]
      ticker:OnFrame(0.016)
      assert(paints == 4)
      -- The classic screen: nothing painted until ours is shown.
      paints, classic = 0, true
      local room = Create(api)
      assert(paints == 0)
      room:ChooseScreen(false)
      assert(paints == 1)
    )LUA");
  }

  /**
   * Issue #1410: a failed update shows FAF's screen in its own room, says so there, and stores nothing.
   */
  TEST_F(
    LuaLobbyEntry,
    AFailedUpdateIsForgottenWithItsRoom
  )
  {
    Run(RoomScreen());
    Run(kRooms);
    Run(RoomsShown() + R"LUA(
      for _, skirmish in { true, false } do
        broken = true
        local failed = Open(skirmish)
        assert(Fafs(failed) and notes[kNote].visible, 'the failed room')
        broken = false
        failed:Refresh()
        assert(Fafs(failed), 'the fallback lasts')
        local new = Open(skirmish)
        assert(Ours(new) and not notes[kNote].visible, 'the next room')
      end
      -- The way back tries once more: our screen when it works again, and FAF's again when it doesn't.
      broken = true
      local room = Open(true)
      buttons['scfa-re lobby'].Press()
      assert(Fafs(room) and notes[kNote].visible, 'still broken')
      broken = false
      buttons['scfa-re lobby'].Press()
      assert(Ours(room) and not notes[kNote].visible, 'works again')
    )LUA");
  }

  /**
   * The same for a screen that can't even be built, at the start or when the window changes its size: the line and a
   * way back that builds it once more.
   */
  TEST_F(
    LuaLobbyEntry,
    AScreenThatIsNotBuiltSaysSoToo
  )
  {
    Run(RoomScreen());
    Run(kRooms);
    Run(RoomsShown() + R"LUA(
      for _, laidOutAgain in { false, true } do
        unbuildable = false
        local before = laidOutAgain and Open(true) or nil
        if before then before.chatField = nil end -- its stand-in holds no text
        unbuildable, writes = true, 0
        local failed = before and Create(before.api, before) or Open(true)
        assert(Fafs(failed) and notes[kNote].visible and not Current(), 'not built')
        assert(writes == 0, 'written ' .. writes)
        buttons['scfa-re lobby'].Press()
        assert(not Current() and notes[kNote].visible, 'still not')
        unbuildable = false
        buttons['scfa-re lobby'].Press()
        assert(Current() and Ours(Current()) and not notes[kNote].visible, 'built again')
      end
    )LUA");
  }

  TEST_F(
    LuaLobbyEntry,
    OnlyAClickStoresTheChoice
  )
  {
    Run(RoomScreen());
    Run(kRooms);
    Run(RoomsShown() + R"LUA(
      Open(true)
      Open(false)
      broken = true
      Open(true)
      broken = false
      assert(writes == 0, 'written ' .. writes)
      local room = Open(true)
      buttons['Classic view'].Press()
      assert(writes == 1 and Fafs(room) and not notes[kNote].visible, 'clicked, written ' .. writes)
      assert(Fafs(Open(true)) and writes == 1, 'kept')
      buttons['scfa-re lobby'].Press()
      assert(writes == 2 and Ours(Open(true)), 'and back')
    )LUA");
  }

  /**
   * A choice belongs to the kind of room it was made in, whichever comes first. What no click stored is no choice, the
   * old key of every room included.
   */
  TEST_F(
    LuaLobbyEntry,
    AChoiceIsForItsKindOfRoom
  )
  {
    Run(RoomScreen());
    Run(kRooms);
    Run(RoomsShown() + R"LUA(
      for _, skirmish in { true, false } do
        stored = {}
        Open(skirmish)
        buttons['Classic view'].Press()
        assert(Fafs(Open(skirmish)) and Ours(Open(not skirmish)), 'one')
        buttons['Classic view'].Press()
        assert(Fafs(Open(skirmish)) and Fafs(Open(not skirmish)), 'both')
        buttons['scfa-re lobby'].Press()
        assert(Fafs(Open(skirmish)) and Ours(Open(not skirmish)), 'one again')
      end
      for _, odd in { true, 'yes', 1, {}, { skirmish = 'yes' } } do
        stored = { scfa_lobby_classic = true, [roomScreen.kPreference] = odd }
        assert(Ours(Open(true)) and Ours(Open(false)), 'odd ' .. tostring(odd))
        assert(stored.scfa_lobby_classic == nil, 'the old choice stays')
        buttons['Classic view'].Press()
        assert(Fafs(Open(false)) and Ours(Open(true)), 'stored over ' .. tostring(odd))
      end
    )LUA");
  }

  /**
   * Issue #1411: going on with a saved game decides which game is played, so its button stands beside Launch game in
   * every size of the window, and never behind More.
   */
  TEST_F(
    LuaLobbyEntry,
    ContinuingASavedGameStandsWithTheMainActions
  )
  {
    Run(RoomScreen());
    Run(R"LUA(
      function LOG() end
      local function Edge(value)
        return setmetatable({ Set = function(_, to) value = to end },
          { __call = function() if type(value) == 'function' then return value() end return value end })
      end
      local prop = setmetatable({ Set = function() end }, { __call = function() return rowWidth end })
      function GetFrame()
        return setmetatable({ SetNeedsFrameUpdate = function() end }, { __index = function() return prop end })
      end
      function import(path)
        if path == '/scfa/modules/lua/ui/room/roomscreen.lua' then return roomScreen end
        if path == '/scfa/modules/lua/ui/room/roomactions.lua' then return roomActions end
        return setmetatable({
          Colors = {}, Low = function() return low end, Scale = function(n) return n end,
          GetFromCurrentProfile = function() return nil end, FrameUnits = function() return width, height end,
          InvScaleNumber = function(n) return n end,
          Dropdown = function(_, items) for _, item in items do table.insert(behindMore, item[1]) end end,
          Button = function(parent, label, onClick, kind, opts)
            local button = GetFrame()
            button.onClick = function() onClick(button) end
            button.Left, button.Right, button.Width = Edge(500), Edge(), Edge()
            button.parent, button.kind, button.icon = parent, kind, false
            button.picture, button.width = opts and opts.icon, opts and opts.width
            button.text = label ~= '' and { SetFont = function(_, _, size) button.size = size end,
              GetText = function() return label end,
              GetStringAdvance = function(_, text) return string.len(text) * button.size * 0.6 end }
            buttons[label ~= '' and label or button.picture] = button
            return button
          end,
          SetVisible = function(control, visible) control.visible = visible end,
        }, { __index = function() return GetFrame end })
      end
      threads = {}
      function ForkThread(work) table.insert(threads, work) end
      function WaitSeconds() end
      function IsDestroyed() return false end
      function HasCommandLineArg(name) return name == '/loadsavepress' end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua") + R"LUA(
      function LobbyView:BuildRows() end
      function LobbyView:BuildMap() self.mapCard = GetFrame() end
      function LobbyView:BuildMapList() end
      function LobbyView:Refresh() end
      function LobbyView:OpenSaves() table.insert(opened, 'saves') end
      local function Room(host, skirmish)
        buttons, opened, threads, behindMore = {}, {}, {}, {}
        local room = Create({ GUI = GetFrame, NumSlots = function() return 8 end, IsHost = function() return host end,
          IsSinglePlayer = function() return skirmish end, BindRatingHeader = function() end,
          Restore = { Active = function() return false end },
          OpenLoad = function() table.insert(opened, 'load') end,
          GameInfo = function() return { PlayerOptions = { pairs = pairs } } end })
        if buttons.More then buttons.More.onClick() end
        return room, room.loadSave
      end
      local function Beside(room, load, where)
        assert(load and load.visible ~= false and load.kind == 'secondary', where .. ': a main button')
        assert(load.parent == room.actions and load.parent == room.launch.parent, where .. ': its row')
        assert(load.Right() == room.launch.Left() - 10 and room.ready.Right() == load.Left() - 10, where .. ': its place')
        assert(load.picture ~= 'upload' and load.onHover, where .. ': its icon and tip')
        for _, name in behindMore do assert(name ~= 'Load save', where .. ': behind More') end
      end
      local layouts = 0
      -- The windows with the widths of their lower rows, and whether a host's row has room for the name.
      for _, window in { { 1920, 1080, false, 665, true }, { 1280, 720, false, 428, false }, { 1024, 768, false, 387, false },
        { 800, 400, true, 300, false } } do
        width, height, low, rowWidth = window[1], window[2], window[3], window[4]
        local where = width .. ' x ' .. height
        local room, load = Room(true, true)
        Beside(room, load, 'skirmish ' .. where)
        load.onClick()
        assert(table.concat(opened, ',') == 'load', where)
        -- The test switch presses it and goes no further.
        opened = {}
        for _, work in threads do work() end
        assert(table.concat(opened, ',') == 'load', where)
        -- A host with other players: the multiplayer saves, at the same place.
        room, load = Room(true, false)
        Beside(room, load, 'host ' .. where)
        assert(room.loadNamed == window[5] and (load.text and true or false) == window[5], where .. ': its name')
        assert(load.width == (window[5] and 130 or 44) and load.picture == 'folder', where .. ': its size')
        load.onClick()
        assert(table.concat(opened, ',') == 'saves', where)
        if buttons.More then layouts = layouts + 1 end
        -- A joiner has none.
        room, load = Room(false, false)
        assert(not load and not buttons['Load save'] and not buttons.folder and table.getn(threads) == 0, where)
        assert(room.ready.Right() == room.launch.Left() - 10, where)
      end
      assert(layouts >= 2, 'the small windows have More')
    )LUA");
  }

  /**
   * Issue #1411: with a button more in the row, its labels stand inside their buttons in every language, also those
   * that come later (Not ready, Take a slot).
   */
  TEST_F(
    LuaLobbyEntry,
    TheLowerRowGivesEachLabelItsRoomInEveryLanguage
  )
  {
    Run(RoomScreen());
    for (const char* const language : {"cn", "cz", "de", "es", "fr", "it", "ko", "pl", "ru", "tw"}) {
      Run(RoomModule("words", std::string("../launcher/lang/") + language + ".lua"));
      Run("language = '" + std::string(language) + R"LUA('
        local sizes = { 18, 17, 16, 15, 14, 13, 12, 11, 10, 9 }
        local function Letters(text) return string.len((string.gsub(text, '[\128-\191]', ''))) end
        for _, labels in { { 'Launch Game', 'Ready', 'Observe' }, { 'Launch Game', 'Not ready', 'Observe' },
          { 'Launch Game', 'Take a slot', 'Auto: off' }, { 'Launch Game', 'Load save', 'Not ready', 'Observe' } } do
          local likes = { ['Launch Game'] = 200, ['Load save'] = 180, Observe = 160, ['Take a slot'] = 160, ['Auto: off'] = 112 }
          local buttons, texts, liked = {}, {}, 0
          for i, label in labels do
            local text = words.Strings[label]
            assert(text, language .. ': ' .. label)
            texts[i] = text
            buttons[i] = { likes[label] or 140, function(size) return Letters(text) * size * 0.6 + 28 end }
            liked = liked + math.max(buttons[i][1], buttons[i][2](18))
          end
          for _, room in { liked, 635, 398, 313 } do
            local size, widths = roomActions.Share(buttons, room, sizes)
            local total = 0
            for i, width in widths do
              total = total + width
              if room > 313 or table.getn(labels) == 3 then
                assert(width >= math.floor(buttons[i][2](size)), language .. ': ' .. texts[i] .. ' in ' .. room .. ' at ' .. size)
              end
              assert(liked > room or (size == 18 and width >= buttons[i][1]), language .. ': room enough')
            end
            assert(total <= room + 0.01, language .. ': the row ends in ' .. room)
          end
        end
      )LUA");
    }
    // Where not even the smallest size fits, the buttons share what there is.
    Run(R"LUA(
      local size, widths = roomActions.Share({ { 100, function() return 150 end }, { 100, function() return 50 end } }, 100, { 12, 9 })
      assert(size == 9 and widths[1] == 75 and widths[2] == 25)
    )LUA");
  }

  TEST_F(
    LuaLobbyEntryHook,
    OpenLoadRunsFafsLoadButtonInASkirmishOnly
  )
  {
    Run(R"LUA(
      pressed = 0
      GUI.loadButton = { OnClick = function(self) assert(self == GUI.loadButton) pressed = pressed + 1 end }
      ScfaLobbyApi.OpenLoad()
      assert(pressed == 0)
      singlePlayer = true
      ScfaLobbyApi.OpenLoad()
      assert(pressed == 1)
    )LUA");
  }
} // namespace
