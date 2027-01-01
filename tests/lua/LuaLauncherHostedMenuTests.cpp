// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The main menu opened from a FAF lobby (data/scfa/modules/lua/ui/room/hostbrowser.lua and launcher.lua's
// OpenHostedMenu) without a launcher or a live FAF session: returning keeps the room, leaving and switching games ask
// first, and the menu's own actions can't start a second session. Each test appends its checks to the module's source
// and runs them as one chunk, so they can replace the module's local window builders.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  using LuaLauncherHostedMenu = scfa_lua_tests::LuaFixture;

  [[nodiscard]] std::string ReadLuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  TEST_F(
    LuaLauncherHostedMenu,
    ReturningKeepsTheRoomAndLeavingAsksFirst
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      local function noop() end
      local function control()
          local edge = setmetatable({ Set = noop }, { __call = function() return 0 end })
          return setmetatable({ Depth = edge, Left = edge, Right = edge, Top = edge, Bottom = edge, Width = edge,
              Height = edge, gone = false, OnDestroy = false,
              Destroy = function(self) if self.OnDestroy then self.OnDestroy() end end,
          }, { __index = function() return noop end })
      end
      -- The lobby's bar in the menu's top bar: a click on it, and its cross (a button without words).
      function Return() assert(dockEvent(nil, { Type = 'ButtonPress', Modifiers = { Left = true } })) end
      buttons, escapes, exits, returns, modals = {}, 1, 0, 0, 0
      local ui = setmetatable({
          Group = control, Rect = control, Colors = {}, Cell = control, Panel = control, Icon = control, Wash = control,
          Tip = control, HitArea = function(_, handler) dockEvent = handler end,
          FrameUnits = function() return 1280, 720 end,
          Button = function(_, label, click) buttons[label] = click return control() end,
          Modal = function()
              modals = modals + 1
              lastModal = { panel = {}, Destroy = function(self) self.gone = true end }
              return lastModal
          end,
          -- ui.lua's dialogs (the leave confirmation): a modal whose buttons are pressed by their labels.
          Dialog = function(_, spec)
              modals = modals + 1
              for _, child in spec.children or {} do
                  if child[1] == 'button' then buttons[child.label] = child.onClick end
              end
              lastModal = { Destroy = function(self) self.gone = true end }
              return lastModal
          end,
          PushEscapeHandler = function() escapes = escapes + 1 end,
          PopEscapeHandler = function() escapes = escapes - 1 end,
          OpenHostedMenu = function(_, back, confirm, dock) switch = confirm dock(control(), false) end,
          -- Under /gpgnet the room closes through the engine's ExitApplication, which calls ReturnToMenu itself.
          SafeQuit = function() exits = exits + 1 end,
          ReturnToMenu = function() returns = returns + 1 end,
          FindListedGame = function(uid)
              return uid ~= 'gone' and { uid = uid, title = 'Next', host = 'Other', seated = uid == 'own' } or nil
          end,
          Message = function(_, title, why) refused = title .. ': ' .. why end,
          NextSteamJoin = function()
              local asked = invite
              invite = nil
              if asked then return asked, asked.uid ~= 'gone' and { uid = asked.uid, title = 'Next', host = 'Other' } or nil end
          end,
          SetText = function(_, text) lastText = text end,
      }, { __index = function() return noop end })
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
        return ui
      end
      function IsDestroyed(control) return control.gone end
      function HasCommandLineArg(arg) return arg == '/gpgnet' end
      function GetSystemTimeSeconds() return 100 end
      function FafOnline_Status() return { lobby = 'signedin', match = 'running', matchGame = '1' } end
      function SetFrontEndData(_, target) pending = target end
      local players = { { Human = true, PlayerName = 'Host' }, { Human = true, PlayerName = 'Guest' }, { Human = false } }
      local info = { PlayerOptions = { pairs = function() return ipairs(players) end },
                     Observers = { pairs = function() return ipairs({ { PlayerName = 'Observer' } }) end } }
      view = { root = control(), title = { shown = 'Game' }, match = { state = 'open' }, api = {
          IsHost = function() return host end, IsSinglePlayer = function() return false end,
          GameInfo = function() return info end, NumSlots = function() return 12 end } }
      host = false
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/hostbrowser.lua") + R"LUA(
      -- A guest: two players of twelve slots, Return keeps the room, Leave asks and Cancel stays.
      Open(view)
      assert(lastText == 'In a lobby   2/12', tostring(lastText))
      buttons['']()
      assert(buttons['Leave lobby'] and not buttons['Close lobby'])
      buttons.Cancel()
      Return()
      assert(not view.browser and exits == 0 and escapes == 1 and not pending)
      -- Esc reaches Widgets.CloseNewest first, which calls the dialog's Close: Leave asks again afterwards.
      Open(view)
      local leave = buttons['']
      leave()
      lastModal:Close()
      assert(lastModal.gone, 'Close left the dialog')
      leave()
      assert(modals == 3 and not lastModal.gone, 'modals ' .. modals .. ' gone ' .. tostring(lastModal.gone))
      -- The browser's own Esc, which FAF's chat line calls too: the dialog first, then back to the room.
      assert(view.browser.Escape() and lastModal.gone and view.browser)
      assert(view.browser.Escape() and not view.browser and exits == 0 and escapes == 1)
      -- The host launches while the guest browses: the menu goes, the room stays.
      Open(view)
      view.browser:Destroy()
      assert(not view.browser and exits == 0 and escapes == 1)
      -- A confirmed switch leaves the room and keeps the game to join for the launcher.
      Open(view)
      switch({ uid = '2', source = 'faf', title = 'Next', host = 'Other' })
      buttons['Leave and join']()
      assert(exits == 1 and returns == 0 and escapes == 0 and pending.uid == '2' and pending.at == 100)
      -- The host closes the lobby only after confirming it.
      host, escapes, pending, buttons = true, 1, nil, {}
      Open(view)
      assert(lastText == 'Your lobby   2/12', tostring(lastText))
      buttons['']()
      assert(not buttons['Leave lobby'])
      buttons['Close lobby']()
      assert(exits == 2 and returns == 0 and escapes == 0 and not pending)
      -- Without /gpgnet (a LAN room) the lobby's own way back runs instead.
      function HasCommandLineArg() return false end
      escapes, buttons = 1, {}
      Open(view)
      buttons['']()
      buttons['Close lobby']()
      assert(exits == 2 and returns == 1 and escapes == 0)
      -- A lobby on our server is listed without a FAF connection, a FAF one isn't, and a switch to another game of the server needs no FAF connection.
      function FafOnline_Status() return { lobby = 'failed', match = 'running', matchGame = '', serverGame = true } end
      host, escapes, pending, buttons = false, 1, nil, {}
      Open(view)
      assert(lastText == 'In a lobby   2/12', tostring(lastText))
      switch({ uid = 'h/2', source = 'server', title = 'Next', host = 'h' })
      buttons['Leave and join']()
      assert(returns == 2 and pending.uid == 'h/2' and pending.server and not view.browser)
      -- A FAF game can't be reached without FAF, and the room's own game on the server is no other game: both stay.
      for _, game in { { uid = '2', source = 'faf' }, { uid = 'own', source = 'server' } } do
          escapes, pending, buttons = 1, nil, {}
          Open(view)
          game.title, game.host = 'Next', 'Other'
          switch(game)
          buttons['Leave and join']()
          assert(returns == 2 and not pending and view.browser, game.uid)
          view.browser.Back()
      end
      -- An invite accepted in Steam while in this lobby: asked before leaving it, and its password goes along.
      function LOG() end
      function FafOnline_Status() return { lobby = 'signedin', match = 'running', matchGame = '1' } end
      escapes, pending, buttons, refused = 1, nil, {}, nil
      TakeSteamInvite(view)
      assert(not view.browser)
      invite = { uid = '2', server = false, password = 'pw' }
      TakeSteamInvite(view)
      assert(view.browser and not pending and not invite)
      -- A second one waits until the first is answered.
      invite = { uid = '3', server = false, password = '' }
      TakeSteamInvite(view)
      assert(invite and invite.uid == '3')
      buttons.Cancel()
      TakeSteamInvite(view)
      buttons['Leave and join']()
      assert(pending.uid == '3' and pending.password == nil and not invite)
      invite, escapes, pending = { uid = '2', server = false, password = 'pw' }, 1, nil
      TakeSteamInvite(view)
      buttons['Leave and join']()
      assert(pending.uid == '2' and pending.password == 'pw' and pending.at == 100)
      -- This lobby's own invite does nothing; a game that is gone says so and the lobby stays.
      invite, pending = { uid = '1', server = false, password = '' }, nil
      TakeSteamInvite(view)
      assert(not view.browser and not refused)
      invite = { uid = 'gone', server = false, password = '' }
      TakeSteamInvite(view)
      assert(not view.browser and not pending and refused and string.find(refused, 'Steam', 1, true), refused)
      -- In a server's lobby, the FAF game this player was in before is another game.
      function FafOnline_Status() return { lobby = 'signedin', match = 'running', matchGame = '1', serverGame = true } end
      invite = { uid = '1', server = false, password = '' }
      TakeSteamInvite(view)
      assert(view.browser)
      buttons['Leave and join']()
      assert(pending.uid == '1')
      -- A lobby FAF's client started: it says what to do and stays.
      function FafOnline_Status() return { lobby = 'offline', match = 'idle' } end
      invite, pending, refused = { uid = '2', server = false, password = '' }, nil, nil
      TakeSteamInvite(view)
      assert(not view.browser and not pending and string.find(refused, 'Leave the lobby', 1, true), refused)
    )LUA");
  }

  TEST_F(
    LuaLauncherHostedMenu,
    TheMenuKeepsTheRoomAndRoutesSwitchesThroughConfirmation
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if string.find(path, 'gamecards.lua', 1, true) then
              return {
                  WhyNotJoinable = function(g) if g.started then return 'Started' end end,
                  JoinAsObserver = function(g) return g.full end,
              }
          end
          if string.find(path, 'joinobserve.lua', 1, true) then
              return { Request = function(uid) observing = uid end }
          end
          return { Low = function() return false end, Message = function(_, title) said = title end }
      end
      function FafOnline_Status() return { match = 'running', matchGame = '1', lobby = 'signedin' } end
      function FafOnline_Games() return { { uid = '2', password = true } } end
      function FafOnline_ServerGames() return { { key = '2', name = 'Server game', state = 'lobby' } } end
      function LOG() end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local returned, switched = 0, 0
      -- Only the window construction and painting are replaced; selection and joins are the launcher's own.
      Build = function(menu)
          assert(menu.hosted and menu.root)
          menu.low, menu.online = false, {}
          menu.ShowPage = function(self, page) self.page = page self:Refresh() end
      end
      RefreshOnline = function(menu) assert(menu.hosted) end
      Launcher.TakePendingJoin = function() error('must not consume a join while hosting') end
      local menu = OpenHostedMenu({}, function() returned = returned + 1 end,
          function(game) assert(game.uid == '2') switched = switched + 1 end)
      assert(menu.page == 'online' and menu.lastStatus.match == 'running')
      assert(not menu:WatchReplay('example') and not menu:HostRequest({}))
      -- A co-op mission alone and a restart on another featured mod would end the room too.
      said = nil
      assert(not menu:PlayCoopAlone('coop_mission') and said == 'In a lobby')
      said = nil
      assert(not menu:RestartOn('coop', 'join') and said == 'In a lobby')
      -- The Campaign page may be read over a lobby. A saved mission and the game's own campaign screen end the room.
      menu.PageView = function(_, page) return page == 'coop' and campaignPage end
      said, campaignPage = nil, {}
      menu:Campaign()
      assert(menu.page == 'coop' and not said)
      campaignPage = nil
      menu:Campaign()
      assert(said == 'In a lobby')
      said = nil
      menu:LoadMission()
      assert(said == 'In a lobby')
      said = nil
      menu:LoadSkirmish()
      assert(said == 'In a lobby')
      -- A started game neither switches nor returns.
      menu:JoinGame({ uid = '3', started = true })
      assert(switched == 0 and returned == 0)
      -- A listed FAF game (through the list's Join, password and all) and a game on our servers both ask to switch.
      menu.online.selected = FindListedGame('2', false)
      assert(menu.online.selected.password)
      menu:JoinSelected()
      menu:JoinGame(FindListedGame('2', true))
      assert(switched == 2 and returned == 0 and not observing)
      -- A full lobby uses the observer path and still asks to switch.
      menu:JoinGame({ uid = '2', full = true })
      assert(switched == 3 and returned == 0 and observing == '2')
      -- The player's own game returns to the room.
      menu:JoinGame({ uid = '1' })
      assert(returned == 1)
      -- In a lobby on our server its own card returns too, and another game of the server asks to switch.
      menu.lastStatus = { match = 'running', matchGame = '', serverGame = true, lobby = 'signedin' }
      menu:JoinGame({ uid = '2', source = 'server', seated = true })
      assert(returned == 2 and switched == 3)
      menu:JoinGame({ uid = '2', source = 'server' })
      assert(returned == 2 and switched == 4)
    )LUA");
  }

  TEST_F(
    LuaLauncherHostedMenu,
    AConfirmedSwitchWaitsForTheRoomToCloseAndSurvivesANewLauncher
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if string.find(path, 'gamecards.lua', 1, true) then
              return { WhyNotJoinable = function() end }
          end
          return { Low = function() return false end, Message = function() end }
      end
      frontEnd = { scfaHostedRoomJoin = { uid = '2', server = false } }
      function GetFrontEndData(key) return frontEnd[key] end
      function SetFrontEndData(key, value) frontEnd[key] = value end
      function FafOnline_Games() return { { uid = '2' } } end
      function FafOnline_ServerGames() return {} end
      function LOG() end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local joined = {}
      local function NewLauncher(match)
          local menu = setmetatable({ lastStatus = { lobby = 'signedin', match = match } }, Launcher)
          menu.JoinGame = function(self, game) table.insert(joined, game.uid) end
          return menu
      end
      -- The room is still closing: nothing is taken, and the switch stays for the next launcher.
      NewLauncher('running'):TakePendingJoin()
      assert(table.getn(joined) == 0 and frontEnd.scfaHostedRoomJoin.uid == '2')
      -- A launcher built again once the room has closed joins the chosen game, once.
      local menu = NewLauncher('idle')
      menu:TakePendingJoin()
      menu:TakePendingJoin()
      assert(table.getn(joined) == 1 and joined[1] == '2' and not frontEnd.scfaHostedRoomJoin)
      -- A switch kept through a lost FAF connection: a sign-in more than a minute later drops it instead of joining.
      function GetSystemTimeSeconds() return 1000 end
      frontEnd.scfaHostedRoomJoin = { uid = '2', server = false, at = 1000 - 61 }
      local stale = NewLauncher('idle')
      stale.notify = { Add = function(_, kind, title) told = title end }
      stale:TakePendingJoin()
      assert(table.getn(joined) == 1 and not frontEnd.scfaHostedRoomJoin and told == 'Could not join from lobby')
      frontEnd.scfaHostedRoomJoin = { uid = '2', server = false, at = 1000 - 5 }
      NewLauncher('idle'):TakePendingJoin()
      assert(table.getn(joined) == 2 and not frontEnd.scfaHostedRoomJoin)
    )LUA");
  }

  TEST_F(
    LuaLauncherHostedMenu,
    AnInviteFromSteamJoinsWithItsPasswordOnceTheGameIsListed
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if string.find(path, 'gamecards.lua', 1, true) then
              return { WhyNotJoinable = function() end, JoinAsObserver = function() end }
          end
          return { Low = function() return false end, Message = function() end, Clear = function() end,
                   Request = function() end, Uid = function() end, Colors = {},
                   Now = function() return room end,
                   Dialog = function(_, spec) question, dialog = spec.children[1].text, spec end }
      end
      frontEnd = {}
      function GetFrontEndData(key) return frontEnd[key] end
      function SetFrontEndData(key, value) frontEnd[key] = value end
      games, now = {}, 100
      function FafOnline_Games() return games end
      function FafOnline_ServerGames() return {} end
      function FafOnline_Status() return { lobby = 'signedin', match = 'idle' } end
      function GetSystemTimeSeconds() return now end
      function FafOnline_TakeSteamJoin(look)
          local asked = invite
          if not look then invite = nil end
          return asked
      end
      function LOG(text) logged = (logged or '') .. text end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local joined = {}
      local menu = setmetatable({ lastStatus = { lobby = 'offline', match = 'idle' } }, Launcher)
      menu.Join = function(self, game, password) table.insert(joined, game.uid .. '/' .. tostring(password)) end
      menu.notify = { Add = function(_, kind, title, why) told = title end }
      invite = { uid = '7', server = false, password = 'se cret' }
      menu:TakePendingJoin() -- not signed in to FAF yet: left with the engine
      assert(invite)
      menu.lastStatus.lobby = 'signedin'
      menu:TakePendingJoin() -- FAF's list doesn't have the game yet
      now = 105
      menu:TakePendingJoin()
      assert(table.getn(joined) == 0 and not told and not invite)
      games = { { uid = '7', password = true } }
      -- The launcher was built again meanwhile (the check of the game files does that): the invite is still there.
      menu = setmetatable({ lastStatus = menu.lastStatus, Join = menu.Join, notify = menu.notify }, Launcher)
      menu:TakePendingJoin()
      menu:TakePendingJoin()
      assert(table.getn(joined) == 1 and joined[1] == '7/se cret', joined[1])
      assert(not string.find(logged, 'cret', 1, true), 'the password is in the log')
      -- A game without a password takes none along, whatever the invite says.
      games = { { uid = '8', password = false } }
      invite = { uid = '8', server = false, password = 'old' }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 2 and joined[2] == '8/nil', joined[2])
      -- One that never comes into the list is given up, and says so.
      invite = { uid = '9', server = false, password = '' }
      menu:TakePendingJoin()
      now = 130
      menu:TakePendingJoin()
      assert(table.getn(joined) == 2 and told == 'Could not join from Steam', told)
      -- A room, while the room server hasn't answered yet: waited for longer.
      local rooms = 'connecting'
      function FafOnline_Status() return { lobby = 'signedin', match = 'idle', rooms = rooms } end
      function FafOnline_ServerGames() return {} end
      now, invite, told = 200, { uid = 'room/ab12', server = true, password = 'code' }, nil
      menu:TakePendingJoin()
      now = 240
      menu:TakePendingJoin()
      assert(not told, told)
      rooms = 'live' -- and the room isn't in its list
      menu:TakePendingJoin()
      assert(told == 'Could not join from Steam', told)
      -- One left over from before a game that was played meanwhile isn't joined unasked.
      invite, told = { uid = '7', server = false, password = 'x' }, nil
      games = {}
      menu:TakePendingJoin()
      now, games = now + 300, { { uid = '7', password = true } }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 2 and not told)
      -- Join Game in Steam's friends list brings no password: it is asked for, not sent empty.
      assert(not question)
      games = { { uid = '7', title = 'Friends', password = true } }
      invite = { uid = '7', server = false, password = '' }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 2 and question == 'Password', joined[3])
      -- In a room the player is asked first; the room they are in already is nothing to join.
      question, room = nil, { id = 'ab12', state = 'open' }
      invite = { uid = '7', server = false, password = 'pw' }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 2 and question == 'Leave this lobby and switch games?', question)
      local leave, left = dialog.children[4], nil
      function FafOnline_RoomDo(what) left = what .. table.getn(joined) end
      leave.onClick({ Close = function() end })
      assert(table.getn(joined) == 3 and joined[3] == '7/pw', joined[3])
      assert(left == 'leave2', left) -- before the join: the room server takes nobody who is in another room
      question = nil
      function FafOnline_ServerGames() return { { key = 'room/ab12', uid = 'room/ab12' } } end
      invite = { uid = 'room/ab12', server = true, password = '' }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 3 and not question, question)
      room = nil
      -- One that waited too long joins nothing and says so.
      told, invite = nil, { uid = '7', server = false, password = '', late = true }
      menu:TakePendingJoin()
      assert(table.getn(joined) == 3 and told == 'Could not join from Steam', told)
      -- Signed out: the player hears once that the invite waits for the sign-in, but not while the game signs in.
      told, invite = nil, { uid = '7', server = false, password = 'pw' }
      menu.lastStatus = { lobby = 'offline', signIn = 'working', match = 'idle' }
      menu:TakePendingJoin()
      now = now + 10
      menu:TakePendingJoin()
      assert(not told, told)
      menu.lastStatus.signIn = 'signedout'
      menu:TakePendingJoin()
      assert(not told, told)
      now = now + 5
      menu:TakePendingJoin()
      assert(told == 'An invite from Steam waits' and invite, told)
      told, now = nil, now + 5
      menu:TakePendingJoin()
      assert(not told, told)
      -- The player left FAF's lobby by hand: the accepted invite brings them back into it, and stays for then.
      local retries, answers = 0, true
      function FafOnline_RetryLobby() retries = retries + 1 return answers end
      menu.lastStatus = { lobby = 'off', signIn = 'signedin', match = 'idle', lobbyPaused = true }
      menu:TakePendingJoin()
      assert(retries == 1 and invite and not told, retries)
      -- One that waited too long doesn't, and without an invite nothing reconnects by itself.
      invite.late = true
      menu:TakePendingJoin()
      invite = nil
      menu:TakePendingJoin()
      assert(retries == 1, retries)
    )LUA");
  }

  /**
   * The page's footer while FAF's lobby is left or lost: our servers' games stay listed, and the button reconnects.
   */
  TEST_F(
    LuaLauncherHostedMenu,
    TheFooterReconnectsWhileOtherGamesAreListed
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      local function noop() end
      function Anything()
          return setmetatable({}, { __index = function(self, key)
              if key == 'footerAction' then return nil end -- none is a state of its own
              local made = Anything()
              rawset(self, key, made)
              return made
          end, __call = function() return nil end })
      end
      texts = {}
      theme = setmetatable({ Colors = { bad = 'bad', warn = 'warn', subtle = 'subtle', text = 'text', accent = 'accent' },
          Low = function() return false end, Clicks = function(text) return text end,
          SetText = function(control, text) texts[control] = text end }, { __index = function() return noop end })
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if string.find(path, 'theme.lua', 1, true) then return theme end
          if string.find(path, 'gamecards.lua', 1, true) then
              return { WhyNotJoinable = noop, StartsAgainOn = noop, OpenGames = function() return {} end }
          end
          if string.find(path, 'gamefilters.lua', 1, true) then
              return { Passes = function() return true end, Active = function() return {} end }
          end
          return setmetatable({ PlayerFacts = function() return {} end, IsTest = function() return false end,
              Base = noop, Region = noop, Possible = function() return true end,
              MapTitle = function(map) return map end }, { __index = function() return noop end })
      end
      function GetFrontEndData() end
      function SetFrontEndData() end
      function GetSystemTimeSeconds() return 100 end
      function FafOnline_Games() return {} end
      function FafOnline_ServerGames() return listed end
      function FafOnline_RetryLobby() return true end
      function LOG() end
      WARN = LOG
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local room = { key = 'room/ab12', name = 'A room', state = 'lobby', kind = 'room', humans = 1, humanSeats = 4,
          joinable = true, map = '', host = 'h' }
      local function Footer(status, games, width, selected)
          listed = games
          local label, enabled = nil, nil
          local view = Anything()
          view.unavailable, view.serverChoices, view.regionChoices, view.kinds, view.filterBox = false, false, false, false, false
          view.games = { IsHidden = function() return false end }
          view.search = { edit = { GetText = function() return '' end }, Refresh = function() end }
          view.filters = { kind = 'all' }
          view.grid = setmetatable({ sort = {}, selectedKey = selected and 'server:room/ab12' or false, mode = 'list' },
              { __index = function() return function() end end })
          view.wide = function() return width >= 940 end
          view.footer = {}
          view.footerJoin = { SetLabel = function(_, text) label = text end, SetEnabled = function(_, on) enabled = on end }
          local launcher = setmetatable({ online = view, lastStatus = status, pages = {}, profileLogin = 'Me',
              roomFooter = false, resume = false, hosted = false }, Launcher)
          launcher.FollowServerRequest = function() end
          launcher.Resume = function() end
          launcher.SetOpenGames = function() end
          RefreshOnline(launcher)
          return view.footerAction, label, enabled
      end
      local paused = { signIn = 'signedin', lobby = 'off', match = 'idle', login = 'Me', lobbyPaused = true, server = '' }
      local failed = { signIn = 'signedin', lobby = 'failed', match = 'idle', login = 'Me', lobbyMessage = 'gone', server = '' }
      for _, status in { paused, failed } do
          local action, label, enabled = Footer(status, { room }, 1200)
          assert(action == 'reconnect' and label == 'Reconnect now' and enabled == true, tostring(label))
          -- A narrow window has no other Join than this one: it stays the selected game's.
          action, label, enabled = Footer(status, { room }, 600, true)
          assert(not action and label == 'Join' and enabled == true, tostring(label))
          assert(not Footer(status, {}, 1200)) -- the empty list has its own button
      end
    )LUA");
  }

  TEST_F(
    LuaLauncherHostedMenu,
    TheRestartPromptRefusesOnlyInsideAHostedMenu
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function noop() end
      logic = { GetCurrent = function() return {} end, SetSummonVerifyDialogCallback = noop,
                SetSummonRestartDialogCallback = function(fn) restart = fn end,
                SetCurrent = function() restart(noop, noop) end }
      function import(path)
          if path == '/lua/options/optionsLogic.lua' then return logic end
          if path == '/lua/ui/uiutil.lua' then return { QuickDialog = function(_, text) said = text end } end
          if path == '/scfa/modules/lua/ui/restart.lua' then return { Button = function() return 'Restart', noop end } end
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          return setmetatable({}, { __index = function() return noop end })
      end
      function GetFrame() return {} end
      function LOG() end
      function WARN(text) warned = text end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua") + R"LUA(
      -- The game's options window has no launcher: the restart prompt shows.
      local window = { data = {}, Paint = noop }
      Model(window)
      window:Load()
      window:Apply()
      assert(not warned and said and string.find(said, 'starts again', 1, true), tostring(warned))
      -- The launcher's page: refused while it is opened over a room, else the same prompt.
      for _, hosted in { true, false } do
          said, warned = nil, nil
          local page = { data = {}, Paint = noop, launcher = { hosted = hosted } }
          Model(page)
          page:Load()
          page:Apply()
          local refused = said and string.find(said, 'Leave the lobby', 1, true)
          assert(not warned and said and (refused and true or false) == hosted, tostring(warned))
      end
    )LUA");
  }

  /**
   * Options > Launcher music: the launcher has its music and its movie's sound only when they are wanted, whatever the
   * music volume, which is the games' too.
   */
  TEST_F(
    LuaLauncherHostedMenu,
    TheLaunchersMusicFollowsItsOption
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function noop() end
      options, playing = {}, {}
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/lua/user/prefs.lua' then return { GetOption = function(key) return options[key] end } end
          return setmetatable({}, { __index = function() return noop end })
      end
      function LOG() end
      function HasCommandLineArg() return false end
      function Sound(params) return params.Cue end
      function PlaySound(cue) assert(not playing[cue], cue .. ' twice') playing[cue] = true return cue end
      function StopSound(cue) assert(playing[cue], cue) playing[cue] = nil end
      function IsDestroyed(control) return control.destroyed == true end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local function Sounds() return (playing.Main_Menu and 'music ' or '') .. (playing.AMB_Menu_Loop and 'movie' or '') end
      local hidden = false
      local menu = setmetatable({ movie = {}, pages = {}, screen = false,
          root = { IsHidden = function() return hidden end }, body = { Show = noop } }, Launcher)
      menu.PlaceContent, menu.SetHomeEscape, menu.Refresh = noop, noop, noop
      menu:ShowHome() -- never set: on
      assert(Sounds() == 'music movie', Sounds())
      menu:SetMusic(true) -- on already: once is enough
      menu:SetMusic(false)
      assert(Sounds() == '', Sounds())
      options.scfa_menu_music = false
      menu:ShowHome() -- back from a screen, and a new start: quiet
      assert(Sounds() == '', Sounds())
      menu:SetMusic(true)
      assert(Sounds() == 'music movie', Sounds())
      menu:ShowHome() -- FAF's profile screen left a profile without it
      assert(Sounds() == '', Sounds())
      -- Turned on where the launcher isn't on screen, it waits for the way back.
      options.scfa_menu_music = true
      menu.screen = {}
      menu:SetMusic(true)
      menu.screen, hidden = false, true
      menu:SetMusic(true)
      hidden, menu.root.destroyed = false, true
      menu:SetMusic(true)
      assert(Sounds() == '', Sounds())
      menu.root.destroyed = false
      menu:ShowHome()
      assert(Sounds() == 'music movie', Sounds())
    )LUA");
  }
} // namespace
