// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's Host game dialog and its background battle, without a renderer or a real game server.

#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherHost : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"(
        function noop() end
        LOG, ConExecute, FafOnline_RequestServerGame = noop, noop, noop
        data = {}
        function GetFrontEndData(key) return data[key] end
        function SetFrontEndData(key, value) data[key] = value end
        function GetSystemTimeSeconds() return 0 end
        function SessionIsActive() return session ~= nil end
        function SessionGetScenarioInfo() return { Options = { ScfaMenuBattle = session == 'menu' } } end
        exits, calls = 0, 0
        function ExitGame() exits = exits + 1 end
        function FafOnline_Status() return { serverCount = 1, login = 'Player', loadedMod = 'faf' } end
        function FafOnline_CanHostServerGame() return noServer == nil, noServer end
        function FafOnline_HostServerGame(request)
          calls = calls + 1
          if SessionIsActive() then return false, 'a game is already running' end
          if refusal then return false, refusal end
          hosted = request
          return true
        end

        scenario = '/maps/setons_clutch/setons_clutch_scenario.lua'
        function DiskFindFiles() return { scenario } end
        local edge = setmetatable({ Set = noop }, { __call = function() return 260 end })
        local function Control()
          return { Left = edge, Right = edge, Top = edge, Bottom = edge, Width = edge, Height = edge,
                   SetLabel = noop, SetEnabled = noop, SetMap = noop, Hide = function(self) self.hidden = true end,
                   Paint = noop, Quiet = noop, Destroy = noop }
        end
        local theme = { Colors = {}, Low = function() return false end, Scale = function(n) return n end,
          SetVisible = noop, SetColor = noop,
          SetText = noop, Title = Control, Text = Control, Caption = Control, Cell = Control, Panel = Control,
          Tip = Control, Checkbox = Control, Paragraph = function()
            return { Left = edge, Right = edge, Top = edge, SetText = function(self, text) inlineError = text end }
          end }
        function theme.TextField(parent, width, hint)
          local field = Control()
          local text = hint == 'None: anyone signed in can join' and '1234' or ''
          field.edit = { SetText = function(self, value) text = value end, GetText = function() return text end }
          field.Refresh, field.OnChange = noop, noop
          return field
        end
        function theme.Button(parent, name, click) local c = Control() c.onClick = click return c end
        function theme.Choice(parent, name, width, pick) local c = Control() c.onPick = pick return c end
        frameWidth = 1280
        local widgets = { FrameUnits = function() return frameWidth, 720 end, OpenModals = function() return 0 end, MapPicture = noop, LocalScenario = noop,
          Modal = function(root, width) dialogWidth = width return { panel = Control(), Destroy = noop } end,
          Message = function(root, title, text) message = text end }
        function widgets.VirtualList()
          local list = Control()
          function list:SetItems(items) self.items = items end
          function list:Selected() return self.items[1] end
          function list:IndexOf() return 1 end
          list.ScrollSetTop = noop
          return list
        end
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/battle.lua' then return battle end
          if path == '/scfa/modules/lua/ui/launcher/switchmod.lua' then return switchMod end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then return theme end
          if path == '/scfa/modules/lua/ui/launcher/look.lua' then
            return { Platform = function() return android and 'android' or 'windows' end } end
          if path == '/scfa/modules/lua/ui/launcher/widgets.lua' then return widgets end
          if path == '/scfa/modules/lua/ui/windowlook.lua' then
            return { Open = function(_, open, ...) return open(unpack(arg)) end } end
          if path == '/scfa/modules/lua/ui/launcher/gamecards.lua' then
            return { FeaturedMods = {}, ModName = function(mod) return mod end,
              ForgetModFiles = function(mod) forgotMod = mod end,
              CanReachMod = function(mod) return mod == 'coop' or not android end,
              ModInstallStatus = function(id, status)
                if not rawget(_G, 'FafGameFiles_InstallMod') or type(id) ~= 'string' then return false end
                local mod = string.lower(id)
                if not string.find(mod, '^[a-z0-9_]+$') or (mod ~= 'coop' and android) then return false end
                local loaded = status and string.lower(status.loadedMod or '') or ''
                if loaded == '' or loaded == mod then return false end
                return status.signIn == 'signedin' and 'ready' or 'sign_in'
              end,
              SearchFirst = function(status)
                return status.matchmaking == 'searching' and 'stop the search first' or nil end } end
          -- The dialog's fixed parts are built from layout specs: fields through the theme's stand-in, so the join
          -- code still gets its text, and everything else as a plain control.
          if path == '/scfa/modules/lua/ui/core/ui.lua' then return { Build = function(parent, specs)
            local built = {}
            for _, spec in specs do
              if spec.id then
                built[spec.id] = spec[1] == 'field' and theme.TextField(parent, spec.width, spec.hint) or Control()
              end
            end
            dialogParts = built
            return built
          end } end
          if path == '/scfa/modules/lua/ui/launcher/joinobserve.lua' then
            return { Uid = noop, Clear = noop, Pending = function() return false end }
          end
          if path == '/scfa/modules/lua/ui/launcher/launcher.lua' then
            return { Current = function() return Current and Current() end }
          end
          if path == '/scfa/modules/lua/ui/launcher/roombox.lua' then
            return { Now = function() return roomServer end, Follow = noop }
          end
          if path == '/lua/maui/layouthelpers.lua' then return { AtLeftTopIn = noop, AtRightTopIn = noop,
            AtTopIn = noop, AtRightIn = noop, AtBottomIn = noop } end
          if path == '/lua/user/prefs.lua' then return { -- a test that sets `prefs` keeps what is written
            GetOption = function(key) return options and options[key] end,
            GetFromCurrentProfile = function(key) return prefs and prefs[key] end,
            SetToCurrentProfile = function(key, value) if prefs then prefs[key] = value end end } end
          if path == '/lua/ui/uimain.lua' then return { SetEscapeHandler = noop } end
          if path == '/lua/ui/maputil.lua' then return { LoadScenario = function()
            return { Configurations = { standard = { teams = { { armies = { 1, 2, 3, 4 } } } } } }
          end } end
          return {}
        end
      )");
      std::ifstream battle(SCFA_LAUNCHER_LUA_DIR "/battle.lua", std::ios::binary);
      std::ifstream launcher(SCFA_LAUNCHER_LUA_DIR "/launcher.lua", std::ios::binary);
      std::ifstream switchMod(SCFA_LAUNCHER_LUA_DIR "/switchmod.lua", std::ios::binary);
      ASSERT_TRUE(battle.good() && launcher.good() && switchMod.good());
      Run(std::string(std::istreambuf_iterator<char>(switchMod), {}) + R"(
        switchMod = { ModForMaps = ModForMaps, Possible = Possible, Switch = Switch, TakeAction = TakeAction })");
      Run(std::string(std::istreambuf_iterator<char>(battle), {}) + R"(
        battle = { Leave = Leave, TakePending = TakePending, Loading = Loading, InBattle = InBattle, Broke = Broke,
          FrontEnd = FrontEnd, MayStart = MayStart, Phase = Phase, Settled = Settled, Expected = Expected,
          MatchUnderway = MatchUnderway, EndForMatch = EndForMatch, BuildingOverLoad = BuildingOverLoad }
        function BattleShows() -- as Start and OnGameUI leave it
          loading = true
          data.scfa_battle_starts = { started = 1, failed = 0, shown = true,
            broke = data.scfa_battle_starts and data.scfa_battle_starts.broke }
        end
        function StartLoading() loading = true end
      )");
      Run(std::string(std::istreambuf_iterator<char>(launcher), {}) + R"(
        -- What the dialog offers to host on.
        function Places()
          local names = ''
          for _, choice in OpenHostDialog(NewLauncher({ page = 'online' })).whereChoices do
            names = names .. choice.value .. ' '
          end
          return names
        end
        function CreateIn(place, launcher)
          local dialog = OpenHostDialog(launcher)
          for _, choice in dialog.whereChoices do
            if choice.value == place then choice.onPick(choice) end
          end
          assert(dialog.PickMap('setons_clutch'))
          dialog.SetPlayers(3)
          dialog.createButton.onClick()
        end
        function CreateOnPC()
          current = setmetatable({ page = 'online', Refresh = noop }, Launcher)
          CreateIn('own', current)
        end
        function OpenOnline()
          local dialog = OpenHostDialog(NewLauncher({ page = 'online', Refresh = noop }))
          assert(dialog.PickMap('setons_clutch'))
          return dialog
        end
        function NewLauncher(fields) return setmetatable(fields, Launcher) end
        for name, part in { Launcher = Launcher, UIUtil = UIUtil, Theme = Theme } do rawset(_G, name, part) end
        ForkThread = noop -- a test that lets time pass has its own
        function SetCurrent(launcher) current = launcher end
        function Current() return current end
        function Resume()
          session = nil
          local action = Battle.TakePending(Launcher)
          if action then setmetatable({ Refresh = noop }, Launcher):ResumeAfterBattle(action) end
        end
      )");
    }
  };

  /**
   * A package without the server program offered it, and the game then ended at "no server program" (issue #830).
   */
  TEST_F(
    LuaLauncherHost,
    OnMyPcIsOfferedOnlyWhereAServerCanStart
  )
  {
    EXPECT_TRUE(Bool("return Places() == 'faf server own '"));
    Run("noServer = 'no server program at /game/server'");
    EXPECT_TRUE(Bool("return Places() == 'faf server '"));
    Run("noServer = nil");
    EXPECT_TRUE(Bool("return Places() == 'faf server own '"));
  }

  /**
   * Steam is a place of its own while the game is connected to it, and the game it makes is a FAF game.
   */
  TEST_F(
    LuaLauncherHost,
    AGameOverSteamIsAFafGame
  )
  {
    EXPECT_TRUE(Bool("return Places() == 'faf server own '")); // a build without it
    Run("function FafOnline_SteamState() return steam end steam = 'off'");
    EXPECT_TRUE(Bool("return Places() == 'faf server own '"));
    Run("steam = 'failed'");
    EXPECT_TRUE(Bool("return Places() == 'faf server own '"));
    Run("steam = 'starting'");
    EXPECT_TRUE(Bool("return Places() == 'faf steam server own '"));
    Run(R"(
      steam = 'ready'
      function FafOnline_Host(request) hosted = request return true end
      function Host(place)
        hosted = nil
        local launcher = NewLauncher({ page = 'online', Refresh = noop })
        SetCurrent(launcher)
        CreateIn(place, launcher)
        return hosted
      end)");
    EXPECT_TRUE(Bool("local r = Host('steam') return r ~= nil and r.steam == true and r.mod == 'faf'"));
    EXPECT_TRUE(Bool("local r = Host('faf') return r ~= nil and r.steam == nil"));
    EXPECT_EQ(Num("return calls"), 0); // no server was asked for
  }

  /**
   * The Maps page opens the dialog on its map, whatever the map filters of the last time were.
   */
  TEST_F(
    LuaLauncherHost,
    TheDialogOpensOnTheMapItIsAskedFor
  )
  {
    Run(R"(
      function DiskFindFiles() return { '/maps/raid.v0002/raid_scenario.lua', scenario } end
      function FafOnline_SteamState() return 'ready' end
      function FafOnline_Host(request) sent = request return true end
      prefs = { scfa_host_map = scenario, scfa_host_map_players = 8 } -- the stand-in maps have 4 start spots
      launcher = NewLauncher({ page = 'maps', Refresh = noop })
      SetCurrent(launcher)
      launcher:OpenHostDialog({ map = 'Raid.v0002', title = 'My game on Raid', onHosted = function() told = true end })
      dialog = launcher.hostDialog)");
    EXPECT_EQ(Str("return dialog.mapList.selectedKey"), "/maps/raid.v0002/raid_scenario.lua");
    EXPECT_EQ(Num("return table.getn(dialog.mapList.items)"), 2.0);
    EXPECT_EQ(Num("return prefs.scfa_host_map_players"), 8.0) << "the player's own filter stays for the next time";
    Run(R"(
      for _, choice in dialog.whereChoices do
        if choice.value == 'steam' then choice.onPick(choice) end
      end
      dialog.createButton.onClick())");
    EXPECT_TRUE(Bool("return told and sent.steam == true and sent.title == 'My game on Raid'"));
    EXPECT_TRUE(Bool("return prefs.scfa_host_title == nil")) << "the title was for this map alone";
    // A map that isn't listed: none is chosen, not the one of the last game.
    Run("prefs = { scfa_host_map = scenario } launcher:OpenHostDialog({ map = 'gone' })");
    EXPECT_TRUE(Bool("return launcher.hostDialog.mapList.selectedKey == nil"));
  }

  /**
   * After a new start on another mod's files Steam may connect later than FAF does.
   */
  TEST_F(
    LuaLauncherHost,
    AGameOverSteamWaitsForSteamAfterANewStart
  )
  {
    Run(R"(
      now, steam = 10, 'off'
      function GetSystemTimeSeconds() return now end
      function FafOnline_SteamState() return steam end
      function FafOnline_Host(request) sent = request return true end
      function Again()
        sent = nil
        launcher = NewLauncher({ page = 'online', resumeSince = 0,
          resume = { kind = 'host', map = 'm', mod = 'coop', title = 'Landing', steam = true } })
      end
      Again()
      launcher:Resume({ lobby = 'signedin', match = 'idle' }))");
    EXPECT_TRUE(Bool("return sent == nil and launcher.resume ~= false"));
    Run("steam = 'starting' launcher:Resume({ lobby = 'signedin', match = 'idle' })");
    EXPECT_TRUE(Bool("return sent ~= nil and sent.steam == true and launcher.resume == false"));
    // Without Steam it is asked for in the end: the engine's answer says why there is no game.
    Run("steam = 'off' Again() launcher:Resume({ lobby = 'signedin', match = 'idle' }) now = 31");
    EXPECT_TRUE(Bool("return sent == nil"));
    Run("launcher:Resume({ lobby = 'signedin', match = 'idle' })");
    EXPECT_TRUE(Bool("return sent ~= nil"));
  }

  /**
   * Their row stands beside the dialog's title, and in German it covered the title.
   */
  TEST_F(
    LuaLauncherHost,
    ThePlacesLeaveRoomForTheTitle
  )
  {
    EXPECT_TRUE(Bool("return Places() == 'faf server own ' and dialogWidth == 820 and not dialogParts.head.hidden"));
    Run("function FafOnline_SteamState() return 'ready' end");
    EXPECT_TRUE(
      Bool("return Places() == 'faf steam server own ' and dialogWidth == 940 and not dialogParts.head.hidden")
    );
    Run(R"(
      roomServer = { name = 'Room' }
      local status = FafOnline_Status
      function FafOnline_Status() local s = status() s.rooms = 'live' return s end
    )");
    EXPECT_TRUE(Bool("return Places() == 'faf steam server own room ' and dialogWidth == 940"));
    EXPECT_TRUE(Bool("return not dialogParts.head.hidden"));
    Run("frameWidth = 860"); // no room for both: the places stay
    EXPECT_TRUE(Bool("return Places() == 'faf steam server own room ' and dialogWidth == 836"));
    EXPECT_TRUE(Bool("return dialogParts.head.hidden"));
  }

  TEST_F(
    LuaLauncherHost,
    StartingAgainOnAnotherModLeavesTheScreenUntilTheCallerIsDone
  )
  {
    // The dialog or page that asked goes on after it, and repaints controls of the launcher's screen.
    Run(R"(
      threads, quits = {}, 0
      function ForkThread(run) table.insert(threads, run) end
      function ExitApplication() quits = quits + 1 end
      function FafOnline_RestartOn(mod, action) restarted = mod .. ' ' .. action.kind return true end
      root = { Destroy = function(self) self.gone = true end }
      launcher = NewLauncher({ page = 'online', root = root, StopSounds = noop })
      assert(launcher:HostRequest({ map = 'scmp_009', mod = 'coop' }))
      assert(restarted == 'coop host')
    )");
    EXPECT_TRUE(Bool("return root.gone == nil"));
    EXPECT_EQ(Num("return quits"), 0.0);
    Run("for _, run in threads do run() end");
    EXPECT_TRUE(Bool("return root.gone == true"));
    EXPECT_EQ(Num("return quits"), 1.0);
  }

  /**
   * On co-op's files a skirmish map has no start positions: after a co-op game was joined, the lobby had two closed
   * slots.
   */
  TEST_F(
    LuaLauncherHost,
    ASkirmishLeavesTheFilesOfCoopFirst
  )
  {
    Run(R"(
      ForkThread = noop
      function FafOnline_Status() return { loadedMod = loaded } end
      function FafOnline_RestartOn(mod, action)
        if refusal then return false, refusal end
        restarts, asked = restarts + 1, action
        return mod == 'faf'
      end
      function On(mod)
        loaded, restarts, opened, page = mod, 0, 0, nil
        launcher = NewLauncher({ page = 'online', StopSounds = noop,
          TutorialPrompt = function(self, go) go() end,
          OpenScreen = function(self, name) assert(name == 'Skirmish') opened = opened + 1 end,
          ShowPage = function(self, name) page = name end })
        return launcher
      end)");
    for (const char* const mod : {"coop", "tutorials"}) {
      Run("On('" + std::string(mod) + "'):Skirmish()");
      EXPECT_EQ(Num("return restarts"), 1.0) << mod;
      EXPECT_EQ(Num("return opened"), 0.0) << mod;
    }
    // The new start goes on with it, on the page it was asked for on, without a sign-in to FAF. A join waits for one.
    Run(R"(
      function GetSystemTimeSeconds() return 10 end
      On('faf')
      launcher.resume, launcher.resumeSince = asked, 0
      launcher:ResumeWithoutLobby())");
    EXPECT_EQ(Num("return opened"), 1.0);
    EXPECT_EQ(Num("return restarts"), 0.0);
    EXPECT_EQ(Str("return page"), "online");
    Run(R"(
      launcher.resume = { kind = 'join' }
      launcher:ResumeWithoutLobby())");
    EXPECT_EQ(Str("return launcher.resume.kind"), "join");
    // Any other featured mod keeps its skirmish, and so does co-op when the game can't start again.
    Run("On('nomads'):Skirmish()");
    EXPECT_EQ(Num("return opened + restarts * 10"), 1.0);
    Run("refusal = 'a match is running' On('coop'):Skirmish()");
    EXPECT_EQ(Num("return opened + restarts * 10"), 1.0);
  }

  /**
   * Issue #1411: the saved skirmishes, in the window the room's button opens, without a room first.
   */
  TEST_F(
    LuaLauncherHost,
    TheLauncherOffersASavedSkirmish
  )
  {
    Run(R"(
      ForkThread = noop
      local imports = import
      function import(path)
        if path ~= '/lua/ui/dialogs/saveload.lua' then return imports(path) end
        return { CreateLoadDialog = function(host, back, kind) shown = { host, back, kind or 'skirmish' } end }
      end
      function FafOnline_Status() return { loadedMod = loaded } end
      function FafOnline_RestartOn(mod, action) restarts, asked = restarts + 1, action return true end
      function On(mod)
        loaded, restarts, shown = mod, 0, nil
        launcher = NewLauncher({ page = 'online', StopSounds = noop, ShowPage = noop,
          OpenScreen = function(self, name, open) open('the screen', 'the way back') end })
        return launcher
      end
      On('faf'):LoadSkirmish())");
    EXPECT_EQ(Str("return table.concat(shown, ', ')"), "the screen, the way back, skirmish");
    // From co-op's files it goes to the usual ones first, and on with it there.
    Run("On('coop'):LoadSkirmish()");
    EXPECT_EQ(Num("return restarts"), 1.0);
    EXPECT_TRUE(Bool("return shown == nil and asked.what == 'LoadSkirmish'"));
    Run(R"(
      function GetSystemTimeSeconds() return 10 end
      On('faf')
      launcher.resume, launcher.resumeSince = asked, 0
      launcher:ResumeWithoutLobby())");
    EXPECT_TRUE(Bool("return shown ~= nil"));
  }

  /**
   * The player is signed in already when the menus come up on the other files, so a page asks while it is built: what
   * was asked for waits until they stand.
   */
  TEST_F(
    LuaLauncherHost,
    WhatWasAskedForWaitsUntilTheMenusStand
  )
  {
    Run(R"(
      function GetSystemTimeSeconds() return 10 end
      launcher = NewLauncher({ page = 'online', resume = { kind = 'coopsolo', map = 'm' }, resumeSince = 0,
        resumeHeld = true, PlayCoopAlone = function(self, map) played = map return true end })
      launcher:Resume({ lobby = 'signedin' }))");
    EXPECT_TRUE(Bool("return played == nil and launcher.resume ~= false"));
    Run("launcher.resumeHeld = false launcher:ResumeWithoutLobby()");
    EXPECT_EQ(Str("return played"), "m");
  }

  /**
   * A room is asked for with a region that has a server, the player's last one when it is among them.
   */
  TEST_F(
    LuaLauncherHost,
    ARoomIsMadeInARegionThatHasAServer
  )
  {
    Run(R"(
      state = 'live'
      function FafOnline_Status() return { serverCount = 0, rooms = state, login = 'Player', loadedMod = loaded } end
      function FafOnline_MakeRoom(request)
        if refusal then return false, refusal end
        made = request
        return true
      end
      function Make()
        made, inlineError = nil, nil
        CreateIn('room', NewLauncher({ page = 'online', Refresh = noop }))
      end
      loaded = 'faf'
      roomServer = { regions = { 'eu', 'ru' } }
    )");
    EXPECT_EQ(Str("return Places()"), "faf room ");
    Run("prefs = { scfa_room_region = 'ru' } Make()");
    EXPECT_TRUE(Bool("return made.region == 'ru' and made.map == 'setons_clutch' and made.players == 3"));
    EXPECT_TRUE(Bool("return made.code == '1234'"));
    Run("prefs = { scfa_room_region = 'gone' } Make()");
    EXPECT_EQ(Str("return made.region"), "eu");
    Run("refusal = 'no way' Make()");
    EXPECT_TRUE(Bool("return made == nil and string.find(inlineError, 'no way') ~= nil"));
    Run("refusal = nil roomServer = { regions = {} } Make()");
    EXPECT_TRUE(Bool("return made == nil and inlineError ~= nil"));
    // It plays on the files of our servers: from co-op's the game goes there first.
    Run(R"(
      roomServer = { regions = { 'eu' } }
      loaded = 'coop'
      ForkThread = noop
      function FafOnline_SwitchTo() return false, 'not now' end
      function FafOnline_RestartOn(mod, action) asked = action return true end
      Make())");
    EXPECT_TRUE(
      Bool("return made == nil and asked.kind == 'makeroom' and asked.region == 'eu' and asked.mod == 'faf'")
    );
    // Without a room server that answers there is no such choice.
    Run("state = 'failed'");
    EXPECT_EQ(Str("return Places()"), "");
  }

  /**
   * The files of the mod it went to are checked before the game is created, as the check before was for the others.
   */
  TEST_F(
    LuaLauncherHost,
    AGameOnAnotherModsFilesIsHostedOnceTheyAreChecked
  )
  {
    Run(R"(
      function GetSystemTimeSeconds() return 10 end
      function FafOnline_Host(request) hosts = (hosts or 0) + 1 hosted = request return true end
      function On(answer, why)
        launcher = NewLauncher({ page = 'online', resume = { kind = 'host', map = 'm', mod = 'coop' }, resumeSince = 0,
          updates = { BeforeMatch = function(self, after) kept = after return answer, why end } })
        launcher:Resume({ lobby = 'signedin' })
      end
      On('later'))");
    EXPECT_TRUE(Bool("return hosts == nil and launcher.lastError == nil"));
    EXPECT_TRUE(Bool("return kept.method == 'HostRequest' and kept.args[1].map == 'm' and kept.args[1].kind == nil"));
    Run("On(nil, 'too new')");
    EXPECT_TRUE(Bool("return hosts == nil and string.find(launcher.lastError, 'too new') ~= nil"));
    Run("On('go')");
    EXPECT_TRUE(Bool("return hosts == 1 and hosted.mod == 'coop'"));
  }

  /**
   * A change of files ends the menu battle first, and the page that asked for it goes with that.
   */
  TEST_F(
    LuaLauncherHost,
    WhatIsRefusedAfterTheMenuBattleIsSaid
  )
  {
    Run(R"(
      WARN, ForkThread = noop, noop
      function FafOnline_SwitchTo() return false, 'a search for a match is running' end
      function FafOnline_RestartOn() return refusal == nil, refusal end
      function FafOnline_FeaturedModFiles() return missing == nil, missing end
      local real = import
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/updates.lua' then
          return { StagedGameVersion = function() return 3842 end }
        end
        return real(path)
      end
      function Mission()
        session = 'menu'
        started, why = NewLauncher({ page = 'coop' }):PlayCoopAlone('scca_coop_e01')
      end
      function After()
        session, said = nil, nil
        NewLauncher({ page = 'coop', root = { Destroy = noop }, StopSounds = noop,
          updates = { ApplyGameFiles = function() return false, 'lua.nx2 is in use' end, DropWaiting = noop },
          notify = { Add = function(self, kind, title, text) said = text end } }):ResumeAfterBattle(battle.TakePending(Launcher))
      end
      refusal = 'a search for a match is running'
      Mission()
      After())");
    EXPECT_TRUE(Bool("return started == true and exits == 1"));
    EXPECT_TRUE(Bool("return said ~= nil and string.find(said, refusal) ~= nil"));
    Run("refusal = nil Mission() After()");
    EXPECT_TRUE(Bool("return started == true and exits == 2 and said == nil"));
    // Files that aren't there are known before: the battle goes on, and the page itself says it.
    Run("missing = 'not on this computer' Mission()");
    EXPECT_TRUE(Bool("return started == false and exits == 2 and string.find(why, missing) ~= nil"));
    EXPECT_TRUE(Bool("return battle.TakePending(Launcher) == nil"));
    // Nor does it end for a mission during a search. The way to the usual files, which matches play on, stays open.
    Run(R"(
      missing = nil
      function FafOnline_Status() return { loadedMod = 'faf', matchmaking = 'searching' } end
      Mission())");
    EXPECT_TRUE(Bool("return started == false and why == 'stop the search first' and exits == 2"));
    Run(R"(
      session = nil
      assert(NewLauncher({ page = 'coop', root = { Destroy = noop }, StopSounds = noop }):RestartOn('faf',
        { kind = 'search' })))");
    // For anything but the search itself, only the way in place is open: a new start would end the search.
    Run("restarted, first = NewLauncher({ page = 'coop' }):RestartOn('faf', { kind = 'campaign' })");
    EXPECT_TRUE(Bool("return restarted == false and first == 'stop the search first'"));
    // An update of FAF's files is tried again by itself: only a game that waited for it is lost.
    Run("session = 'menu' battle.Leave('ApplyGameFiles', {}) After()");
    EXPECT_TRUE(Bool("return exits == 3 and said == nil"));
    Run("session = 'menu' battle.Leave('ApplyGameFiles', { { method = 'HostRequest', args = {} } }) After()");
    EXPECT_TRUE(Bool("return exits == 4 and string.find(said, '3842') ~= nil and string.find(said, 'in use') ~= nil"));
  }

  /**
   * FAF's lobby takes no game from a player who searches: the page that asked says so, and the menu battle goes on.
   */
  TEST_F(
    LuaLauncherHost,
    NoGameIsHostedDuringASearch
  )
  {
    Run(R"(
      hosts, state = 0, 'searching'
      function FafOnline_Status() return { loadedMod = 'faf', matchmaking = state } end
      function FafOnline_Host() hosts = hosts + 1 return true end
      session = 'menu'
      hosted, why = NewLauncher({ page = 'online' }):HostRequest({ map = 'm', mod = 'faf' }))");
    EXPECT_TRUE(Bool("return hosted == false and why == 'stop the search first' and hosts == 0"));
    EXPECT_TRUE(Bool("return battle.TakePending(Launcher) == nil"));
    Run(
      "state, session = 'idle', nil hosted = NewLauncher({ page = 'online' }):HostRequest({ map = 'm', mod = 'faf' })"
    );
    EXPECT_TRUE(Bool("return hosted == true and hosts == 1"));
  }

  /**
   * Our servers run FAF's usual files. A game on another featured mod's connected to them as it was, so after a Nomads
   * game its lobby came up with the Nomads' scripts.
   */
  class LuaLauncherServerGame : public LuaLauncherHost
  {
  protected:
    void SetUp() override
    {
      LuaLauncherHost::SetUp();
      Run(R"(
        ForkThread, WARN = noop, noop
        now, joins, asks, restarts = 0, 0, 0, 0
        function GetSystemTimeSeconds() return now end
        function FafOnline_Status() return { loadedMod = loaded, lobby = 'signedin', serviceList = services } end
        function FafOnline_JoinServer(uid) joins, joined = joins + 1, uid return true end
        function FafOnline_RequestServerGame(request) asks, asked = asks + 1, request return true end
        function FafOnline_ServerGames() return listed end
        function FafOnline_RestartOn(mod, action)
          if refused then return false, refused end
          restarts, went, kept = restarts + 1, mod, action
          return true
        end
        -- What is on screen on the files of `mod`, and what the new start on the kept action has.
        function On(mod, resume)
          loaded, listed, services = mod, {}, {}
          launcher = NewLauncher({ page = 'online', Refresh = noop, StopSounds = noop, resume = resume or false,
            resumeSince = now })
          return launcher
        end
        function Pass() launcher:Resume(FafOnline_Status()) end
        ours = { key = 'eu/7', name = 'Ours', state = 'lobby', joinable = true, map = 'm', humans = 1, humanSeats = 4 }
      )");
    }
  };

  TEST_F(
    LuaLauncherServerGame,
    AJoinGoesToTheServersFilesFirstAndConnectsThereOnceTheLobbyIsListed
  )
  {
    for (const char* const mod : {"nomads", "fafdevelop", "fafbeta", "tutorials"}) {
      Run("restarts = 0 On('" + std::string(mod) + "'):Join({ source = 'server', uid = 'eu/7' }, 'code')");
      EXPECT_EQ(Num("return joins"), 0.0) << mod;
      EXPECT_EQ(Num("return restarts"), 1.0) << mod;
      EXPECT_EQ(
        Str("return went .. ' ' .. kept.kind .. ' ' .. kept.uid .. ' ' .. kept.password"), "faf join eu/7 code"
      );
    }
    Run("On('faf', kept) Pass()");
    EXPECT_TRUE(Bool("return joins == 0 and launcher.resume == kept")); // our servers haven't answered
    Run("listed = { ours } Pass() Pass()");
    EXPECT_TRUE(Bool("return joins == 1 and joined == 'eu/7' and not launcher.resume and not launcher.lastError"));
  }

  TEST_F(
    LuaLauncherServerGame,
    OnTheServersFilesOrWithoutFafsNothingStartsAgain
  )
  {
    for (const char* const mod : {"faf", ""}) {
      Run("joins, restarts = 0, 0 On('" + std::string(mod) + "'):Join({ source = 'server', uid = 'eu/7' })");
      EXPECT_TRUE(Bool("return joins == 1 and restarts == 0")) << mod;
    }
  }

  TEST_F(
    LuaLauncherServerGame,
    AJoinThatWaitsTooLongAndFilesThatCannotChangeAreSaid
  )
  {
    Run("On('faf', { kind = 'join', source = 'server', uid = 'eu/7' }) now = 301 Pass()");
    EXPECT_EQ(Str("return launcher.lastError"), "Gave up waiting for our servers to answer.");
    EXPECT_TRUE(Bool("return not launcher.resume and joins == 0"));
    Run("refused = 'not on this computer' On('nomads'):Join({ source = 'server', uid = 'eu/7' })");
    EXPECT_TRUE(Bool("return joins == 0 and string.find(launcher.lastError, refused) ~= nil"));
    Run("hostedIt = On('nomads'):HostServerGame({ map = 'm', seats = 2 })");
    EXPECT_TRUE(Bool("return hostedIt == false and calls == 0 and string.find(message, refused) ~= nil"));
    Run("ok, why = On('nomads'):RequestServerGame({ map = 'm', seats = { 'human' } })");
    EXPECT_TRUE(Bool("return ok == false and asks == 0 and string.find(why, refused) ~= nil"));
  }

  /**
   * The server that the game starts on this PC runs on the files that the game has loaded.
   */
  TEST_F(
    LuaLauncherServerGame,
    AGameOnThisPcIsHostedOnTheServersFiles
  )
  {
    Run("On('nomads'):HostServerGame({ name = 'n', map = 'm', scenario = '/maps/m', seats = 3, code = 'c' })");
    EXPECT_TRUE(Bool("return calls == 0 and restarts == 1 and went == 'faf'"));
    Run("On('faf', kept) Pass()");
    EXPECT_EQ(Num("return calls"), 0.0);
    Run("services = { { state = 'connecting' }, { state = 'live' } } Pass() Pass()");
    EXPECT_EQ(Num("return calls"), 1.0);
    EXPECT_EQ(
      Str("return hosted.name .. ' ' .. hosted.map .. ' ' .. hosted.scenario .. ' ' .. hosted.seats .. hosted.code"),
      "n m /maps/m 3c"
    );
  }

  TEST_F(
    LuaLauncherServerGame,
    ARequestToOurServersIsSentOnceAndOnTheirFiles
  )
  {
    Run("answer = On('nomads'):RequestServerGame({ map = 'm', seats = { 'human', 'rush' } }, 'M - 2 players')");
    EXPECT_TRUE(Bool("return answer == 'later' and asks == 0 and restarts == 1"));
    Run(R"(
      -- What a new start keeps of an action: texts, numbers and yes or no (FafOnline_RestartOn).
      for key, value in kept do assert(type(value) ~= 'table', key) end
      function OpenWaitingBox(launcher, summary) box = summary end
      On('faf', kept)
      Pass())");
    EXPECT_EQ(Num("return asks"), 0.0);
    Run("services = { { state = 'live' } } Pass() Pass()");
    EXPECT_EQ(Num("return asks"), 1.0);
    EXPECT_EQ(
      Str("return asked.map .. ' ' .. table.concat(asked.seats, ',') .. ' ' .. box"), "m human,rush M - 2 players"
    );
  }

  /**
   * Co-op's files change in place, and the player's request goes on meanwhile: its join is the one that waits.
   */
  TEST_F(
    LuaLauncherServerGame,
    ARequestThatIsReadyWaitsForTheJoinThatWentToTheFiles
  )
  {
    Run(R"(
      function FafOnline_ServerRequest()
        return { state = 'lobby', ready = joins == 0, lobbyKey = 'eu/7', ref = 'r', message = '', position = 0 }
      end
      On('faf', { kind = 'join', source = 'server', uid = 'eu/7', mod = 'faf' })
      launcher:FollowServerRequest({ match = 'idle' }))");
    EXPECT_EQ(Num("return joins"), 0.0);
    Run("listed = { ours } Pass() launcher:FollowServerRequest({ match = 'idle' })");
    EXPECT_EQ(Num("return joins"), 1.0);
  }

  /**
   * The files of a replay's version came, but a search began meanwhile: the next Watch still plays it on them.
   */
  TEST_F(
    LuaLauncherHost,
    ASearchDuringADownloadKeepsAReplaysOwnFiles
  )
  {
    Run(
      R"(
      WARN, LOG, ForkThread, played = noop, noop, function(run) run() end, 0
      local real = import
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/updates.lua' then
          return { FafGameVersion = function() return 3842 end }
        end
        return real(path)
      end
      function FafOnline_Status() return { signIn = 'signedin', matchmaking = 'searching' } end
      function GetSystemTimeSeconds() return 10 end
      function FafLibrary_PrepareReplay(path) return true, path end
      function FafGameFiles_Prepare() return true end
      function FafGameFiles_State() return { state = 'ready', result = 'init' } end
      function FafOnline_PlayReplayOn() played = played + 1 return false, 'no' end
      watcher, films = NewLauncher({ ownFilesTried = {} }), 0
      watcher.EnsureMenuMovie = function() films = films + 1 end
      watcher:WatchOnOwnFiles('r', { mod = 'faf', version = 3800, loadedMod = 'faf' }, function(text) said = text end))"
    );
    EXPECT_TRUE(Bool("return said == 'stop the search first' and played == 0 and watcher.ownFilesTried['r'] == nil"));
    EXPECT_EQ(Num("return films"), 1.0) << "the menu film stands in while the files come";
    Run(R"(
      function FafOnline_Status() return { signIn = 'signedin', matchmaking = 'idle' } end
      watcher:WatchOnOwnFiles('r', { mod = 'faf', version = 3800, loadedMod = 'faf' }))");
    EXPECT_TRUE(Bool("return played == 1 and watcher.ownFilesTried['r'] == true"));
  }

  /**
   * FAF's matchmaker makes its matches on FAF's usual files alone: a match found on others ended for everybody in it.
   */
  TEST_F(
    LuaLauncherHost,
    ASearchForAMatchGoesToTheUsualFilesFirst
  )
  {
    std::ifstream matchPage(SCFA_LAUNCHER_LUA_DIR "/matchpage.lua", std::ios::binary);
    ASSERT_TRUE(matchPage.good());
    Run(R"(
      -- A screen that takes everything: only what a press on Search does counts here.
      local function Any()
        return setmetatable({}, { __call = Any,
          __index = function(self, key) local value = Any() rawset(self, key, value) return value end })
      end
      local real = import
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
        if path == '/lua/user/prefs.lua' then return real(path) end
        if path == '/scfa/modules/lua/ui/remaster/vector.lua' then
          return { Palette = function() return { glow = '000000', core = '000000', dim = '000000', soft = '000000' } end }
        end
        return Any()
      end)");
    Run(std::string(std::istreambuf_iterator<char>(matchPage), {}) + R"(
      function FafOnline_Status() return { loadedMod = loaded } end
      function FafOnline_Queues() return { queues = {} } end
      function FafOnline_Party() return { members = members, invites = {} } end
      function FafOnline_SetFactions() return true end
      function FafOnline_FeaturedModFiles(mod) return missing == nil, missing end
      function FafOnline_Search(name, on) searched = name .. ' ' .. tostring(on) return true end
      function FafOnline_RestartOn(mod, action)
        if refusal then return false, refusal end
        asked, askedMod = action, mod
        return true
      end
      ForkThread = noop
      function Press(mod, searching, updates)
        loaded, asked, askedMod, searched = mod, nil, nil, nil
        view = Build(NewLauncher({ page = 'matchmaking', updates = updates }), {})
        view.Refresh = noop
        view:Toggle({ name = 'tmm2v2', searching = searching })
      end
      members = {}
      Press('faf'))");
    EXPECT_EQ(Str("return searched"), "tmm2v2 true");
    EXPECT_TRUE(Bool("return asked == nil"));
    for (const char* const mod : {"coop", "tutorials", "fafbeta"}) {
      Run("Press('" + std::string(mod) + "')");
      EXPECT_TRUE(Bool("return searched == nil and askedMod == 'faf' and asked.kind == 'search'")) << mod;
      EXPECT_TRUE(Bool("return asked.queue == 'tmm2v2' and asked.party == false and view.notice == nil")) << mod;
    }
    Run("members = { {}, {} } Press('coop')");
    EXPECT_TRUE(Bool("return asked.party == true"));
    // It can't go there: no search, and the page says why. One that runs can always be stopped.
    Run("refusal = 'a match is running' Press('coop')");
    EXPECT_TRUE(Bool("return searched == nil and string.find(view.notice, 'a match is running') ~= nil"));
    Run("refusal, missing = nil, 'not on this computer' Press('coop')");
    EXPECT_TRUE(Bool("return searched == nil and asked == nil and string.find(view.notice, missing) ~= nil"));
    Run("Press('coop', true)");
    EXPECT_EQ(Str("return searched"), "tmm2v2 false");
    // A check of co-op's files, as after every co-op game, would refuse the change in place: the search waits for it.
    Run(R"(
      missing = nil
      Press('coop', false, { BeforeMatch = function(self, after) kept = after return 'later' end }))");
    EXPECT_TRUE(Bool("return searched == nil and asked == nil and view.notice == nil"));
    EXPECT_TRUE(Bool("return kept.method == 'SearchQueue' and kept.args[1] == 'tmm2v2'"));
  }

  /**
   * On the usual files the search goes on, once the lobby has listed its queues; a player who lost the party on the way
   * doesn't search alone.
   */
  TEST_F(
    LuaLauncherHost,
    TheSearchGoesOnOnTheUsualFiles
  )
  {
    Run(R"(
      function GetSystemTimeSeconds() return 10 end
      queues, members = {}, {}
      function FafOnline_Queues() return { queues = queues } end
      function FafOnline_Party() return { members = members } end
      function On(resume)
        shown, searched = nil, nil
        view = { Refresh = noop }
        launcher = NewLauncher({ page = 'online', resume = resume, resumeSince = 0,
          ShowPage = function(self, name) shown = name end, PageView = function() return view end,
          SearchQueue = function(self, name) searched = name end })
        launcher:Resume({ lobby = 'signedin' })
      end
      On({ kind = 'search', queue = 'tmm2v2', party = false }))");
    EXPECT_TRUE(Bool("return shown == nil and launcher.resume ~= false"));
    Run("queues = { { name = 'tmm2v2' } } launcher:Resume({ lobby = 'signedin' })");
    EXPECT_TRUE(Bool("return shown == 'matchmaking' and searched == 'tmm2v2' and launcher.resume == false"));
    Run("On({ kind = 'search', queue = 'tmm2v2', party = true })");
    EXPECT_TRUE(Bool("return shown == 'matchmaking' and searched == nil and view.notice ~= nil"));
    Run("members = { {}, {} } On({ kind = 'search', queue = 'tmm2v2', party = true })");
    EXPECT_TRUE(Bool("return searched == 'tmm2v2' and view.notice == nil"));
    // From any page: the player may look at the queues while the lobby signs in.
    Run(R"(
      function FafOnline_Status() return { loadedMod = 'faf' } end
      launcher = NewLauncher({ page = 'matchmaking', low = false, resume = { kind = 'search' }, TakePendingJoin = noop,
        FollowLeftMatch = noop,
        Resume = function(self, status) resumed = status.loadedMod end })
      launcher:Refresh())");
    EXPECT_EQ(Str("return resumed"), "faf");
    // One that the party's leader started runs already: its page is enough.
    Run("On({ kind = 'search', party = true })");
    EXPECT_TRUE(Bool("return shown == 'matchmaking' and searched == nil and view.notice == nil"));
  }

  /**
   * The leader of a party searches for everybody in it, also for a player whose game stands on co-op's files.
   */
  TEST_F(
    LuaLauncherHost,
    TheLeadersSearchBringsAPartyMemberToTheUsualFiles
  )
  {
    Run(R"(
      ForkThread, WARN = noop, noop
      state = 'idle'
      function FafOnline_Status() return { loadedMod = loaded } end
      function FafOnline_Queues() return { state = state, queues = {} } end
      function FafOnline_Party() return { members = { {}, {} } } end
      function FafOnline_FeaturedModFiles() return true end
      function FafOnline_RestartOn(mod, action)
        asks, asked = asks + 1, action
        if refusal then return false, refusal end
        return mod == 'faf'
      end
      function On(mod)
        loaded, asks, stops, asked, shown = mod, 0, 0, nil, nil
        view = { StopAll = function() stops = stops + 1 end }
        launcher = NewLauncher({ page = 'coop', lastStatus = { match = 'idle' },
          ShowPage = function(self, name) shown = name end, PageView = function() return view end })
      end
      On('coop')
      launcher:FollowPartySearch())");
    EXPECT_EQ(Num("return asks"), 0.0);
    // Not while a match still ends or the files are being checked, which refuse it: asked again after that.
    Run("state = 'searching' launcher.lastStatus.match = 'ending' launcher:FollowPartySearch()");
    Run(R"(
      launcher.lastStatus.match, checking = 'idle', 'working'
      function FafGameFiles_UpdateState() return { state = checking } end
      launcher:FollowPartySearch())");
    EXPECT_EQ(Num("return asks + stops"), 0.0);
    // An update that waits for the files it leaves goes into place first.
    Run(R"(
      checking = 'done'
      On('coop')
      launcher.updates = { stagedGameVersion = 'v', ApplyGameFiles = function() applied = true return true end }
      launcher:FollowPartySearch() launcher:FollowPartySearch())");
    EXPECT_TRUE(Bool("return applied == true and asks + stops == 0"));
    Run("On('coop') launcher:FollowPartySearch() launcher:FollowPartySearch()");
    EXPECT_EQ(Num("return asks"), 1.0);
    EXPECT_TRUE(Bool("return asked.kind == 'search' and asked.party == true and asked.queue == nil and stops == 0"));
    Run("On('faf') launcher:FollowPartySearch()");
    EXPECT_EQ(Num("return asks + stops"), 0.0);
    // Where it can't go there, the search ends rather than the match.
    Run("refusal = 'its files are missing' On('coop') launcher:FollowPartySearch() launcher:FollowPartySearch()");
    EXPECT_TRUE(Bool("return asks == 1 and stops == 1 and shown == 'matchmaking'"));
    EXPECT_TRUE(Bool("return string.find(view.notice, 'its files are missing') ~= nil"));
  }

  /**
   * Co-op and FAF's usual game change places without a new start: the menus' Lua is made anew on the other files and
   * goes on with what was asked for.
   */
  TEST_F(
    LuaLauncherHost,
    ChangesTheFilesInPlaceWhereItCan
  )
  {
    Run(R"(
      threads, built, texts, loaded = {}, 0, 0, 'faf'
      function ForkThread(run) table.insert(threads, run) end
      function doscript(path) assert(path == '/lua/system/Localization.lua') texts = texts + 1 end
      function DiskForgetFileInfo() forgot = true end
      function EngineStartFrontEndUI() built = built + 1 aliveThen, forgotThen = alive, forgot end
      function ExitApplication() error('the game must not end') end
      function FafOnline_Status() return { loadedMod = loaded } end
      function FafOnline_SwitchTo(mod) if refusal then return false, refusal end loaded = mod return true end
      function FafOnline_RestartOn(mod, action) restarted = mod .. ' ' .. action.kind return true end
      __modules = { lobby = {}, launcher = {} }
      alive = true
      launcher = NewLauncher({ page = 'online', StopSounds = noop })
      SetCurrent({ root = { Destroy = function() alive = false end } })
      assert(launcher:RestartOn('coop', { kind = 'join', uid = 7 })))");
    EXPECT_EQ(Str("return loaded"), "coop");
    // The page that asked still paints itself: its modules go in the next frame.
    EXPECT_EQ(Num("return built"), 0.0);
    EXPECT_TRUE(Bool("return __modules.lobby ~= nil"));
    Run("for _, run in threads do run() end");
    EXPECT_EQ(Num("return built"), 1.0);
    EXPECT_EQ(Num("return texts"), 1.0);
    EXPECT_TRUE(Bool("return next(__modules) == nil and restarted == nil"));
    EXPECT_TRUE(Bool("return forgotThen == true"));
    // The old launcher has ended by then: a thread of its that still waits finds another one, or none, and stops.
    EXPECT_TRUE(Bool("return aliveThen == false and Current() == false and launcher.left == true"));
    // The new menus take the action up, once.
    EXPECT_TRUE(Bool("local a = switchMod.TakeAction() return a.kind == 'join' and a.uid == 7"));
    EXPECT_TRUE(Bool("return switchMod.TakeAction() == nil"));
  }

  TEST_F(
    LuaLauncherHost,
    StartsAgainWhereTheFilesCantChangeInPlace
  )
  {
    Run(R"(
      ForkThread = noop
      function FafOnline_Status() return { loadedMod = 'faf' } end
      function FafOnline_SwitchTo() switches = (switches or 0) + 1 return false, 'a map is loading' end
      function FafOnline_RestartOn(mod, action) restarted = mod .. ' ' .. action.kind return true end
      launcher = NewLauncher({ page = 'online', root = { Destroy = noop }, StopSounds = noop })
      assert(launcher:RestartOn('coop', { kind = 'join' })))");
    EXPECT_EQ(Str("return restarted"), "coop join"); // refused in place
    EXPECT_TRUE(Bool("return switchMod.TakeAction() == nil"));
    // Another mod may hook what the menus' Lua runs only as it is made.
    for (const std::string mod : {"nomads", "tutorials"}) {
      Run("assert(launcher:RestartOn('" + mod + "', { kind = 'join' }))");
      EXPECT_EQ(Str("return restarted"), mod + " join");
    }
    EXPECT_EQ(Num("return switches"), 1.0);
  }

  /**
   * After a co-op game the Maps page and the Host game dialog host on FAF's usual files again.
   */
  TEST_F(
    LuaLauncherHost,
    AMapOfThePlayersOwnIsNotHostedOnTheFilesOfCoop
  )
  {
    EXPECT_EQ(Str("return switchMod.ModForMaps({ loadedMod = 'coop' })"), "faf");
    EXPECT_EQ(Str("return switchMod.ModForMaps({ loadedMod = 'tutorials' })"), "faf");
    EXPECT_EQ(Str("return switchMod.ModForMaps({ loadedMod = 'fafbeta' })"), "fafbeta");
    EXPECT_EQ(Str("return switchMod.ModForMaps({ loadedMod = '' })"), "");
  }

  /**
   * One whose simulation breaks after it was shown comes back once, and then not again for this run of the program.
   */
  TEST_F(
    LuaLauncherHost,
    AMenuBattleThatBreaksTwiceIsNotStartedAgain
  )
  {
    Run("WARN = noop function FafOnline_Status() return { match = 'idle' } end Wanted = function() return true end");
    Run("RestoreSound, Backdrop = noop, noop BattleShows()");
    EXPECT_TRUE(Bool("return battle.Broke()"));
    Run("battle.FrontEnd()");
    EXPECT_TRUE(Bool("return not battle.Broke() and battle.MayStart()")); // what breaks now is another game
    Run("BattleShows()");
    EXPECT_TRUE(Bool("return battle.Broke()"));
    Run("battle.FrontEnd()");
    EXPECT_FALSE(Bool("return battle.MayStart()"));
    EXPECT_EQ(Num("return data.scfa_battle_starts.failed"), 0.0); // counted once, not also as never shown
  }

  /**
   * What the player chose ends the battle behind the launcher and goes on once the menus stand again. The new menus
   * started the next battle first, which the resumed choice ended again, and so on without an end:
   * https://github.com/Draiget/scfa-re/issues/1422
   */
  class LuaLauncherAfterBattle : public LuaLauncherHost
  {
  protected:
    void SetUp() override
    {
      LuaLauncherHost::SetUp();
      Run(R"(
        WARN = function(text) table.insert(warned, text) end
        warned = {}
        function HasCommandLineArg() return false end
        function GetCommandLineArg() return nil end
        function GetPreference(key) return key == 'profile.current' and 1 or key == 'profile.profiles' and { {} } or nil end
        function WorldIsLoading() return worldLoads == true end
        GetFrame = noop
        Wanted = function() return true end
        RestoreSound, Backdrop, EndSound = noop, noop, noop
        match = 'idle'
        function FafOnline_Status() return { loadedMod = 'faf', match = match } end
        local stands = {
          ['/lua/ui/uiutil.lua'] = { SetCurrentSkin = noop }, ['/lua/ui/game/gamemain.lua'] = {},
          ['/scfa/modules/lua/ui/windowedmenu.lua'] = { ApplyIfInMenu = noop },
          ['/scfa/modules/lua/ui/uiscale.lua'] = { SetMainMenuVisible = noop },
          ['/scfa/modules/lua/ui/launcher/profilefile.lua'] = { TakeShared = noop, TurnOnShared = noop },
          ['/scfa/modules/lua/ui/lobby/simspeed.lua'] = { State = noop, MaybeStart = noop },
        }
        local real = import
        function import(path) return stands[path] or real(path) end
        for name, value in stands['/lua/ui/uiutil.lua'] do UIUtil[name] = value end

        starts = 0
        function battle.Start() starts = starts + 1 StartLoading() return true end
        Theme.RepaintAll = noop

        -- Threads and their waits. Those due at the same time run in the order they were made, or the other way round.
        threads, clock = {}, 0
        function ForkThread(work) table.insert(threads, { run = coroutine.create(work), due = clock }) end
        function WaitSeconds(seconds) coroutine.yield(seconds) end
        function Wait(seconds, backwards)
          local last = clock + seconds
          while true do
            local next
            for index, thread in threads do
              local due = next and threads[next].due
              if not next or thread.due < due or (thread.due == due and (backwards and index > next or
                not backwards and index < next)) then
                next = index
              end
            end
            if not next or threads[next].due > last then
              clock = last
              return
            end
            local thread = threads[next]
            clock = thread.due
            local ok, wait = coroutine.resume(thread.run)
            assert(ok or string.find(wait, 'broken on purpose'), wait)
            if not ok or coroutine.status(thread.run) == 'dead' then
              table.remove(threads, next)
            else
              thread.due = clock + wait
            end
          end
        end

        -- The menus without their controls: the order in which CreateUI and ShowHome do things is theirs.
        built = 0
        for index = 1, 100 do
          if debug.getupvalue(CreateUI, index) == 'Build' then
            debug.setupvalue(CreateUI, index, function(launcher)
              built = built + 1
              launcher.root = { IsHidden = noop, Destroy = noop }
              launcher.body, launcher.pages = { Show = noop }, {}
            end)
          end
        end
        for _, name in { 'ShowPage', 'PlaceContent', 'SetMusic', 'SetHomeEscape', 'Refresh', 'StopSounds' } do
          Launcher[name] = noop
        end
        -- The battle runs or loads, the player chooses `name`, and the front end builds its menus.
        function Choose(phase, name)
          threads, starts, exits, built, warned = {}, 0, 0, 0, {}
          battle.FrontEnd()
          data = {}
          if phase == 'running' then session = 'menu' else StartLoading() end
          assert(battle.Phase() == phase)
          assert(battle.Leave(name, { 'kept' }) and exits == 1 and battle.Phase() == 'leaving')
          session = nil
          CreateUI()
        end
      )");
    }

    /**
     * Every method that the launcher's files give to Battle.Leave.
     */
    static std::set<std::string> KeptActions()
    {
      std::set<std::string> names;
      for (const char* const file : {"/launcher.lua", "/updates.lua"}) {
        std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + file, std::ios::binary);
        const std::string source(std::istreambuf_iterator<char>(in), {});
        const std::regex call(R"(Battle\.Leave\('(\w+)')");
        for (std::sregex_iterator hit(source.begin(), source.end(), call), end; hit != end; ++hit) {
          names.insert((*hit)[1]);
        }
      }
      return names;
    }
  };

  TEST_F(
    LuaLauncherAfterBattle,
    NoBattleStartsBeforeWhatEndedTheLastOne
  )
  {
    const std::set<std::string> actions = KeptActions();
    EXPECT_GE(actions.size(), 18u);
    for (const std::string& action : actions) {
      SCOPED_TRACE(action);
      EXPECT_TRUE(Bool("return type(Launcher['" + action + "']) == 'function'"));
      for (const char* const phase : {"running", "loading"}) {
        for (const char* const backwards : {"false", "true"}) {
          SCOPED_TRACE(std::string(phase) + ", backwards " + backwards);
          Run("action, phase, backwards = '" + action + "', '" + phase + "', " + backwards);
          Run(R"(
            local method = Launcher[action]
            -- One that opens a screen: the battle comes once that is closed.
            done = 0
            Launcher[action] = function(self, kept)
              if kept == 'kept' then done = done + 1 self.screen = {} end
            end
            Choose(phase, action)
            Wait(30, backwards)
            opened = done .. ' done, ' .. exits .. ' ended, ' .. built .. ' built, ' .. starts .. ' started'
            Current().screen = false
            Current():ShowHome()
            Wait(30, backwards)
            closed = starts
            -- One that opens nothing.
            done = 0
            Launcher[action] = function(_, kept) if kept == 'kept' then done = done + 1 end end
            Choose(phase, action)
            Wait(30, backwards)
            nothing = done .. ' done, ' .. exits .. ' ended, ' .. built .. ' built, ' .. starts .. ' started'
            Launcher[action] = method
          )");
          EXPECT_EQ(Str("return opened"), "1 done, 1 ended, 1 built, 0 started");
          EXPECT_EQ(Num("return closed"), 1.0);
          EXPECT_EQ(Str("return nothing"), "1 done, 1 ended, 1 built, 1 started");
        }
      }
    }
  }

  /**
   * The start that was planned before the player chose something asks again when it is due.
   */
  TEST_F(
    LuaLauncherAfterBattle,
    APlannedStartGivesWay
  )
  {
    Run(R"(
      Launcher.ShowPage = noop
      CreateUI()
      assert(Current().battleStartScheduled)
      SetFrontEndData('scfa_battle_pending', { method = 'ShowPage', args = {} })
      Wait(0.2)
      assert(starts == 0 and not battle.Settled())
      SetFrontEndData('scfa_battle_pending', false)
      Current():MaybeStartBattle()
      worldLoads = true -- a game of the player's own
      Wait(0.2)
      assert(starts == 0)
      worldLoads = false
      Current():MaybeStartBattle()
      Wait(0.2)
      assert(starts == 1 and battle.Phase() == 'loading')
    )");
  }

  TEST_F(
    LuaLauncherAfterBattle,
    TheBattleWaitsForWhatTheChoiceStillDoes
  )
  {
    Run(R"(
      -- A replay's files are on the way, a question is open, a FAF game is being made.
      function Launcher:WatchReplay() self:GetReplay(function() WaitSeconds(5) end) end
      Choose('running', 'WatchReplay')
      Wait(5)
      assert(starts == 0)
      Wait(5)
      assert(starts == 1)
      -- One that breaks off is not waited for until the launcher closes.
      function Launcher:WatchReplay() self:GetReplay(function() WaitSeconds(5) error('broken on purpose') end) end
      Choose('running', 'WatchReplay')
      Wait(4)
      assert(starts == 0)
      Wait(2)
      collectgarbage()
      Wait(1)
      assert(starts == 1)

      function UIUtil.QuickDialog(_, _, _, yes, _, no) answer = no end
      prefs = {}
      Launcher.OpenScreen = function(self) self.screen = {} end
      Choose('running', 'Skirmish')
      Wait(30)
      assert(starts == 0 and answer and not Current().screen)
      answer()
      Wait(30)
      assert(starts == 0 and Current().screen)

      function Launcher:HostRequest() match = 'preparing' end
      Choose('running', 'HostRequest')
      Wait(30)
      assert(starts == 0)
      match = 'failed'
      Wait(1)
      assert(starts == 1)
    )");
  }

  /**
   * A host or join is on its way while the status still says 'idle': FAF hasn't answered yet, or the game files are
   * checked first. A battle that started then built the menus again and the game was lost.
   */
  TEST_F(
    LuaLauncherAfterBattle,
    TheBattleWaitsForTheGameThePlayerChose
  )
  {
    Run(R"(
      function GetSystemTimeSeconds() return clock end
      refusal = ''
      function FafOnline_Status() return { loadedMod = 'faf', match = match, lobby = 'signedin', refusal = refusal } end
      function FafOnline_Host() return true end
      function FafOnline_Join() return true end
      Launcher.AskForMods = noop
      for _, choice in { 'HostRequest', 'Join' } do
        battle.Leave, leaves = function() return false end, battle.Leave
        local function Ask()
          battle.FrontEnd()
          threads, starts, data = {}, 0, {}
          CreateUI()
          local launcher = Current()
          launcher.updates, launcher.resume = nil, nil
          launcher[choice](launcher, { title = 'a game', uid = 7, featuredMod = 'faf' })
          return launcher
        end
        -- FAF answers late, by a refusal; the start planned before the request gives way too.
        local launcher = Ask()
        Wait(10)
        assert(starts == 0, choice)
        refusal = 'bad_password'
        launcher:TakeFafAnswer(FafOnline_Status())
        Wait(9) -- the player reads why
        assert(starts == 0 and launcher.lastError, choice)
        Wait(2)
        assert(starts == 1, choice)
        -- It never answers.
        refusal = ''
        Ask()
        Wait(29)
        assert(starts == 0, choice)
        Wait(2)
        assert(starts == 1, choice)
        -- The files are checked first.
        launcher = Ask()
        local held = true
        SetFrontEndData('scfa_asked_faf', false)
        launcher.updates = { HoldsAction = function() return held end }
        Wait(60)
        assert(starts == 0, choice)
        held = false
        Wait(1)
        assert(starts == 1, choice)
        -- The menus are built again (the window's scale) before FAF refuses: the next ones wait, and say so.
        Ask()
        CreateUI()
        launcher = Current()
        launcher.updates = nil
        Wait(10)
        assert(starts == 0, choice)
        refusal = 'bad_password'
        launcher:TakeFafAnswer(FafOnline_Status())
        assert(launcher.lastError, choice)
        Wait(11)
        assert(starts == 1, choice)
        refusal = ''
        -- A notice says that the files could not be checked.
        launcher = Ask()
        SetFrontEndData('scfa_asked_faf', false)
        local shown = true
        launcher.notify = { Shows = function(_, kind) return shown and kind == 'update' end }
        Wait(20)
        assert(starts == 0, choice)
        shown = false
        Wait(1)
        assert(starts == 1, choice)
        battle.Leave = leaves
      end
    )");
  }

  TEST_F(
    LuaLauncherAfterBattle,
    TheBattleWaitsForTheRoomServer
  )
  {
    Run(R"(
      room = { busy = true }
      function FafOnline_Room() return room end
      function Launcher:MakeRoom() end
      Choose('running', 'MakeRoom')
      Wait(20)
      assert(starts == 0)
      room = { busy = false, refusal = 'full' }
      Wait(1)
      assert(starts == 1)
    )");
  }

  /**
   * A game that still waits for its files gives way to what the player does next, not to a window over the page.
   */
  TEST_F(
    LuaLauncherAfterBattle,
    WhatThePlayerDoesNextDropsAWaitingGame
  )
  {
    Run(R"(
      dropped = 0
      CreateUI()
      Current().updates = { DropWaiting = function() dropped = dropped + 1 end, HoldsAction = noop }
      assert(not battle.Leave('ShowPage', {}) and dropped == 0)
      assert(not battle.Leave('Skirmish', {}) and dropped == 1)
    )");
  }

  TEST_F(
    LuaLauncherAfterBattle,
    TheLastChoiceCountsAndOneThatIsNoneIsDropped
  )
  {
    Run(R"(
      Launcher.Skirmish = function(self) self.screen = 'skirmish' end
      Launcher.PlayFilm = function(self, film) self.screen = film end
      -- Chosen while the battle ends already: the session ends once.
      session = 'menu'
      assert(battle.Leave('Skirmish', {}) and battle.Leave('PlayFilm', { 'intro' }) and exits == 1)
      session = nil
      CreateUI()
      Wait(1)
      assert(Current().screen == 'intro' and starts == 0)

      -- Menus built once more before it was taken carry it out, once.
      Choose('running', 'Skirmish')
      CreateUI()
      Wait(1)
      assert(Current().screen == 'skirmish' and starts == 0 and battle.Phase() == 'idle')

      for _, kept in { { method = 'Gone', args = {} }, { method = 'Skirmish' }, { args = {} }, 'Skirmish' } do
        battle.FrontEnd()
        warned, starts = {}, 0
        data = { scfa_battle_pending = kept }
        CreateUI()
        Wait(1)
        assert(table.getn(warned) == 1 and starts == 1 and not Current().screen,
          table.concat(warned, '; ') .. ' / ' .. starts .. ' / ' .. tostring(Current().screen))
      end

      -- A FAF match goes before it.
      battle.FrontEnd()
      data = { scfa_battle_pending = { method = 'Skirmish', args = {} } }
      battle.EndForMatch()
      assert(battle.Phase() == 'idle')
    )");
  }

  /**
   * What fails after the battle was left is the player's game, and they hear of it.
   */
  TEST_F(
    LuaLauncherHost,
    AGameThatFailsAfterTheMenuBattleIsNotTakenForIt
  )
  {
    Run("BattleShows() session = 'menu' battle.Leave('HostRequest', {})");
    EXPECT_FALSE(Bool("return battle.Broke()"));
    EXPECT_TRUE(Bool("return data.scfa_battle_starts.broke == nil"));
  }

  TEST_F(
    LuaLauncherHost,
    EndsTheMenuBattleBeforeHostingOnceWithTheChosenSettings
  )
  {
    Run("session = 'menu' CreateOnPC()");
    EXPECT_EQ(Num("return exits"), 1);
    EXPECT_EQ(Num("return calls"), 0);
    Run("Resume() Resume()");
    EXPECT_EQ(Num("return calls"), 1);
    EXPECT_TRUE(Bool(R"(
      return hosted ~= nil and hosted.map == 'setons_clutch' and hosted.scenario == scenario and
             hosted.name == "Player's game" and hosted.seats == 3 and hosted.code == '1234'
    )"));
  }

  TEST_F(
    LuaLauncherHost,
    AlsoWaitsForALoadingBattleAndReportsALaterRefusal
  )
  {
    Run("StartLoading() CreateOnPC()");
    EXPECT_EQ(Num("return exits"), 1);
    EXPECT_EQ(Num("return calls"), 0);
    Run("refusal = 'port in use' Resume()");
    EXPECT_EQ(Num("return calls"), 1);
    EXPECT_EQ(Str("return message"), "Could not start the server: port in use");
  }

  /**
   * FAF's lobby creates no game with a title outside ASCII, and the launcher's words are translated: with the Russian
   * launcher the title it offered was refused, and no page said so.
   */
  TEST_F(
    LuaLauncherHost,
    TheTitleIsOneThatFafTakes
  )
  {
    LoadModule("russian", SCFA_LAUNCHER_LUA_DIR "/lang/ru.lua");
    Run(R"(
      __language = 'ru'
      prefs = {}
      local real = import
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang/ru.lua' then return russian end
        return real(path)
      end
      function FafOnline_Host(request) hosts = (hosts or 0) + 1 asked = request return true end
      function Open() dialog = OpenOnline() end
      function Create(title)
        inlineError = nil
        if title then dialog.titleField.edit:SetText(title) end
        dialog.createButton.onClick()
      end
      Open()
      Create())");
    EXPECT_EQ(Str("return asked.title"), "Player's game");
    Run("__language = 'us'");
    // What an older launcher offered and kept is not offered again.
    Run("prefs.scfa_host_title = '\\208\\152 Player' Open() Create()");
    EXPECT_EQ(Str("return asked.title"), "Player's game");
    Run("prefs.scfa_host_title = '4v4 all welcome' Open() Create()");
    EXPECT_EQ(Str("return asked.title"), "4v4 all welcome");
    // One the player types is theirs to change: the dialog says why, and asks FAF nothing.
    Run("hosts = 0 Open() Create('\\208\\152')");
    EXPECT_EQ(Num("return hosts"), 0.0);
    EXPECT_TRUE(Bool("return string.find(inlineError, 'Latin') ~= nil"));
    // The co-op and Maps pages have no title field.
    Run("NewLauncher({}):HostRequest({ title = '\\208\\152', map = 'm', mod = 'faf' })");
    EXPECT_EQ(Str("return asked.title"), "Player's game");
  }

  TEST_F(
    LuaLauncherHost,
    WhoSeesTheGameIsRemembered
  )
  {
    Run(R"(
      prefs = {}
      function FafOnline_Host(request) asked = request return true end
      function Open() dialog = OpenOnline() end
      function Create()
        Open()
        dialog.createButton.onClick()
        return asked.visibility
      end)");
    EXPECT_EQ(Str("return Create()"), "public");
    // The last click counts, also when the dialog was closed without a game.
    Run("Open() dialog.visChoices[2]:onPick()");
    EXPECT_EQ(Str("return Create()"), "friends");
    EXPECT_TRUE(Bool("return dialog.visChoices[2].selected and not dialog.visChoices[1].selected"));
    Run("Open() dialog.visChoices[1]:onPick()");
    EXPECT_EQ(Str("return Create()"), "public");
  }

  TEST_F(
    LuaLauncherHost,
    ARefusalFromFafIsShown
  )
  {
    Run(R"(
      function FafOnline_Host() return true end
      launcher = NewLauncher({ page = 'online' })
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = 'Welcome' }))");
    EXPECT_TRUE(Bool("return not launcher.lastError")); // no request of the player's waits for an answer
    Run(R"(
      assert(launcher:HostRequest({ title = 'a', map = 'm', mod = 'faf' }))
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = '' }))");
    EXPECT_TRUE(Bool("return not launcher.lastError"));
    Run("launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = 'Title must not be empty.' })");
    EXPECT_TRUE(Bool("return string.find(launcher.lastError, 'Title must not be empty.', 1, true) ~= nil"));
    // FAF's game service sends a code.
    Run(R"(
      assert(launcher:HostRequest({ title = 'a', map = 'm', mod = 'faf' }))
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = 'player_not_ready' }))");
    EXPECT_TRUE(Bool("return string.find(launcher.lastError, 'You are still in another game', 1, true) ~= nil"));
    // The connection that the request went over is gone: so is the answer.
    Run(R"(
      assert(launcher:HostRequest({ title = 'a', map = 'm', mod = 'faf' }))
      launcher:TakeFafAnswer({ lobby = 'connecting', match = 'idle', refusal = '' })
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = 'Welcome' }))");
    EXPECT_TRUE(Bool("return not launcher.lastError"));
    // A game that started was the answer: a later notice is about something else.
    Run(R"(
      assert(launcher:HostRequest({ title = 'a', map = 'm', mod = 'faf' }))
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'preparing', refusal = '' })
      launcher:TakeFafAnswer({ lobby = 'signedin', match = 'idle', refusal = 'Server restarts soon' }))");
    EXPECT_TRUE(Bool("return not launcher.lastError"));
  }

  TEST_F(
    LuaLauncherHost,
    HostsImmediatelyWithoutABattle
  )
  {
    Run("CreateOnPC()");
    EXPECT_EQ(Num("return exits"), 0);
    EXPECT_EQ(Num("return calls"), 1);
    EXPECT_TRUE(Bool("return hosted ~= nil and battle.TakePending(Launcher) == nil"));
  }

  TEST_F(
    LuaLauncherHost,
    NeverEndsAPlayerGameAndKeepsTheRefusalInTheDialog
  )
  {
    Run("session = 'player' CreateOnPC()");
    EXPECT_EQ(Num("return exits"), 0);
    EXPECT_EQ(Str("return inlineError"), "Could not start the server: a game is already running");
    EXPECT_TRUE(Bool("return hosted == nil and battle.TakePending(Launcher) == nil"));
  }

  TEST_F(
    LuaLauncherHost,
    MissingFeaturedModFilesDownloadAndSwitchInPlace
  )
  {
    Run(R"(
      threads, installs, switches, forgotMod, loaded, hasFiles = {}, 0, 0, nil, 'faf', false
      ticks, seenMessage = 0, nil
      function ForkThread(run) table.insert(threads, run) end
      function WaitSeconds() seenMessage = launcher and launcher.modInstall and launcher.modInstall.message end
      function FafOnline_Status() return { loadedMod = loaded, signIn = signIn or 'signedin', match = 'idle' } end
      function FafOnline_FeaturedModFiles(mod)
        if hasFiles then return true end
        return false, 'not on this computer'
      end
      function FafGameFiles_InstallMod(mod)
        installs = installs + 1
        fileState = { state = 'working', key = 'mod-' .. mod, index = 1, count = 3, received = 50, total = 100 }
        return true, ''
      end
      function FafGameFiles_State()
        if fileState and fileState.state == 'working' and finishDownload then
          ticks = ticks + 1
          if ticks >= 2 then
            hasFiles = downloadProvidesFiles
            fileState = { state = downloadOutcome, key = fileState.key, message = downloadError or '' }
          end
        end
        return fileState
      end
      function FafOnline_SwitchTo(mod)
        switches = switches + 1
        loaded = mod
        return true
      end
      function FafOnline_RestartOn() error('should switch in place') end
      session = 'menu'
      launcher = NewLauncher({ page = 'coop', root = { Destroy = noop }, StopSounds = noop, Refresh = noop })
      films = 0
      launcher.EnsureMenuMovie = function() films = films + 1 end
      SetCurrent(launcher)
      ok, why = launcher:PlayCoopAlone('scca_coop_e01')
    )");
    // The menu film is asked for as the download starts, not only when it fails.
    EXPECT_EQ(Num("return films"), 1.0);
    // Menu battle stays alive while downloading.
    EXPECT_TRUE(Bool("return ok == true and installs == 1 and exits == 0 and launcher.modInstall ~= nil"));
    EXPECT_TRUE(Bool("return launcher:Busy() == true"));
    // Finish download with files present: forgets cache and asks the menu battle to leave before switching in place.
    Run("finishDownload, downloadProvidesFiles, downloadOutcome = true, true, 'ready' threads[1]()");
    EXPECT_NE(Str("return seenMessage").find("(1/3)... 50 %"), std::string::npos);
    EXPECT_EQ(Str("return forgotMod"), "coop");
    EXPECT_EQ(Num("return exits"), 1.0);
    EXPECT_EQ(Num("return switches"), 0.0);
    EXPECT_TRUE(Bool("return launcher.modInstall == nil and launcher.lastError == nil"));
    // Once the menu battle ends, ResumeAfterBattle calls RestartOn and switches in place.
    Run("session = nil launcher:ResumeAfterBattle(battle.TakePending(Launcher))");
    EXPECT_EQ(Num("return switches"), 1.0);
    EXPECT_EQ(Str("return loaded"), "coop");
    EXPECT_TRUE(Bool("return launcher.lastError == nil"));
  }

  /**
   * A download takes a while: a lobby or a dialog the player opened meanwhile stays, and the next try switches.
   */
  TEST_F(
    LuaLauncherHost,
    ADownloadedModDoesNotTakeThePlayerOutOfAnotherScreen
  )
  {
    Run(R"(
      threads, switches, hasFiles, safe = {}, 0, false, false
      function ForkThread(run) table.insert(threads, run) end
      function WaitSeconds() end
      function FafOnline_Status() return { loadedMod = 'faf', signIn = 'signedin', match = 'idle' } end
      function FafOnline_FeaturedModFiles() return hasFiles, 'not on this computer' end
      function FafGameFiles_InstallMod(mod) hasFiles = true return true, '' end
      function FafGameFiles_State() return { state = 'ready', key = 'mod-coop' } end
      function FafOnline_SwitchTo() switches = switches + 1 return true end
      launcher = NewLauncher({ page = 'coop', root = { Destroy = noop }, StopSounds = noop, Refresh = noop,
        updates = { SafeToRebuild = function() return safe end, DropWaiting = noop } })
      SetCurrent(launcher)
      ok = launcher:RestartOn('coop', { kind = 'coopsolo' })
      hasFiles = false
    )");
    Run("local download = threads[1] hasFiles = true download()");
    EXPECT_TRUE(Bool("return ok == true and switches == 0 and launcher.modInstall == nil"));
    EXPECT_NE(Str("return launcher.lastError").find("doing something else"), std::string::npos);
    Run("safe = true ok = launcher:RestartOn('coop', { kind = 'coopsolo' })");
    EXPECT_TRUE(Bool("return ok == true and switches == 1"));
    // The menu battle that still loads is nothing the player does: the switch waits for it.
    Run(R"(
      hasFiles, safe, loads, launcher.left, launcher.lastError = false, false, true, nil, nil
      function battle.Loading() return loads end
      function WaitSeconds() loads, safe = false, true end
      ok = launcher:RestartOn('coop', { kind = 'coopsolo' })
      hasFiles = true
      threads[table.getn(threads)]()
    )");
    EXPECT_TRUE(Bool("return ok == true and switches == 2 and launcher.lastError == nil"));
  }

  /**
   * The Android app can't start itself again, so it gets no files that only a new start could use.
   */
  TEST_F(
    LuaLauncherHost,
    AndroidDownloadsOnlyWhatItCanSwitchTo
  )
  {
    Run(R"(
      ForkThread, installs, android = noop, 0, true
      function FafOnline_Status() return { loadedMod = 'faf', signIn = 'signedin', match = 'idle' } end
      function FafOnline_FeaturedModFiles() return false, 'not on this computer' end
      function FafGameFiles_InstallMod() installs = installs + 1 return true, '' end
      function FafGameFiles_State() return { state = 'working' } end
      launcher = NewLauncher({ page = 'online', Refresh = noop })
      ok, why = launcher:RestartOn('nomads', { kind = 'join' })
    )");
    EXPECT_TRUE(Bool("return ok == false and installs == 0"));
    EXPECT_NE(Str("return why").find("not on this computer"), std::string::npos);
    Run("ok = launcher:RestartOn('coop', { kind = 'join' })");
    EXPECT_TRUE(Bool("return ok == true and installs == 1"));
    // Nor does it try a new start when the switch in place is refused.
    Run(R"(
      function FafOnline_FeaturedModFiles() return true end
      function FafOnline_SwitchTo() return false, 'an update waits' end
      function FafOnline_RestartOn() restarted = true return true end
      ok, why = launcher:RestartOn('coop', { kind = 'join' })
    )");
    EXPECT_TRUE(Bool("return ok == false and restarted == nil"));
    EXPECT_NE(Str("return why").find("an update waits"), std::string::npos);
  }

  TEST_F(
    LuaLauncherHost,
    MissingFeaturedModFilesRequireSignInAndReportFailuresWithoutLooping
  )
  {
    Run(R"(
      threads, installs, forgotMod, loaded, hasFiles = {}, 0, nil, 'faf', false
      function ForkThread(run) table.insert(threads, run) end
      function WaitSeconds() end
      function FafOnline_Status() return { loadedMod = loaded, signIn = signIn, match = 'idle' } end
      function FafOnline_FeaturedModFiles() return false, 'not on this computer' end
      function FafGameFiles_InstallMod(mod)
        installs = installs + 1
        fileState = { state = 'working', key = 'mod-' .. mod, message = '' }
        return true, ''
      end
      function FafGameFiles_State()
        return { state = outcome, key = 'mod-coop', message = errMsg or '' }
      end
      launcher = NewLauncher({ page = 'coop', root = { Destroy = noop }, StopSounds = noop, Refresh = noop })
      SetCurrent(launcher)
      -- Signed out: returns clear sign-in message without starting download.
      signIn = 'signedout'
      ok, why = launcher:PlayCoopAlone('scca_coop_e01')
    )");
    EXPECT_TRUE(Bool("return ok == false and installs == 0"));
    EXPECT_NE(Str("return why").find("sign in to FAF"), std::string::npos);

    // Failed download: reports error and clears modInstall without retrying.
    Run("signIn, outcome, errMsg = 'signedin', 'failed', 'HTTP 503' ok = launcher:PlayCoopAlone('scca_coop_e01')");
    EXPECT_TRUE(Bool("return ok == true and installs == 1"));
    Run("threads[1]()");
    EXPECT_TRUE(Bool("return launcher.modInstall == nil and installs == 1"));
    EXPECT_NE(Str("return launcher.lastError").find("HTTP 503"), std::string::npos);

    // Different task finished in gFiles: rejected instead of treating another download's ready as this mod.
    Run(R"(
      threads, installs, launcher.lastError = {}, 0, nil
      function FafGameFiles_State() return { state = 'ready', key = 'faf-3810', message = '' } end
      ok = launcher:PlayCoopAlone('scca_coop_e01')
      threads[1]()
    )");
    EXPECT_TRUE(Bool("return ok == true and installs == 1 and launcher.modInstall == nil"));
    EXPECT_NE(Str("return launcher.lastError").find("another download took its place"), std::string::npos);

    // Ready but init file still missing: installed=true guard prevents infinite retry.
    Run(R"(
      threads, installs, launcher.lastError, outcome, errMsg = {}, 0, nil, 'ready', nil
      function FafGameFiles_State() return { state = outcome, key = 'mod-coop', message = errMsg or '' } end
      ok = launcher:PlayCoopAlone('scca_coop_e01')
      threads[1]()
    )");
    EXPECT_TRUE(Bool("return ok == true and installs == 1 and launcher.modInstall == nil"));
    EXPECT_NE(Str("return launcher.lastError").find("not on this computer"), std::string::npos);
  }

  TEST_F(
    LuaLauncherHost,
    WhyNotJoinableAllowsAutoInstallableFeaturedModOnlyWhenSignedIn
  )
  {
    std::ifstream cards(SCFA_LAUNCHER_LUA_DIR "/gamecards.lua", std::ios::binary);
    ASSERT_TRUE(cards.good());
    Run(R"(
      local real = import
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
        if path == '/scfa/modules/lua/ui/launcher/theme.lua' then return { Colors = {}, Scale = function(n) return n end } end
        if path == '/scfa/modules/lua/ui/launcher/widgets.lua' then return {} end
        if path == '/scfa/modules/lua/ui/launcher/look.lua' then
          return { Platform = function() return platform or 'windows' end }
        end
        return real(path)
      end
      function GetSystemTimeSeconds() return 100 end
      function FafOnline_FeaturedModFiles() return false, 'missing' end
      function FafGameFiles_InstallMod() return true, '' end
      coopGame = { source = 'faf', state = 'open', featuredMod = 'coop', players = 1, maxPlayers = 4 }
    )");
    Run(std::string(std::istreambuf_iterator<char>(cards), {}));
    EXPECT_TRUE(Bool("return WhyNotJoinable(coopGame, { loadedMod = 'faf', signIn = 'signedin' }) == nil"));
    EXPECT_NE(
      Str("return tostring(WhyNotJoinable(coopGame, { loadedMod = 'faf', signIn = 'signedout' }))").find("missing"),
      std::string::npos
    );
    EXPECT_TRUE(Bool("return CanInstallMod('fafbeta', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_TRUE(Bool("return CanInstallMod('FAFBETA', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_TRUE(Bool("return CanInstallMod('fafdevelop', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_FALSE(Bool("return CanInstallMod('fafbeta', { loadedMod = 'fafbeta', signIn = 'signedin' })"));
    EXPECT_FALSE(Bool("return CanInstallMod('FAFBETA', { loadedMod = 'fafbeta', signIn = 'signedin' })"));
    // The Android app switches to co-op in place and can't start again for Nomads, FAF Beta or FAF Develop.
    Run(R"(
      function FafOnline_Status() return { loadedMod = 'faf', signIn = 'signedin' } end
      function FafOnline_SwitchTo() return true end
    )");
    EXPECT_TRUE(Bool("return CanInstallMod('nomads', { loadedMod = 'faf', signIn = 'signedin' })"));
    Run("platform = 'android'");
    EXPECT_FALSE(Bool("return CanInstallMod('nomads', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_FALSE(Bool("return CanInstallMod('fafbeta', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_FALSE(Bool("return CanInstallMod('fafdevelop', { loadedMod = 'faf', signIn = 'signedin' })"));
    EXPECT_TRUE(Bool("return CanInstallMod('coop', { loadedMod = 'faf', signIn = 'signedin' })"));
    Run("FafGameFiles_InstallMod = nil");
    EXPECT_NE(
      Str("return tostring(WhyNotJoinable(coopGame, { loadedMod = 'faf', signIn = 'signedin' }))").find("missing"),
      std::string::npos
    );
  }

  TEST_F(
    LuaLauncherHost,
    PlayCoopAloneDropsPlayerAndCoopPartnerSlots
  )
  {
    Run(R"(
      WARN = noop
      function FafOnline_Status() return { loadedMod = 'coop' } end
      function LaunchSinglePlayerSession(s) launched = s end
      import('/scfa/modules/lua/ui/launcher/widgets.lua').LocalScenario = function()
        return { file = '/maps/coop/coop_scenario.lua' }
      end
      local real = import
      function import(path)
        if path == '/lua/singleplayerlaunch.lua' then
          return {
            SetupCampaignSession = function()
              return {
                scenarioInfo = { Options = {} },
                teamInfo = {
                  { ArmyName = 'Player1', Human = true },
                  { ArmyName = 'Seraphim', Human = false },
                  { ArmyName = 'Player2', Human = false },
                  { ArmyName = 'Player3', Human = false },
                  { ArmyName = 'Player4', Human = false },
                  { ArmyName = 'Coop1', Human = false },
                },
              }
            end,
          }
        elseif path == '/lua/ui/lobby/lobbyOptions.lua' then
          return { globalOpts = {}, teamOptions = {} }
        elseif path == '/lua/mods.lua' then
          return { GetCampaignMods = function() return {} end }
        end
        return real(path)
      end
      ok, why = NewLauncher({ page = 'coop' }):PlayCoopAlone('coop_map')
      names = {}
      if launched and launched.teamInfo then
        for _, player in launched.teamInfo do
          table.insert(names, tostring(player.ArmyName))
        end
      end
    )");
    EXPECT_TRUE(Bool("return ok == true and launched ~= nil")) << Str("return tostring(why)");
    EXPECT_EQ(Str("return table.concat(names, ',')"), "Player1,Seraphim");
  }

  /**
   * EnsureMenuMovie uses the module-local Movie class (not a global _G.Movie), starts /movies/main_menu.sfd once when
   * enabled and no battle is running, and skips it when disabled, /nomovie is passed, or a battle is active.
   */
  TEST_F(
    LuaLauncherHost,
    EnsureMenuMovieUsesModuleLocalMovieClass
  )
  {
    std::ifstream launcher(SCFA_LAUNCHER_LUA_DIR "/launcher.lua", std::ios::binary);
    ASSERT_TRUE(launcher.good());
    const std::string source{std::istreambuf_iterator<char>(launcher), std::istreambuf_iterator<char>()};
    Run(R"(
      createdMovies = {}
      rawset(_G, 'Movie', nil)
      function IsDestroyed() return false end
      function HasCommandLineArg(arg) return arg == '/nomovie' and noMovieArg == true end
      function DiskGetFileInfo(path) return path == '/movies/main_menu.sfd' end
      sounds = 0
      function PlaySound() sounds = sounds + 1 return { playing = true } end
      function Sound(def) return def end
      function Root(hidden) return { IsHidden = function() return hidden == true end } end
      options = { mainmenu_bgmovie = true, scfa_menu_music = false }
      local prevImport = import
      function import(path)
        if path == '/lua/maui/movie.lua' then
          return {
            Movie = function(parent)
              local m = {
                parent = parent,
                Width = setmetatable({ Set = function(self, fn) self.fn = fn end }, { __call = function() return 1824 end }),
                Height = setmetatable({ Set = function(self, fn) self.fn = fn end }, { __call = function() return 1024 end }),
                Depth = setmetatable({ Set = function(self, fn) self.fn = fn end }, { __call = function() return 5 end }),
                Set = function(self, file) self.file = file end,
                Loop = function(self, v) self.loop = v end,
                Play = function(self) self.playing = true end,
                DisableHitTest = noop,
              }
              table.insert(createdMovies, m)
              return m
            end,
          }
        elseif path == '/lua/maui/layouthelpers.lua' then
          local helpers = prevImport(path)
          helpers.AtCenterIn = noop
          return helpers
        elseif path == '/scfa/modules/lua/ui/launcher/theme.lua' then
          local t = prevImport(path)
          t.Fill = function(parent, color)
            return {
              parent = parent,
              color = color,
              Depth = setmetatable({ Set = function(self, fn) self.fn = fn end }, { __call = function() return 6 end }),
            }
          end
          return t
        end
        return prevImport(path)
      end
    )");
    Run(source + R"(
      movieLauncher = setmetatable({ root = Root() }, Launcher)
      movieLauncher:EnsureMenuMovie()
      movieLauncher:EnsureMenuMovie()

      disabledLauncher = setmetatable({ root = Root() }, Launcher)
      options.mainmenu_bgmovie = false
      disabledLauncher:EnsureMenuMovie()

      options.mainmenu_bgmovie = true
      noMovieArg = true
      noMovieLauncher = setmetatable({ root = Root() }, Launcher)
      noMovieLauncher:EnsureMenuMovie()

      noMovieArg = false
      battleLauncher = setmetatable({ root = Root(), battle = true }, Launcher)
      battleLauncher:EnsureMenuMovie()
      silent = sounds
      function FilmLauncher(fields) return setmetatable(fields, Launcher) end
    )");
    EXPECT_EQ(Num("return table.getn(createdMovies)"), 1.0);
    EXPECT_EQ(Str("return createdMovies[1].file"), "/movies/main_menu.sfd");
    EXPECT_TRUE(Bool("return createdMovies[1].loop == true and createdMovies[1].playing == true"));
    EXPECT_TRUE(Bool("return movieLauncher.movie == createdMovies[1] and movieLauncher.movieDim.color == 'b8060b10'"));
    EXPECT_TRUE(
      Bool("return disabledLauncher.movie == nil and noMovieLauncher.movie == nil and battleLauncher.movie == nil")
    );
    EXPECT_EQ(Num("return silent"), 0.0) << "the player turned the launcher's music off";

    Run(R"(
      options.scfa_menu_music = true
      function HasCommandLineArg(arg) return arg == '/nomusic' end
      function With(fields)
        sounds = 0
        local launcher = FilmLauncher(fields)
        launcher:EnsureMenuMovie()
        return launcher
      end
      With({ root = Root() }):StartSounds()
      alone = sounds
      With({ root = Root(true) })
      hidden = sounds
      under = With({ root = Root(), screen = {} })
      covered = sounds
      under.screen = false
      under:SetMusic(true)
      back = sounds
    )");
    EXPECT_EQ(Num("return alone"), 1.0) << "the film's sound starts once";
    EXPECT_EQ(Num("return hidden"), 0.0);
    EXPECT_TRUE(Bool("return under.movie ~= nil and covered == 0")) << "the film's sound plays over another screen";
    EXPECT_EQ(Num("return back"), 1.0) << "the player is back in the launcher";
  }
} // namespace
