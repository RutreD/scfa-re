// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The map and the sim mods of a LAN game from its host's computer, in the lobby (data/scfa/modules/lua/ui/lobby/
// lanshare.lua and the lobby hook). The host: who lacks a sim mod isn't turned away but gets it, the game waits, and
// who doesn't take it goes as in FAF's lobby. The player: the map comes from the host before FAF, the mods after a yes.
// Without the option, in a FAF game, or beside another engine everything is as FAF's lobby has it.

#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyLanFiles : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    const char* BeforeHook() const override
    {
      // FAF's lobby, cut to who has which mods: its handler, IsModAvailable and HostUtils.UpdateMods (lobby.lua).
      return R"(
        time, said, sent, launches, turnedAway, updates = 0, {}, {}, 0, nil, 0
        function GetSystemTimeSeconds() return time end
        function AddChatText(text) table.insert(said, text) end
        function UpdateGame() updates = updates + 1 end
        function TryLaunch(...) launches, launchedWith = launches + 1, arg end
        function OnModsChanged() end
        function UpdateClientModStatus(uids) took = uids end
        function FindNameForID(id) return names[id] end
        function FindSlotForID(id) return id == '10' and 2 or nil end
        function SetPlayerOption() end
        names = { ['20'] = 'Bo', ['30'] = 'Cy' }
        installed = { own = { uid = 'own', name = 'Own', location = '/mods/own' } }
        Mods = {
          AllMods = function() return installed end,
          ClearCache = function() end,
          GetGameMods = function() return {} end,
          GetLocallyAvailableMods = function()
            local uids = {}
            for uid in installed do uids[uid] = true end
            return uids
          end,
        }
        selectedSimMods, availableMods, gameInfo.GameMods = {}, {}, {}
        HostUtils = { UpdateMods = function(id, name)
          local new = {}
          for uid in selectedSimMods do
            local all = true
            for _, mods in availableMods do if not mods[uid] then all = false end end
            if all then new[uid] = true end
          end
          local same = true
          for uid in selectedSimMods do if new[uid] ~= gameInfo.GameMods[uid] then same = false end end
          for uid in gameInfo.GameMods do if not new[uid] then same = false end end
          if not same and id then
            turnedAway = id
          else
            gameInfo.GameMods = new
          end
        end }
        MessageHandlers = { SetAvailableMods = { Handle = function(data)
          availableMods[data.SenderID] = data.Mods
          HostUtils.UpdateMods(data.SenderID, data.Name)
        end } }
        function InitLobbyComm() lobbyComm = Comm(host) end
        -- The engine: what is given by kind, the players' links, and jobs that bring a map or mod.
        given, share, stops, jobs, disk = {}, {}, 0, {}, {}
        function ScfaLanShare_Give(kind, files)
          given[kind] = files
          share[kind] = { state = 'packing', port = 0, key = 'k', kib = {}, names = {}, refused = {} }
        end
        function ScfaLanShare_State(kind) return share[kind] end
        function ScfaLanShare_Stop() stops, share = stops + 1, {} end
        function Packed(kind, kib, refused, names)
          share[kind] = { state = 'ready', port = 53319, key = 'k', kib = kib, names = names or {},
            refused = refused or {} }
        end
        local function Peer(name) return { name = name, status = 'Established', lan = true, features = { LanFiles = true } } end
        peers = { ['1'] = Peer('Host'), ['20'] = Peer('Bo'), ['30'] = Peer('Cy') }
        function Comm(host)
          return {
            IsHost = function() return host end,
            GetPeer = function(self, id) return peers[id] end,
            GetPeers = function() return peers end,
            SendData = function(self, id, data) data.to, lastNr = id, data.nr or lastNr table.insert(sent, data) end,
            FetchFromPeer = function(self, id, asked)
              if noFetch then return nil, noFetch end
              asked.from, asked.state, asked.received, asked.total = id, 'working', 0, 0
              table.insert(jobs, asked)
              return table.getn(jobs)
            end,
            GameLaunched = function() launched = true end,
            PeerDisconnected = function(self, name, id) availableMods[id] = nil HostUtils.UpdateMods() end,
          }
        end
        function FafLibrary_InstallMap(args)
          table.insert(jobs, { from = 'FAF', name = args.name, state = 'working', received = 0, total = 0 })
          return table.getn(jobs)
        end
        function FafLibrary_Job(id)
          local job = jobs[id]
          if not job or job.forgotten then return nil end
          job.forgotten = job.state ~= 'working'
          return job
        end
        function FafLibrary_StopJob(id) jobs[id].stopping = true end
        function DiskGetFileInfo(file) return disk[string.lower(file)] or false end
        function ScfaLibrary_HasMap(folder)
          return disk['/maps/' .. string.lower(folder) .. '/' .. string.lower(folder) .. '_scenario.lua'] or false
        end
        function Last() return sent[table.getn(sent)] or {} end
        function Told() return said[table.getn(said)] end
        questions = 0
        lobbyImports['/lua/ui/uiutil.lua'] = { QuickDialog = function(parent, text, yes, onYes, no, onNo)
          question, questions = { text = text, Yes = onYes, No = onNo, Destroy = function(self) self.destroyed = true end },
            questions + 1
          return question
        end }
        lobbyImports['/lua/mods.lua'], lobbyImports['/lua/user/prefs.lua'] = Mods, Prefs
        -- Host() or Join(): a lobby with this player as the one or the other.
        function Host(mods)
          host, hostID = true, '10'
          selectedSimMods = {}
          for _, uid in mods do selectedSimMods[uid] = true end
          InitLobbyComm()
          UpdateGame()
          HostUtils.UpdateMods()
        end
        function Join()
          host, hostID, localPlayerName = false, '1', 'Me'
          InitLobbyComm()
          gameInfo.PlayerOptions[2] = { Ready = false }
          GUI.slots = { [2] = { ready = { SetCheck = function(self, on)
            gameInfo.PlayerOptions[2].Ready = on
            UpdateGame()
          end } } }
        end
        -- An answer of the host is to the last question, if it doesn't say another.
        function From(id, data)
          data.SenderID, data.Type = id, data.Type or 'ScfaLanFiles1'
          if data.give then data.nr = data.nr or lastNr end
          MessageHandlers[data.Type].Handle(data)
        end
        function Comes(id, uids)
          local mods = {}
          for _, uid in uids do mods[uid] = true end
          From(id, { Type = 'SetAvailableMods', Mods = mods, Name = names[id] })
        end
      )";
    }

    void LoadModules() override
    {
      LoadLauncherLang();
      Run(
        "lobbyImports['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang "
        "Theme = setmetatable({ Colors = {}, Upper = launcherLang.Upper }, { __index = function() return function() "
        "end end }) lobbyImports['/scfa/modules/lua/ui/launcher/theme.lua'] = Theme "
        "lobbyImports['/scfa/modules/lua/ui/launcher/widgets.lua'] = { ForgetScenario = function() end }"
      );
      const std::string launcher = SCFA_LAUNCHER_LUA_DIR;
      LoadModule("downloads", launcher + "/downloads.lua");
      Run("lobbyImports['/scfa/modules/lua/ui/launcher/downloads.lua'] = downloads");
      LoadModule("mapfetch", launcher + "/mapfetch.lua");
      Run("lobbyImports['/scfa/modules/lua/ui/launcher/mapfetch.lua'] = mapfetch");
      LoadModule("lobbymap", launcher + "/../lobby/lobbymap.lua");
      LoadModule("lanshare", launcher + "/../lobby/lanshare.lua");
      Run(
        "lobbyImports['/scfa/modules/lua/ui/lobby/lobbymap.lua'] = lobbymap "
        "lobbyImports['/scfa/modules/lua/ui/lobby/lanshare.lua'] = lanshare"
      );
    }
  };

  TEST_F(
    LuaLobbyLanFiles,
    AHostKeepsAPlayerWhoLacksASimModAndGivesIt
  )
  {
    Run("Host({ 'own' }) Comes('20', { 'other' })");
    EXPECT_TRUE(Bool("return turnedAway == nil and gameInfo.GameMods.own == true"));
    EXPECT_EQ(Str("return Told()"), "Bo gets the sim mods of this game from this computer.");
    // The game waits for them.
    Run("TryLaunch()");
    EXPECT_EQ(Num("return launches"), 0);
    EXPECT_EQ(Str("return Told()"), "The game waits for the sim mods of Bo.");
    // Nothing is given before somebody asks, and then only the mods of this game.
    EXPECT_TRUE(Bool("return next(given) == nil"));
    Run("From('20', { ask = 'mods' }) From('20', { ask = 'mods' })");
    EXPECT_EQ(Str("return given.mods.own"), "/mods/own/mod_info.lua");
    EXPECT_EQ(Num("return table.getn(sent)"), 0) << "not before it is packed";
    Run("Packed('mods', { own = 1024 }, {}, { own = 'Own as its file says' }) RunThreads()");
    EXPECT_TRUE(Bool(
      "local word = Last() return word.to == '20' and word.give == 'mods' and word.port == 53319 and word.key == 'k' "
      "and word.mods[1].uid == 'own' and word.mods[1].name == 'Own as its file says' and word.mods[1].kib == 1024 and "
      "not word.why"
    ));
    // They have it: the launch goes on.
    Run("Comes('20', { 'other', 'own' }) TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
    EXPECT_TRUE(Bool("return said[3] == 'Bo has the sim mods of this game now.' and turnedAway == nil"));
    // With the launch nothing is given any more.
    Run("stops = 0 lobbyComm:GameLaunched()");
    EXPECT_TRUE(Bool("return stops == 1 and launched"));
  }

  /**
   * FAF's lobby presses Launch again by itself with more to say: once a random map is chosen, that it is
   * (FAForever/fa#7524). A hook that kept that to itself would have it choose the next map, for ever.
   */
  TEST_F(
    LuaLobbyLanFiles,
    TheLaunchGetsAllThatFafsLobbyHandsOn
  )
  {
    Run("Host({}) TryLaunch(true, 'chosen')");
    EXPECT_TRUE(Bool("return launchedWith[1] == true and launchedWith[2] == 'chosen'"));
    Run("TryLaunch(nil, 'chosen')");
    EXPECT_TRUE(Bool("return launchedWith[1] == nil and launchedWith[2] == 'chosen'"));
    Run("TryLaunch(false)");
    EXPECT_TRUE(Bool("return launchedWith[1] == false and launchedWith[2] == nil"));
    EXPECT_EQ(Num("return launches"), 3);
  }

  TEST_F(
    LuaLobbyLanFiles,
    WhoDoesNotTakeTheModsGoesAsInFafsLobby
  )
  {
    Run("Host({ 'own' }) Comes('20', {}) From('20', { ask = 'no' })");
    EXPECT_EQ(Str("return turnedAway"), "20");
    // Again with the same answer: no second round.
    Run("turnedAway = nil Comes('20', {})");
    EXPECT_EQ(Str("return turnedAway"), "20");
    Run("lobbyComm:PeerDisconnected('Bo', '20') TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1) << "nobody waits any more";
    // One who left and comes back is asked anew.
    Run("turnedAway = nil Comes('20', {})");
    EXPECT_TRUE(Bool("return turnedAway == nil"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    AModTheHostTurnsOnLaterReachesWhoIsThere
  )
  {
    Run("Host({}) Comes('20', {}) Comes('30', { 'own' }) selectedSimMods = { own = true } HostUtils.UpdateMods()");
    EXPECT_TRUE(Bool("return gameInfo.GameMods.own == true and turnedAway == nil"));
    Run("TryLaunch()");
    EXPECT_EQ(Str("return Told()"), "The game waits for the sim mods of Bo.");
    // Off again: nobody waits for it; on again: the player still lacks it.
    Run("selectedSimMods = {} HostUtils.UpdateMods() TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
    Run("selectedSimMods = { own = true } HostUtils.UpdateMods() TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
    // A no leaves the mod off, and the player in the lobby.
    Run("From('20', { ask = 'no' })");
    EXPECT_TRUE(Bool("return turnedAway == nil and gameInfo.GameMods.own == nil"));
    Run("HostUtils.UpdateMods() TryLaunch()");
    EXPECT_EQ(Num("return launches"), 2);
  }

  TEST_F(
    LuaLobbyLanFiles,
    TheLaunchWaitsForNoModThatIsOff
  )
  {
    // Two lack it; one says no, so it is off, and the other isn't asked again. FAF's list of the host's choice still
    // has it.
    Run(
      "Host({}) Comes('20', {}) Comes('30', {}) selectedSimMods = { own = true } HostUtils.UpdateMods() "
      "From('20', { ask = 'no' }) Comes('30', {}) TryLaunch()"
    );
    EXPECT_TRUE(Bool("return gameInfo.GameMods.own == nil and selectedSimMods.own and turnedAway == nil"));
    EXPECT_EQ(Num("return launches"), 1);
    // The one who said no leaves: it is on for the other, who gets it now.
    Run("lobbyComm:PeerDisconnected('Bo', '20') TryLaunch()");
    EXPECT_TRUE(Bool("return gameInfo.GameMods.own == true and launches == 1"));
    EXPECT_EQ(Str("return Told()"), "The game waits for the sim mods of Cy.");
  }

  TEST_F(
    LuaLobbyLanFiles,
    TheHostCanTurnOnAModThatAPlayerLacks
  )
  {
    // Our screen's list of mods, and FAF's manager through its hook.
    Run(
      "Host({}) Comes('20', {}) Comes('30', { 'own' }) "
      "lobbyImports['/lua/ui/lobby/lobby.lua'] = { ScfaLobbyApi = ScfaLobbyApi } "
      "function CreateDialog(parent, isHost, available) shown = available end"
    );
    std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/ui/lobby/ModsManager.lua", std::ios::binary);
    ASSERT_TRUE(in.good());
    Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    Run(R"(
      function CanTurnOn(uid)
        CreateDialog(nil, true, availableMods)
        local all = true
        for _, mods in shown do all = all and mods[uid] and true or false end
        assert(all == ScfaLobbyApi.EveryoneHasMod(uid))
        return all
      end
    )");
    EXPECT_TRUE(Bool("return CanTurnOn('own')"));
    EXPECT_TRUE(Bool("return availableMods['20'].own == nil")) << "nothing is lent before the host turns it on";
    // Not with one who can't get it, nor after a no.
    EXPECT_FALSE(Bool("peers['20'].features = nil return CanTurnOn('own')"));
    Run(
      "peers['20'].features = { LanFiles = true } selectedSimMods = { own = true } HostUtils.UpdateMods() "
      "From('20', { ask = 'no' })"
    );
    EXPECT_FALSE(Bool("return CanTurnOn('own')"));
    EXPECT_TRUE(Bool("return CanTurnOn('more')")) << "another one they may take";
    // The main menu has no lobby to ask.
    Run("lobbyImports['/lua/ui/lobby/lobby.lua'] = nil none = {} CreateDialog(nil, true, none)");
    EXPECT_TRUE(Bool("return shown == none"));
    EXPECT_TRUE(Bool("CreateDialog(nil, true, CanTurnOn) return shown == CanTurnOn"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    AModThatCameAnotherWayAfterANoTurnsNobodyAway
  )
  {
    Run("Host({}) Comes('20', {}) selectedSimMods = { own = true } HostUtils.UpdateMods() From('20', { ask = 'no' })");
    EXPECT_TRUE(Bool("return gameInfo.GameMods.own == nil"));
    // Another mod is still offered, and its coming leaves the first one off.
    Run("selectedSimMods = { own = true, more = true } HostUtils.UpdateMods()");
    EXPECT_TRUE(Bool("return gameInfo.GameMods.more == true and gameInfo.GameMods.own == nil"));
    Run("Comes('20', { 'more' })");
    EXPECT_TRUE(Bool("return turnedAway == nil and gameInfo.GameMods.more and gameInfo.GameMods.own == nil"));
    // They have the first one as well now: FAF's lobby would turn them away, as their mods aren't the game's.
    Run("Comes('20', { 'more', 'own' })");
    EXPECT_TRUE(Bool("return turnedAway == nil and gameInfo.GameMods.more and gameInfo.GameMods.own == true"));
    Run("TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
  }

  TEST_F(
    LuaLobbyLanFiles,
    AnotherEngineThatLacksAModKeepsItOffAndHoldsNothingUp
  )
  {
    Run(
      "Host({}) peers['20'].features = nil Comes('20', {}) Comes('30', {}) selectedSimMods = { own = true } "
      "HostUtils.UpdateMods() Comes('30', {}) TryLaunch()"
    );
    EXPECT_TRUE(Bool("return gameInfo.GameMods.own == nil and launches == 1"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    WhoDoesNotSeeTheHostOnTheirNetworkSaysNo
  )
  {
    // The host may see them on its own, and wait.
    Run(
      "Join() peers['1'].lan = nil gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' "
      "disk['/maps/s/s_scenario.lua'] = true gameInfo.GameMods = { a = true } UpdateGame() UpdateGame()"
    );
    EXPECT_TRUE(Bool("return table.getn(sent) == 1 and Last().ask == 'no' and Last().to == '1'"));
    // A host with another engine doesn't know the word.
    Run("sent, peers['1'].features, gameInfo.GameMods = {}, nil, { b = true } UpdateGame()");
    EXPECT_EQ(Num("return table.getn(sent)"), 0);
  }

  TEST_F(
    LuaLobbyLanFiles,
    MapsOfOneHostHaveALimit
  )
  {
    Run(R"(
      Join()
      function Map(name, kib)
        local file = '/maps/' .. name .. '/' .. name .. '_scenario.lua'
        gameInfo.GameOptions.ScenarioFile = file
        UpdateGame()
        RunThreads()
        From('1', { give = 'map', file = file, port = 53319, key = 'k', kib = kib })
        RunThreads()
        local job = jobs[table.getn(jobs)]
        disk[file], job.state = true, 'done'
        RunThreads()
        return job.from
      end
      from = Map('a', 400000) .. ' ' .. Map('b', 400000) .. ' ' .. Map('c', 400000) .. ' ' .. Map('d', 200000)
    )");
    EXPECT_EQ(Str("return from"), "1 1 FAF 1");
    // Many small ones: each counts for some. Another lobby begins anew.
    Run("Join() small = 0 for i = 1, 120 do if Map('m' .. i, 1) == '1' then small = small + 1 end end");
    EXPECT_EQ(Num("return small"), 102);
    // A size that is none is no answer.
    Run("Join() none = '' for i, kib in { 0, -1, 0.4, 'x' } do none = none .. Map('n' .. i, kib) .. ' ' end");
    EXPECT_EQ(Str("return none"), "FAF FAF FAF FAF ");
  }

  TEST_F(
    LuaLobbyLanFiles,
    AModWithoutASizeIsNotAskedAbout
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true } UpdateGame()"
    );
    for (const char* const kib : {"0", "-1", "0.4", "nil", "'5'"}) {
      Run(
        "question = nil From('1', { give = 'mods', port = 1, key = 'k', mods = { { uid = 'a', name = 'A', kib = " +
        std::string(kib) + " } } }) RunThreads()"
      );
      EXPECT_NE(Str("return question.text").find("didn't come"), std::string::npos) << kib;
      Run("question.Yes()");
    }
    EXPECT_EQ(Num("return table.getn(jobs)"), 0);
    // The host's own words for it are cut to a line's length.
    Run(
      "question = nil From('1', { give = 'mods', port = 1, key = 'k', mods = { { uid = 'a', name = 'A', "
      "why = string.rep('No save: ', 20000) } } }) RunThreads()"
    );
    EXPECT_NE(Str("return question.text").find("didn't come"), std::string::npos);
    EXPECT_LT(Num("return string.len(question.text)"), 400);
  }

  TEST_F(
    LuaLobbyLanFiles,
    AFloodOfQuestionsIsAnsweredOnce
  )
  {
    Run(
      "Host({ 'own' }) Comes('20', {}) threads = ThreadCount() "
      "for i = 1, 500 do From('20', { ask = 'mods' }) end"
    );
    EXPECT_LE(Num("return ThreadCount() - threads"), 2) << "the answer, and the look at whether the lobby is open";
    Run("Packed('mods', { own = 1 }) RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 1);
    Run("From('20', { ask = 'mods' }) RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 2) << "a later one has its answer too";
  }

  TEST_F(
    LuaLobbyLanFiles,
    NobodyWhoIsNotInTheGameHoldsItUp
  )
  {
    // In without a seat: the host would have nobody to turn away.
    Run("Host({ 'own' }) names['20'] = nil Comes('20', {}) TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
    Run("names['20'] = 'Bo' TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1);
    // Nor somebody of the host's lobby before.
    Run("availableMods = {} Host({ 'own' }) TryLaunch()");
    EXPECT_EQ(Num("return launches"), 2);
  }

  TEST_F(
    LuaLobbyLanFiles,
    TheHostHearsWhatCameAlsoWhenItChangedItsMind
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true, b = true } UpdateGame() "
      "function Word() From('1', { give = 'mods', port = 53320, key = 'k', mods = { { uid = 'a', name = 'A', kib = 9 "
      "}, "
      "{ uid = 'b', name = 'B', kib = 9 } } }) RunThreads() end Word() question.Yes() "
      "installed.a = { uid = 'a', location = '/mods/a' } jobs[1].state = 'done' RunThreads()"
    );
    // b is off now, and nothing is missing any more: without a word the host would wait for a.
    Run("sent, gameInfo.GameMods = {}, { a = true } UpdateGame() UpdateGame()");
    EXPECT_TRUE(Bool("return table.getn(sent) == 1 and Last().Type == 'SetAvailableMods' and Last().Mods.a"));
    // Its download ends meanwhile all the same; on again, the mod is here.
    Run(
      "installed.b = { uid = 'b', location = '/mods/b' } jobs[2].state = 'done' RunThreads() "
      "sent, gameInfo.GameMods = {}, { a = true, b = true } UpdateGame()"
    );
    EXPECT_TRUE(Bool("return table.getn(sent) == 1 and Last().Mods.b and ScfaLobbyApi.MapFetch() == nil"));
    // A no says first what is here.
    Run(
      "gameInfo.GameMods = { a = true, c = true } UpdateGame() From('1', { give = 'mods', port = 1, key = 'k', "
      "mods = { { uid = 'c', name = 'C', kib = 9 } } }) RunThreads() sent = {} question.No()"
    );
    EXPECT_TRUE(Bool("return sent[1].Type == 'SetAvailableMods' and sent[2].ask == 'no'"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    APlayerWithTheOptionOffTellsTheHostSo
  )
  {
    Run(
      "Join() lobbyPrefs.scfa_lan_files = false gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' "
      "disk['/maps/s/s_scenario.lua'] = true gameInfo.GameMods = { a = true } UpdateGame() UpdateGame()"
    );
    EXPECT_TRUE(Bool("return table.getn(sent) == 1 and Last().ask == 'no' and Last().to == '1'"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    AQuestionStaysShortWhateverTheHostWrites
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "list = {} for i = 1, 50 do gameInfo.GameMods['m' .. i] = true "
      "table.insert(list, { uid = 'm' .. i, name = string.rep('x\\n', 500), kib = 9 }) end UpdateGame() "
      "From('1', { give = 'mods', port = 1, key = 'k', mods = list }) RunThreads()"
    );
    EXPECT_LT(Num("return string.len(question.text)"), 700);
    EXPECT_NE(Str("return question.text").find("44 more"), std::string::npos);
    EXPECT_TRUE(Bool("return string.find(question.text, '\\n') == nil"));
    Run("question.Yes()");
    EXPECT_EQ(Num("return jobs[1].kib"), 9) << "no more than was agreed to";
  }

  TEST_F(
    LuaLobbyLanFiles,
    TheQuestionNamesTheLargestAndTheSizeOfTheOthers
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "list = {} for i = 1, 8 do gameInfo.GameMods['m' .. i] = true "
      "table.insert(list, { uid = 'm' .. i, name = 'M' .. i, kib = i * 1024 }) end UpdateGame() "
      "From('1', { give = 'mods', port = 1, key = 'k', mods = list }) RunThreads()"
    );
    EXPECT_NE(
      Str("return question.text")
        .find("M8 (8.0 MB), M7 (7.0 MB), M6 (6.0 MB), M5 (5.0 MB), M4 (4.0 MB), M3 (3.0 MB), 2 more (3.0 MB)."),
      std::string::npos
    ) << Str("return question.text");
  }

  TEST_F(
    LuaLobbyLanFiles,
    AnAnswerToAnEarlierQuestionIsNone
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true, b = true } UpdateGame() first = Last().nr "
      "gameInfo.GameMods = { a = true } UpdateGame() "
      "function Word(nr, key) From('1', { give = 'mods', nr = nr, port = 1, key = key, mods = { { uid = 'a', name = "
      "'A', kib = 9 } } }) RunThreads() end Word(first, 'old')"
    );
    EXPECT_TRUE(Bool("return question == nil and Last().nr ~= first"));
    Run("Word(Last().nr, 'new') question.Yes()");
    EXPECT_EQ(Str("return jobs[1].key"), "new");
    // The host answers a repeated question once, with the number of the last.
    Run(
      "Host({ 'own' }) Comes('20', {}) From('20', { ask = 'mods', nr = 4 }) From('20', { ask = 'mods', nr = 5 }) "
      "Packed('mods', { own = 1 }) sent = {} RunThreads()"
    );
    EXPECT_TRUE(Bool("return table.getn(sent) == 1 and Last().nr == 5"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    FafsModsTakeAGameWhoseModsAreNotAllHere
  )
  {
    // FAF's SetSelectedMods stops at a mod it doesn't know, and with it the lobby's first look at the game.
    Run(
      "function AllMods() return { own = { uid = 'own' } } end "
      "function SetSelectedMods(uids) if uids then for uid in uids do assert(AllMods()[uid]) end end chosen = uids end "
      "function GetCampaignMods() end"
    );
    std::ifstream in(std::string(SCFA_HOOK_LUA_DIR) + "/mods.lua", std::ios::binary);
    ASSERT_TRUE(in.good());
    Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    Run("SetSelectedMods({ own = true, a = true })");
    EXPECT_TRUE(Bool("return chosen.own == true and chosen.a == nil"));
    Run("SetSelectedMods(nil)");
    EXPECT_TRUE(Bool("return chosen == nil"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    ElsewhereFafsLobbyDecidesAsEver
  )
  {
    const auto turnedAway = [this](const std::string& change) {
      Run(
        "turnedAway, peers['20'].lan, peers['20'].features = nil, true, { LanFiles = true } availableMods = {} "
        "lobbyPrefs, GpgNetActive, ServerLobbySession = {}, nil, nil Host({ 'own' }) lobbyComm:PeerDisconnected('Bo', "
        "'20')"
      );
      Run(change);
      Run("Comes('20', {}) From('20', { ask = 'mods' }) From('20', { ask = 'map' }) RunThreads()");
      return Str("return turnedAway or ''");
    };
    EXPECT_EQ(turnedAway(""), "");
    Run("ScfaLanShare_Stop() given, sent = {}, {}");
    EXPECT_EQ(turnedAway("lobbyPrefs.scfa_lan_files = false"), "20") << "the option is off";
    EXPECT_EQ(turnedAway("peers['20'].features = nil"), "20") << "another engine";
    EXPECT_EQ(turnedAway("peers['20'].lan = nil"), "20") << "not on this network";
    EXPECT_EQ(turnedAway("function GpgNetActive() return true end"), "20") << "a FAF game";
    EXPECT_TRUE(Bool("return next(given) == nil")) << "and nothing is given there";
    // Who asks all the same hears so at once: they wait for a word.
    EXPECT_TRUE(Bool(
      "for _, word in sent do if word.to ~= '20' or not word.why or word.port then return false end end "
      "return table.getn(sent) == 8 and sent[1].give == 'mods' and sent[2].give == 'map'"
    ));
  }

  TEST_F(
    LuaLobbyLanFiles,
    TheHostGivesTheMapOfItsLobbyAndNoOther
  )
  {
    Run(
      "Host({}) gameInfo.GameOptions.ScenarioFile = '/maps/seton/seton_scenario.lua' "
      "From('20', { ask = 'map', file = '/maps/secret/secret_scenario.lua' })"
    );
    EXPECT_EQ(Str("return given.map.map"), "/maps/seton/seton_scenario.lua");
    Run("Packed('map', { map = 5 }) RunThreads()");
    EXPECT_TRUE(
      Bool("return Last().give == 'map' and Last().file == '/maps/seton/seton_scenario.lua' and not Last().why")
    );
    // One that can't be given says why, and isn't packed again for each question.
    Run(
      "gameInfo.GameOptions.ScenarioFile = '/maps/b/b_scenario.lua' From('20', { ask = 'map' }) "
      "Packed('map', {}, { map = 'it is in an archive' }) share.map.state = 'stopped' RunThreads()"
    );
    EXPECT_EQ(Str("return Last().why"), "it is in an archive");
    Run(
      "share.map.mark = true From('20', { ask = 'map' }) RunThreads() marked = share.map.mark time = 60 "
      "From('20', { ask = 'map' })"
    );
    EXPECT_TRUE(Bool("return marked and not share.map.mark")) << "once in a while it is tried again";
    // The lobby closes: nothing is given any more.
    Run("stops, lobbyComm = 0, false RunThreads() RunThreads()");
    EXPECT_EQ(Num("return stops"), 1);
  }

  TEST_F(
    LuaLobbyLanFiles,
    AMissingMapComesFromTheHost
  )
  {
    Run("A = '/maps/seton/seton_scenario.lua' Join() gameInfo.GameOptions.ScenarioFile = A UpdateGame() RunThreads()");
    EXPECT_TRUE(Bool("return Last().to == '1' and Last().ask == 'map' and table.getn(jobs) == 0"));
    // Another player's word is none, nor is one about another map.
    Run(
      "From('20', { give = 'map', file = A, port = 1, key = 'evil' }) "
      "From('1', { give = 'map', file = '/maps/b/b_scenario.lua', port = 1, key = 'k' }) RunThreads()"
    );
    EXPECT_EQ(Num("return table.getn(jobs)"), 0);
    Run("From('1', { give = 'map', file = A, port = 53319, key = 'k', kib = 7 }) RunThreads()");
    EXPECT_TRUE(Bool(
      "local job = jobs[1] return job.from == '1' and job.kind == 'map' and job.name == 'seton' and "
      "job.port == 53319 and job.key == 'k' and job.kib == 7"
    ));
    Run("jobs[1].received, jobs[1].total = 30, 100 RunThreads()");
    EXPECT_EQ(Str("return (ScfaLobbyApi.MapFetch())"), "Getting the map seton from the host... 30 %");
    Run("disk[A], jobs[1].state = true, 'done' RunThreads()");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.MapFetch() == nil and table.getn(jobs) == 1"));
    EXPECT_EQ(Str("return Told()"), "The map seton is here.");
  }

  TEST_F(
    LuaLobbyLanFiles,
    AMapTheHostCanNotGiveComesFromFaf
  )
  {
    Run(
      "A = '/maps/seton/seton_scenario.lua' Join() gameInfo.GameOptions.ScenarioFile = A UpdateGame() RunThreads() "
      "From('1', { give = 'map', file = A, why = 'too large' }) RunThreads()"
    );
    EXPECT_TRUE(Bool("return jobs[1].from == 'FAF' and jobs[1].name == 'seton'"));
    // Neither is a host that doesn't answer waited for, nor one asked that has another engine.
    Run(
      "B = '/maps/theta/theta_scenario.lua' gameInfo.GameOptions.ScenarioFile = B UpdateGame() "
      "jobs[1].state = 'failed' RunThreads() RunThreads() RunThreads() asked = Last().ask time = 1000 RunThreads()"
    );
    EXPECT_TRUE(Bool("return asked == 'map' and jobs[2].from == 'FAF' and jobs[2].name == 'theta'"));
    Run(
      "sent, peers['1'].features = {}, nil jobs[2].state = 'failed' "
      "gameInfo.GameOptions.ScenarioFile = '/maps/c/c_scenario.lua' UpdateGame() RunThreads() RunThreads() RunThreads()"
    );
    EXPECT_TRUE(Bool("return table.getn(sent) == 0 and jobs[3].from == 'FAF'"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    SimModsComeAfterAYesOneAfterTheOther
  )
  {
    Run(
      "Join() gameInfo.GameMods = { a = true, b = true, own = true } gameInfo.GameOptions.ScenarioFile = "
      "'/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.PlayerOptions[2].Ready = true UpdateGame()"
    );
    EXPECT_EQ(Str("return Last().ask"), "mods");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.ReadyHeld() and not gameInfo.PlayerOptions[2].Ready"));
    Run(
      "From('1', { give = 'mods', port = 53320, key = 'k', mods = { { uid = 'a', name = 'Big', kib = 2048 }, "
      "{ uid = 'b', name = 'Small', kib = 1 } } }) RunThreads()"
    );
    EXPECT_EQ(Num("return questions"), 1);
    EXPECT_NE(Str("return question.text").find("Big (2.0 MB), Small (0.1 MB)"), std::string::npos);
    EXPECT_EQ(Num("return table.getn(jobs)"), 0) << "a mod is code: never without a yes";
    Run("question.Yes()");
    EXPECT_TRUE(
      Bool("return jobs[1].kind == 'mod' and jobs[1].name == 'a' and jobs[1].file == 'a' and jobs[1].from == '1'")
    );
    Run("installed.a = { uid = 'a', location = '/mods/a' } jobs[1].state = 'done' RunThreads()");
    EXPECT_EQ(Str("return jobs[2].name"), "b");
    EXPECT_FALSE(Bool("return gameInfo.PlayerOptions[2].Ready"));
    Run("installed.b = { uid = 'b', location = '/mods/b' } jobs[2].state = 'done' RunThreads()");
    // The host hears of it, the mods are on, and the held Ready is given.
    EXPECT_TRUE(
      Bool("return Last().Type == 'SetAvailableMods' and Last().to == '1' and Last().Mods.a and Last().Mods.b")
    );
    EXPECT_TRUE(Bool("return took == gameInfo.GameMods and gameInfo.PlayerOptions[2].Ready"));
    EXPECT_TRUE(Bool("return ScfaLobbyApi.MapFetch() == nil"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    AnotherTryGetsOnlyWhatIsStillMissing
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true, b = true } UpdateGame() "
      "function Word() From('1', { give = 'mods', port = 53320, key = 'k', mods = { { uid = 'a', name = 'A', kib = 9 "
      "}, "
      "{ uid = 'b', name = 'B', kib = 9 } } }) RunThreads() end Word() question.Yes() "
      "installed.a = { uid = 'a', location = '/mods/a' } jobs[1].state = 'done' RunThreads() "
      "jobs[2].state, jobs[2].message = 'failed', 'gone' RunThreads() UpdateGame() question.Yes() Word()"
    );
    EXPECT_NE(Str("return question.text").find("lack: B (0.1 MB)."), std::string::npos) << Str("return question.text");
    Run("question.Yes()");
    EXPECT_TRUE(Bool("return table.getn(jobs) == 3 and jobs[3].name == 'b'"));
    // One that came another way meanwhile is enough too.
    Run(
      "jobs[3].state, jobs[3].message = 'failed', 'gone' RunThreads() installed.b = { uid = 'b', location = '/mods/b' "
      "} "
      "ScfaLobbyApi.FetchMapAgain()"
    );
    EXPECT_TRUE(Bool("return Last().Type == 'SetAvailableMods' and ScfaLobbyApi.MapFetch() == nil"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    ANoOrAFailureIsTheHostsToKnowOnlyWhenThePlayerSaysSo
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true } UpdateGame() "
      "function Word() From('1', { give = 'mods', port = 53320, key = 'k', mods = { { uid = 'a', name = 'A', kib = 9 "
      "} } "
      "}) RunThreads() end Word() question.Yes() jobs[1].state, jobs[1].message = 'failed', 'another version is here' "
      "RunThreads()"
    );
    EXPECT_EQ(
      Str("return (ScfaLobbyApi.MapFetch())"), "The sim mods of this game didn't come: A: another version is here"
    );
    EXPECT_FALSE(Bool("local _, coming = ScfaLobbyApi.MapFetch() return coming"));
    EXPECT_NE(Str("return Last().ask"), "no");
    // Another try asks again, from the dialog or the room's button.
    Run("sent = {} question.Yes()");
    EXPECT_EQ(Str("return Last().ask"), "mods");
    Run("Word() question.No()");
    EXPECT_EQ(Str("return Last().ask"), "no");
    // The host goes on without the mod: nothing is missing, the question goes, and its yes does nothing any more.
    Run("old, count = question, table.getn(jobs) gameInfo.GameMods = {} UpdateGame() old.Yes()");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.MapFetch() == nil and table.getn(jobs) == count and old.destroyed == true"));
  }

  TEST_F(
    LuaLobbyLanFiles,
    AHostsWordOfTheWrongKindIsNone
  )
  {
    Run(
      "Join() gameInfo.GameOptions.ScenarioFile = '/maps/s/s_scenario.lua' disk['/maps/s/s_scenario.lua'] = true "
      "gameInfo.GameMods = { a = true } UpdateGame()"
    );
    for (const char* const word :
         {"mods = 5",
          "mods = { 5 }",
          "mods = { { uid = {}, name = 5 } }",
          "mods = { { uid = 'a', name = {}, kib = 'x' } }",
          "why = {}",
          "mods = { { uid = 'a', name = 'A', kib = 9, why = 'gone' } }"}) {
      Run("question = nil From('1', { give = 'mods', port = 'x', key = {}, " + std::string(word) + " }) RunThreads()");
      EXPECT_NE(Str("return question.text").find("didn't come"), std::string::npos) << word;
      Run("question.Yes()");
    }
    // With a port and a key that are none nothing is fetched, also after a yes.
    Run(
      "From('1', { give = 'mods', port = 'x', key = {}, mods = { { uid = 'a', name = 'A', kib = 9 } } }) RunThreads() "
      "question.Yes()"
    );
    EXPECT_EQ(Num("return table.getn(jobs)"), 0);
    EXPECT_NE(Str("return question.text").find("can't be read"), std::string::npos);
  }
} // namespace
