// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherReplays : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/replays.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      LoadLauncherLang();
      LoadLauncherServers();
      Run(
        R"(
        ui = { Colors = {}, Scale = function(n) return n end, Upper = launcherLang.Upper, Clicks = launcherLang.T,
               GetOption = function() return 0 end }
        widgets = { MapTitle = function(map) return map == 'scmp_007' and 'Open Palms' or map end,
                    ForgetScenario = function() end }
        function import(path)
            if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
            if path == '/scfa/modules/lua/ui/launcher/widgets.lua' then return widgets end
            if path == '/scfa/modules/lua/ui/launcher/downloads.lua' then return downloads or ui end
            if path == '/scfa/modules/lua/ui/launcher/servers.lua' then return launcherServers end
            return ui
        end
        function ui.Group() return Control() end
        function Game(uid, seconds)
            return { uid = uid, state = 'playing', visibility = 'public', playingSeconds = seconds,
                     title = 'Evening match', map = 'scmp_007', host = 'HostOnly', teams = {
                         { team = '-1', players = { { login = 'Observer' } } },
                         { team = '2', players = { { login = 'Scout', rating = 1400 } } },
                         { team = '3', players = { { login = 'Pilot' } } }
                     } }
        end)"
      );
      LoadModule("downloads", std::string(SCFA_LAUNCHER_LUA_DIR) + "/downloads.lua");
      LoadModule("mapfetch", std::string(SCFA_LAUNCHER_LUA_DIR) + "/mapfetch.lua");
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run(R"(
        local function Noop() end
        local edge = setmetatable({ Set = Noop }, { __call = function() return 100 end })
        function Control()
          return { Left = edge, Right = edge, Top = edge, Bottom = edge, Width = edge, Height = edge,
                   edit = { SetText = Noop, GetText = function() return '' end }, OnChange = Noop,
                   SetText = Noop, SetLabel = Noop, SetOn = Noop, SetEnabled = Noop, SetMap = Noop, Set = Noop,
                   SetBusy = Noop, SetIconName = Noop,
                   DisableHitTest = Noop, Refresh = Noop, GetStringAdvance = function() return 1 end }
        end
        setmetatable(ui, { __index = function() return Control end })
        function ui.Low() return false end
        function widgets.ListAndDetails() return Control(), Control() end
        ui.GetFromCurrentProfile = Noop
        function ui.SetVisible(control, visible) control.visible = visible end
        function ui.SetText(control, text) control.text = text end
        function ui.Button(parent, label, click)
          if label == 'Copy' then linkRow, copy = parent, click
          elseif parent == linkRow then open = click end
          return Control()
        end
        function widgets.VirtualList(parent, columns, pick, opts)
          return { columns = columns, pick = pick, menu = opts and opts.onContext, ResetScroll = Noop,
                   SetItems = function(self, items) self.items = items end }
        end
        function widgets.Heading() return edge end
        widgets.MapPicture, widgets.Tabs, widgets.PlayerTag = Noop, Control, Control
        function widgets.ScrollMark(area) teamArea = area return { Update = Noop } end
        function widgets.Dropdown(row, items, callback) command, choose = items[1][1], callback end
        function GetSystemTimeSeconds() return 1 end
        function CopyToClipboard(url) copied = url return true end
        function OpenURL(url) opened = url end
        function LOG() end
        view = Build({}, Control())
      )");
    }
  };

  TEST_F(
    LuaLauncherReplays,
    VaultLinksUseTheSelectedServerAndOnlyAvailableGameIds
  )
  {
    Run("item = { id = '28261612', available = true }");
    EXPECT_EQ(Str("return VaultReplayLink(item, 'main')"), "https://replay.faforever.com/28261612");
    EXPECT_EQ(Str("return VaultReplayLink(item, 'test')"), "https://replay.faforever.xyz/28261612");
    // A link is for everybody: the usual address, also from a game that reaches the server at its other ones.
    EXPECT_EQ(Str("return VaultReplayLink(item, 'main-ru')"), "https://replay.faforever.com/28261612");
    EXPECT_EQ(Str("return VaultReplayLink(item, 'test-ru')"), "https://replay.faforever.xyz/28261612");
    EXPECT_TRUE(Bool("return VaultReplayLink({ id = '1', available = false }) == nil"));
    EXPECT_TRUE(Bool("return VaultReplayLink({ available = true }) == nil"));
    for (const std::string id : {"", "0", "-1", "1.5", "123/456", "1?test"}) {
      EXPECT_TRUE(Bool("return VaultReplayLink({ id = '" + id + "', available = true }) == nil")) << id;
    }
  }

  TEST_F(
    LuaLauncherReplays,
    DetailsFollowSelectionAndMenuKeepsTheClickedReplay
  )
  {
    Run(R"(
      function Replay(id, available)
        return { id = id, available = available, mapName = 'Map', featuredMod = 'faf', reviews = 0, players = {} }
      end
      first, second, missing = Replay('41', true), Replay('42', true), Replay('43', false)
      function FafLibrary_Job() return { state = 'done', items = { first, second, missing } } end
      view = Build({}, Control())
      view.tab, view.searchJob, view.searchPage = 'vault', 1, 1
      view:Poll()
      view.vaultList.pick(first, false)
      view.vaultList.menu(first, {}, {})
      view.vaultList.pick(second, false)
      open()
      copy()
    )");
    EXPECT_TRUE(Bool("return linkRow.visible and view.localList.menu == nil and view.liveList.menu == nil"));
    EXPECT_EQ(Str("return command"), "Copy replay link");
    EXPECT_EQ(Str("return opened"), "https://replay.faforever.com/42");
    EXPECT_EQ(Str("return copied"), "https://replay.faforever.com/42");
    Run("choose() command = nil view.vaultList.pick(missing, false) view.vaultList.menu(missing, {}, {})");
    EXPECT_EQ(Str("return copied"), "https://replay.faforever.com/41");
    EXPECT_TRUE(Bool("return not linkRow.visible and command == nil and view.link == nil"));
    Run(R"(
      for i = 1, 6 do first.players[i] = { name = 'Player' .. i, team = 2 } end
      view.vaultList.pick(first, false)
      teamArea:ScrollTo(10)
    )");
    EXPECT_TRUE(Bool("return table.getn(view.teamRows) == 4 and teamArea.top == 4"));
    Run("view.vaultList.pick(second, false)");
    EXPECT_EQ(Num("return teamArea.top"), 1);
  }

  TEST_F(
    LuaLauncherReplays,
    OnlyPublicRunningGamesWithValidIdsAppearLongestFirst
  )
  {
    Run(
      R"(
      local open, closed, friends, locked = Game('4'), Game('5'), Game('6'), Game('7')
      open.state, closed.state, friends.visibility, locked.password = 'open', 'closed', 'friends', true
      rows = LiveItems({ Game('1'), Game('2', 0), Game('3', 300), open, closed, friends, locked,
                         Game('0'), Game('-2'), Game('1.5'), Game('bad'), Game('') }, '')
      )"
    );
    ASSERT_EQ(Num("return table.getn(rows)"), 3);
    EXPECT_EQ(Str("return rows[1].key .. rows[2].key .. rows[3].key"), "321");
    EXPECT_EQ(Num("return rows[1].elapsed"), 300);
    EXPECT_TRUE(Bool("return rows[3].elapsed == nil"));
  }

  TEST_F(
    LuaLauncherReplays,
    SearchesMapTitleFolderGameHostAndPlayersWithoutObservers
  )
  {
    Run("games = { Game('82', 420) } row = LiveItems(games, '')[1]");
    EXPECT_EQ(Str("return row.map"), "scmp_007");
    EXPECT_EQ(Str("return row.title"), "Evening match");
    EXPECT_EQ(Str("return row.host"), "HostOnly");
    ASSERT_EQ(Num("return table.getn(row.players)"), 2);
    EXPECT_EQ(Str("return row.players[1].name"), "Scout");
    EXPECT_EQ(Num("return row.players[1].rating"), 1400);
    EXPECT_EQ(Num("return tonumber(row.players[1].team)"), 2);
    EXPECT_EQ(Str("return row.teamsText"), "Scout  vs  Pilot");
    for (const std::string filter : {"PALMS", "SCMP_007", "EVENING", "hostonly", "pILot"}) {
      EXPECT_EQ(Num("return table.getn(LiveItems(games, '" + filter + "'))"), 1) << filter;
    }
    EXPECT_EQ(Num("return table.getn(LiveItems(games, 'observer'))"), 0);
  }

  TEST_F(
    LuaLauncherReplays,
    WatchRetriesAFailedGeneratorAndWaitsForTheMountedMap
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      local ui = { Leave = Noop, ForgetScenario = Noop, FafGameVersion = function() return 3841 end }
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/mapfetch.lua' then return mapfetch end
          return ui
      end
      LOG, WARN, ConExecute = Noop, Noop, Noop
      local map = 'neroxis_map_generator_1.21.2_eqftqklw5nkmw_ayeq'
      function FafGameFiles_ReplayVersion()
          return { map = map, mapPath = '/maps/' .. map .. '/' .. map .. '.scmap', version = 3841 }
      end
      function ScfaLibrary_HasMap(folder) assert(folder == map) return mounted end
      function ForkThread(fn) worker = fn end
      made, prepared = 0, 0
      function FafLibrary_GenerateMap(args) assert(args.name == map) made = made + 1 return made end
      function FafLibrary_Job(id) return { state = id == 1 and 'failed' or 'done' } end
      function FafLibrary_PrepareReplay() prepared = prepared + 1 return false, 'stop here' end
    )");
    Run(source + "\nTestLauncher = Launcher");
    Run(R"(
      function Watch() TestLauncher:WatchReplay('28295617') end
      Watch()
      Watch()
      assert(made == 1 and prepared == 0)
      worker()
      Watch()
      worker() -- The job ended, but the game still cannot see the map.
      assert(made == 2 and prepared == 0)
      Watch()
      mounted = true
      worker()
      Watch()
    )");
    EXPECT_EQ(Num("return made"), 3);
    EXPECT_EQ(Num("return prepared"), 2);
  }

  TEST_F(
    LuaLauncherReplays,
    AGeneratorThatCannotStartLetsTheNextWatchGoOnWithoutTheMap
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      local ui = { Leave = Noop, ForgetScenario = Noop, FafGameVersion = function() return 3841 end }
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/mapfetch.lua' then return mapfetch end
          return ui
      end
      LOG, WARN, ConExecute = Noop, Noop, Noop
      local map = 'neroxis_map_generator_0.9.0_abc'
      function FafGameFiles_ReplayVersion()
          return { map = map, mapPath = '/maps/' .. map .. '/' .. map .. '.scmap', version = 3841 }
      end
      function ScfaLibrary_HasMap(folder) return false end
      function DiskGetFileInfo(path) return false end
      made, prepared = 0, 0
      function FafLibrary_GenerateMap(args) made = made + 1 return nil, 'no release we may run' end
      function FafLibrary_PrepareReplay() prepared = prepared + 1 return false, 'stop here' end
    )");
    Run(source + "\nTestLauncher = Launcher");
    Run(R"(
      first, why = TestLauncher:WatchReplay('28295618')
      assert(not first and why, 'the first Watch should say the map cannot be made')
      TestLauncher:WatchReplay('28295618')
    )");
    EXPECT_EQ(Num("return made"), 1);
    EXPECT_EQ(Num("return prepared"), 1);
  }

  /**
   * One an earlier replay left in the app's cache isn't asked for again, and one that downloads goes there (forGame).
   */
  TEST_F(
    LuaLauncherReplays,
    AReplaysMissingModsComeFromTheCacheOrGoThere
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      local ui = { Leave = Noop, FafGameVersion = function() return 3841 end }
      function ui.AllMods() return { here = {} } end
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/mapfetch.lua' then return mapfetch end
          return ui
      end
      LOG, WARN, ConExecute = Noop, Noop, Noop
      function FafGameFiles_ReplayVersion() return { mods = { 'here', 'cached', 'new' }, version = 3841 } end
      function ForkThread(fn) fn() end
      asked, installed = '', ''
      function FafLibrary_HasFetchedMod(uid) return uid == 'cached' end
      function FafLibrary_Api(route, query) asked = asked .. query.filter return 1 end
      function FafLibrary_InstallMod(args)
          installed = installed .. args.uid .. ' ' .. args.url .. ' ' .. tostring(args.forGame)
          return 2
      end
      function FafLibrary_Job(id)
          return { state = 'done', data = id == 1 and { data = { { attributes = { downloadUrl = 'zip' } } } } or nil }
      end
      function FafLibrary_PrepareReplay() return true, 'file' end
    )");
    Run(source + "\nTestLauncher = Launcher");
    Run(R"(
      function TestLauncher:StartReplay(playable, live, missing) needs = table.concat(missing, ' ') return true end
      TestLauncher:WatchReplay('28295619')
    )");
    EXPECT_EQ(Str("return asked"), "uid==\"new\"");
    EXPECT_EQ(Str("return installed"), "new zip true");
    EXPECT_EQ(Str("return needs"), "cached new") << "the game takes them from the cache as the replay starts";
    // A profile's mod is the player's: from the vault, whatever a replay left.
    Run("installed = '' TestLauncher:FetchMod('cached')");
    EXPECT_EQ(Str("return installed"), "cached zip nil");
  }

  /**
   * The game has the cache's mods from the launch on, and not at all when the replay can't start.
   */
  TEST_F(
    LuaLauncherReplays,
    AReplayTakesItsModsFromTheCacheOnceItIsLaunched
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      local ui = { SetMainMenuVisible = Noop, MenuCleanup = Noop }
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/mapfetch.lua' then return mapfetch end
          return ui
      end
      LOG, SetFrontEndData = Noop, Noop
      done = ''
      function LaunchReplaySession(file) done = done .. file return file == 'good' end
      function FafLibrary_UseFetchedMods(uids) done = done .. ' ' .. table.concat(uids, ' ') end
    )");
    Run(source + "\nTestLauncher = Launcher Cleanup = function() end");
    Run("TestLauncher.StopSounds = function() end");
    Run("assert(not TestLauncher:StartReplay('bad', false, { 'a' }))");
    EXPECT_EQ(Str("return done"), "bad");
    Run("done = '' assert(TestLauncher:StartReplay('good', false, { 'a', 'b' }))");
    EXPECT_EQ(Str("return done"), "good a b");
    Run("done = '' assert(TestLauncher:StartReplay('good', false, {}))");
    EXPECT_EQ(Str("return done"), "good") << "all its mods are installed";
  }

  /**
   * Nobody chose a replay's map: it goes into the app's cache (forGame).
   */
  TEST_F(
    LuaLauncherReplays,
    AReplaysMissingMapIsFetchedForTheGame
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      local ui = { Leave = Noop, ForgetScenario = Noop, FafGameVersion = function() return 3841 end }
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/mapfetch.lua' then return mapfetch end
          return ui
      end
      LOG, WARN, ConExecute, DiskGetFileInfo = Noop, Noop, Noop, Noop
      function FafGameFiles_ReplayVersion()
          return { map = 'seton.v0003', mapPath = '/maps/seton.v0003/seton.scmap', version = 3841 }
      end
      function ForkThread(fn) fn() end
      function FafLibrary_InstallMap(args)
          installed = args.name .. ' ' .. tostring(args.url) .. ' ' .. tostring(args.forGame)
          return 2
      end
      function FafLibrary_Job() return { state = 'done' } end
      function ScfaLibrary_HasMap(folder) return folder == 'seton.v0003' end
      function FafLibrary_PrepareReplay() return false, 'stop here' end
    )");
    Run(source + "\nTestLauncher = Launcher");
    Run("TestLauncher:WatchReplay('28295620')");
    EXPECT_EQ(Str("return installed"), "seton.v0003 nil true") << "by its folder's name, as a match's map";
  }

  /**
   * Nor the maps of a matchmaker queue, which come before the search starts.
   */
  TEST_F(
    LuaLauncherReplays,
    AQueuesMissingMapsAreFetchedForTheGame
  )
  {
    const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/matchpage.lua";
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Run(R"(
      local function Noop() end
      LOG, WARN = Noop, Noop
      function ForkThread(fn) fn() end
      function DiskFindFiles(folder) return folder == '/maps/here.v0001' and { 'here_scenario.lua' } or {} end
      function FafLibrary_Downloads() return {} end
      function FafLibrary_Api() return 1 end
      installed = ''
      function FafLibrary_InstallMap(args)
          installed = installed .. args.name .. ' ' .. args.url .. ' ' .. tostring(args.forGame)
          return 2
      end
      local function Map(folder)
          return { type = 'mapVersion', attributes = { folderName = folder, downloadUrl = 'zip' } }
      end
      function FafLibrary_Job(id)
          return { state = 'done', data = id == 1 and { included = { Map('here.v0001'), Map('seton.v0003') } } or nil }
      end
    )");
    Run(source);
    Run("FetchPool('ladder1v1', function() fetched = true end)");
    EXPECT_TRUE(Bool("return fetched"));
    EXPECT_EQ(Str("return installed"), "seton.v0003 zip true");
  }

  TEST_F(
    LuaLauncherReplays,
    CachedEighthRowsCannotSkipEveryYield
  )
  {
    Run(R"(
      function IsDestroyed() return false end
      function ForkThread(fn) fn() end
      reads, yields, paints = 0, {}, 0
      function FafLibrary_ReplayInfo(path) reads = reads + 1 return {} end
      function WaitFrames(n) assert(n == 1) table.insert(yields, reads) end
      function view.localList:Arrange(force) assert(force) end
      function view.localList:Paint() paints = paints + 1 end
      view.localItems = {}
      for i = 1, 24 do
          view.localItems[i] = { path = i }
          if math.mod(i, 8) == 0 then view.infos[i] = false end
      end
      view:Known(view.localItems[1])
      view:Known(view.localItems[2])
    )");
    EXPECT_EQ(Num("return reads"), 21);
    EXPECT_EQ(Num("return table.getn(yields)"), 2);
    EXPECT_TRUE(Bool("return yields[1] == 8 and yields[2] == 16"));
    EXPECT_TRUE(Bool("return paints == 1 and not view.readingAll"));
  }

  TEST_F(
    LuaLauncherReplays,
    LocalSearchReusesTheSortedInputUntilAHeaderOrMapTitleChanges
  )
  {
    Run(R"(
      reads, dates = 0, 0
      function FafLibrary_LocalReplays()
          return { { path = 'a', time = 20, file = '100%.fafreplay' }, { path = 'b', time = 10, file = 'b' } }
      end
      function FafLibrary_ReplayInfo(path)
          reads = reads + 1
          return { uid = path, title = 'Evening', map = 'scmp_007',
                   players = { { name = 'Pilot', team = 3 }, { name = 'Scout', team = 2 } } }
      end
      function FafLibrary_LocalTime(time) dates = dates + 1 return 'date ' .. time end
      view:ScanLocal()
      a, b = view.localItems[1], view.localItems[2]
      assert(dates == 0 and table.getn(view:LocalRows('%')) == 1)
      assert(view.localList.columns[4][3](a) == 'date 20' and view.localList.columns[4][3](a) == 'date 20')
      assert(dates == 1 and table.getn(view:LocalRows('scout')) == 0 and reads == 0)
      view:Info(a)
      view.search.edit.GetText = function() return 'ScOuT' end
      view:Refresh()
      firstRows = view.localList.items
      assert(table.getn(firstRows) == 1 and firstRows[1] == a)
      view:Refresh()
      assert(firstRows == view.localList.items)
      view:Info(b)
      view:Refresh()
      assert(table.getn(view.localList.items) == 2 and view.localList.items[2] == b)
      assert(table.getn(view:LocalRows('evening')) == 2 and table.getn(view:LocalRows('scmp')) == 2)
      assert(table.getn(view:LocalRows('open palms')) == 2)
      widgets.MapTitle = function(map) return map end
      assert(table.getn(view:LocalRows('open palms')) == 0)
      assert(view:LocalRows('') == view.localItems and view.localFilter == nil)
      assert(view:TeamsText(a) == 'Scout  vs  Pilot')
      view.lookups.a = { players = { { name = 'Scout', team = 2, result = 'VICTORY' } } }
    )");
    EXPECT_EQ(Num("return reads"), 2);
    EXPECT_EQ(Str("return view:TeamsText(a)"), "Scout (won)");
    Run("ui.GetOption = function() return 1 end");
    EXPECT_EQ(Str("return view:TeamsText(a)"), "Scout");
    Run("view.peeked[a.path] = true");
    EXPECT_EQ(Str("return view:TeamsText(a)"), "Scout (won)");
  }

  TEST_F(
    LuaLauncherReplays,
    RescanningReleasesRemovedAndReplacedHeadersAndStopsTheOldReader
  )
  {
    Run(R"(
      reads, size, count = 0, 1, 10
      function FafLibrary_LocalReplays()
          local list = {}
          for i = 1, count do
              table.insert(list, { path = 'p' .. i, file = 'f' .. i, time = 100 - i, size = i == 2 and size or 1 })
          end
          return list
      end
      function FafLibrary_ReplayInfo(path)
          reads = reads + 1
          return { uid = path, title = 'version ' .. size }
      end
      function ForkThread(fn) fn() end
      function IsDestroyed() return false end
      function WaitFrames(n)
          assert(reads == 8 and n == 1)
          view.lookups.p1, view.lookups.p2, view.lookups.p3 = {}, {}, {}
          view.lengths.p1, view.lengths.p2, view.lengths.p3 = 1, 2, 3
          size, count = 2, 2
          view:ScanLocal()
      end
      view:ScanLocal()
      view.selected = view.localItems[3]
      view:Known(view.localItems[1])
      assert(reads == 8 and not view.readingAll and not view.selected)
      assert(view.lengths.p1 == 1 and view.lookups.p1)
      assert(not view.lengths.p2 and not view.lookups.p2 and not view.infos.p2)
      assert(not view.lengths.p3 and not view.lookups.p3 and not view.infos.p3 and not view.infos.p9)
      assert(view:Title(view.localItems[1]) == 'version 1' and view:Title(view.localItems[2]) == 'version 2')
    )");
    EXPECT_EQ(Num("return reads"), 9);
  }
} // namespace
