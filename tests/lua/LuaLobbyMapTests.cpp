// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A map the player in an open lobby lacks (data/scfa/modules/lua/ui/lobby/lobbymap.lua, launcher/mapfetch.lua and the
// lobby hook): it is fetched from FAF by itself, one at a time, a newer choice of the host stops it, one FAF doesn't
// have is said once, and a lobby that is gone meanwhile hears nothing. A player's Ready is held meanwhile. The room
// screen (room/roomview.lua) shows how far it is.

#include <string>
#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyMap : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      LoadLauncherLang();
      Run(
        "lobbyImports['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang "
        "Theme = setmetatable({ Colors = {}, Upper = launcherLang.Upper }, { __index = function() return function() "
        "end end }) lobbyImports['/scfa/modules/lua/ui/launcher/theme.lua'] = Theme"
      );
      const std::string launcher = SCFA_LAUNCHER_LUA_DIR;
      LoadModule("downloads", launcher + "/downloads.lua");
      Run(
        "lobbyImports['/scfa/modules/lua/ui/launcher/downloads.lua'] = downloads "
        "lobbyImports['/scfa/modules/lua/ui/launcher/widgets.lua'] = { ForgetScenario = function() end }"
      );
      LoadModule("mapfetch", launcher + "/mapfetch.lua");
      Run("lobbyImports['/scfa/modules/lua/ui/launcher/mapfetch.lua'] = mapfetch");
      LoadModule("lobbymap", launcher + "/../lobby/lobbymap.lua");
      Run(R"(
        lobbyImports['/scfa/modules/lua/ui/lobby/lobbymap.lua'] = lobbymap
        A, B = '/maps/seton.v0003/seton_scenario.lua', '/maps/Theta.v0001/Theta_scenario.lua'
        -- What stands on this computer, and FAF's downloads: jobs[n] = { name, state... }, answered once when over.
        disk, jobs = {}, {}
        function DiskGetFileInfo(file) return disk[string.lower(file)] or false end
        function ScfaLibrary_HasMap(folder)
          for file in disk do
            if string.find(file, '/maps/' .. string.lower(folder) .. '/', 1, true) then return true end
          end
          return false
        end
        local function Job(kind, name)
          table.insert(jobs, { kind = kind, name = name, state = 'working', received = 0, total = 0 })
          return table.getn(jobs)
        end
        function FafLibrary_InstallMap(args)
          assert(args.forGame and not args.url)
          return Job('vault', args.name)
        end
        function FafLibrary_GenerateMap(args) return Job('made', args.name) end
        function FafLibrary_Job(id)
          local job = jobs[id]
          if not job or job.forgotten then return nil end
          job.forgotten = job.state ~= 'working'
          return job
        end
        -- As the engine: it ends soon after, and FafLibrary_Job says so once.
        function FafLibrary_StopJob(id) if jobs[id].state == 'working' then jobs[id].stopping = true end end
        function EndStopped()
          for _, job in jobs do
            if job.stopping then job.state, job.message, job.stopping = 'failed', 'stopped', nil end
          end
        end
        function Under(state)
          local count = 0
          for _, job in jobs do if job.state == state then count = count + 1 end end
          return count
        end
        function Arrive(id, file) jobs[id].state = 'done' disk[string.lower(file)] = true end
        said, updates, options = {}, 0, {}
        function AddChatText(text) table.insert(said, text) end
        function FindSlotForID(id) return id == '10' and slot or nil end
        function SetPlayerOption(slot, key, value, ignoreRefresh)
          table.insert(options, slot .. ' ' .. key .. '=' .. tostring(value))
          assert(ignoreRefresh)
        end
        -- The player's seat: FAF's check box sends Ready and refreshes the lobby.
        slot, readies = 2, ''
        gameInfo.PlayerOptions[2] = { Ready = false }
        GUI.slots = { [2] = { ready = { SetCheck = function(self, on)
          readies = readies .. (on and 'yes ' or 'no ')
          gameInfo.PlayerOptions[slot].Ready = on
          UpdateGame()
        end } } }
        function Lobby(host) return { IsHost = function() return host end } end
        lobbyComm = Lobby(false)
        GUI.MapNameLabel = { SetText = function(self, text) self.text = text end }
        function Label() return GUI.MapNameLabel.text or '' end
        function SetMap(file) gameInfo.GameOptions.ScenarioFile = file UpdateGame() end
        function Names()
          local names = {}
          for _, job in jobs do table.insert(names, job.name) end
          return table.concat(names, ' ')
        end
      )");
    }

    const char* BeforeHook() const override
    {
      // FAF's handlers, which send Ready = false themselves (SetPlayerNotReady by the check box as well).
      return R"(
        function UpdateGame() updates = (updates or 0) + 1 end
        local function NotReady() gameInfo.PlayerOptions[slot].Ready = false UpdateGame() end
        MessageHandlers = { SetAllPlayerNotReady = { Handle = NotReady }, SetPlayerNotReady = { Handle = NotReady } }
      )";
    }
  };

  TEST_F(
    LuaLobbyMap,
    AMissingMapIsFetchedAndTheLobbyGoesOnWithIt
  )
  {
    Run("SetMap(A) SetMap(A)");
    EXPECT_EQ(Num("return table.getn(jobs)"), 0) << "not before the host has stayed on it";
    EXPECT_EQ(Str("return Label()"), "Getting the map seton.v0003") << "the map before isn't this game's any more";
    Run("RunThreads() SetMap(A)");
    EXPECT_EQ(Str("return Names()"), "seton.v0003");
    EXPECT_EQ(Num("return table.getn(said)"), 1);
    Run("jobs[1].received, jobs[1].total = 30, 100 RunThreads()");
    EXPECT_EQ(Str("return (ScfaLobbyApi.MapFetch())"), "Downloading the map seton.v0003... 30 %");
    EXPECT_TRUE(Bool("local _, coming = ScfaLobbyApi.MapFetch() return coming"));
    EXPECT_EQ(Str("return Label()"), "Downloading the map seton.v0003... 30 %") << "FAF's own screen";
    Run("jobs[1].waiting, jobs[1].retryIn = 'no route', 4 RunThreads()");
    EXPECT_EQ(
      Str("return Label()"),
      "Downloading the map seton.v0003... 30 % No connection (no route): trying again in 4 s; what came is kept."
    );
    Run("updates = 0 Arrive(1, A) RunThreads()");
    EXPECT_EQ(Num("return updates"), 1) << "FAF's lobby reads the map again";
    EXPECT_EQ(Str("return table.concat(options, ',')"), "2 BadMap=false");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.MapFetch() == nil and ThreadCount() == 0"));
    EXPECT_EQ(Str("return said[2]"), "The map seton.v0003 is here.");
    // Nothing more for the same map.
    Run("SetMap(A) RunThreads()");
    EXPECT_EQ(Num("return table.getn(jobs)"), 1);
  }

  TEST_F(
    LuaLobbyMap,
    APlayerWhoWasReadyIsAgainOnceTheMapIsHere
  )
  {
    Run("gameInfo.PlayerOptions[2].Ready = true SetMap(A)");
    EXPECT_EQ(Str("return readies"), "no ") << "at once: the host could launch";
    EXPECT_EQ(Str("return said[1]"), "You will be ready once the map is here.");
    Run("RunThreads() readies = '' Arrive(1, A) RunThreads()");
    EXPECT_EQ(Str("return readies"), "yes ");
    EXPECT_FALSE(Bool("return ScfaLobbyApi.ReadyHeld()"));
    // Also when the host goes on to a map that is here, before the other has come or after it didn't.
    Run("SetMap(B) SetMap(A)");
    EXPECT_EQ(Str("return readies"), "yes no yes ");
    Run(
      "readies = '' SetMap(B) RunThreads() jobs[2].state, jobs[2].message = 'failed', 'no route' RunThreads() "
      "SetMap(B)"
    );
    EXPECT_EQ(Str("return readies"), "no ");
    Run("SetMap(A)");
    EXPECT_EQ(Str("return readies"), "no yes ");
    // A click of the player's own counts from then on: ready without the map, as FAF's lobby lets them, then not.
    Run(
      "SetMap(B) RunThreads() jobs[3].state, jobs[3].message = 'failed', 'no route' RunThreads() "
      "GUI.slots[2].ready:SetCheck(true) GUI.slots[2].ready:SetCheck(false) readies = '' SetMap(A)"
    );
    EXPECT_EQ(Str("return readies"), "");
    // Who wasn't ready isn't afterwards.
    Run("SetMap(B) RunThreads() Arrive(4, B) RunThreads()");
    EXPECT_EQ(Str("return readies"), "");
  }

  TEST_F(
    LuaLobbyMap,
    ReadyCanBeTakenBackAndGivenWhileTheMapComes
  )
  {
    // Our screen's button: nobody else hears of it.
    Run("gameInfo.PlayerOptions[2].Ready = true SetMap(A) RunThreads() readies = '' ScfaLobbyApi.ToggleReady()");
    EXPECT_FALSE(Bool("return ScfaLobbyApi.ReadyHeld()"));
    EXPECT_EQ(Str("return said[3]"), "You won't be ready once the map is here.");
    Run("ScfaLobbyApi.ToggleReady()");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.ReadyHeld()"));
    EXPECT_EQ(Str("return readies"), "");
    // FAF's own box, which stays off: a click takes the held Ready back, the next one gives it.
    Run("GUI.slots[2].ready:SetCheck(true)");
    EXPECT_FALSE(Bool("return ScfaLobbyApi.ReadyHeld() or gameInfo.PlayerOptions[2].Ready"));
    Run("Arrive(1, A) RunThreads()");
    EXPECT_FALSE(Bool("return gameInfo.PlayerOptions[2].Ready")) << "taken back";
    Run("SetMap(B) RunThreads() GUI.slots[2].ready:SetCheck(true)");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.ReadyHeld() and not gameInfo.PlayerOptions[2].Ready"));
    // After the map didn't come it is still held, and the button still takes it back.
    Run("jobs[2].state, jobs[2].message = 'failed', 'no route' RunThreads() ScfaLobbyApi.ToggleReady() SetMap(A)");
    EXPECT_FALSE(Bool("return gameInfo.PlayerOptions[2].Ready"));
    // With the map here the button is FAF's box, as ever.
    Run("ScfaLobbyApi.ToggleReady()");
    EXPECT_TRUE(Bool("return gameInfo.PlayerOptions[2].Ready"));
  }

  TEST_F(
    LuaLobbyMap,
    AHeldReadyEndsWithWhatEndsAReady
  )
  {
    const auto readyAfter = [this](const char* meanwhile) {
      Run("disk, jobs = {}, {} slot = 2 gameInfo.PlayerOptions = { [2] = { Ready = true } } lobbyComm = Lobby(false)");
      Run("SetMap(A) RunThreads() RunThreads()");
      EXPECT_TRUE(Bool("return ScfaLobbyApi.ReadyHeld()"));
      Run(meanwhile);
      Run("Arrive(table.getn(jobs), A) RunThreads() UpdateGame()");
      return Bool("return gameInfo.PlayerOptions[slot].Ready");
    };
    EXPECT_TRUE(readyAfter(""));
    // The host takes everyone's Ready back (FAF's default options), or this player's.
    EXPECT_FALSE(readyAfter("MessageHandlers.SetAllPlayerNotReady.Handle({})"));
    EXPECT_FALSE(readyAfter("MessageHandlers.SetPlayerNotReady.Handle({ Slot = 2 })"));
    // An observer meanwhile, back in the same slot: FAF's lobby makes a new PlayerData, with no refresh between.
    EXPECT_FALSE(readyAfter("gameInfo.PlayerOptions[2] = { Ready = false }"));
    // Swapped with another player: the same PlayerData in another slot.
    EXPECT_FALSE(readyAfter(
      "slot, gameInfo.PlayerOptions[3], gameInfo.PlayerOptions[2] = 3, gameInfo.PlayerOptions[2], {} "
      "GUI.slots[3] = GUI.slots[2]"
    ));
  }

  TEST_F(
    LuaLobbyMap,
    ASecondChangeStopsTheOlderMapAndGoesToTheNewer
  )
  {
    // One the host only passed by is never asked for.
    Run("SetMap('/maps/passed/passed_scenario.lua') SetMap(A) RunThreads() SetMap(B) RunThreads()");
    EXPECT_EQ(Str("return Names()"), "seton.v0003");
    EXPECT_TRUE(Bool("return jobs[1].stopping"));
    EXPECT_EQ(Str("return (ScfaLobbyApi.MapFetch())"), "Getting the map theta.v0001") << "not the older one's progress";
    // The newer one waits until the older has ended.
    Run("RunThreads()");
    EXPECT_EQ(Str("return Names()"), "seton.v0003");
    Run("updates = 0 EndStopped() RunThreads() RunThreads()");
    EXPECT_TRUE(Bool("return jobs[1].forgotten"));
    EXPECT_EQ(Str("return Names()"), "seton.v0003 theta.v0001");
    EXPECT_EQ(Num("return updates + table.getn(options)"), 0);
    EXPECT_EQ(Num("return table.getn(said)"), 2) << "that the older one was stopped is nobody's news";
    Run("Arrive(2, B) RunThreads()");
    EXPECT_EQ(Num("return updates"), 1);
    EXPECT_EQ(Str("return said[3]"), "The map theta.v0001 is here.");
  }

  TEST_F(
    LuaLobbyMap,
    AHostGoingThroughManyMapsKeepsOneFetchAtWork
  )
  {
    Run(R"(
      most = 0
      for i = 1, 60 do
        local made = 'neroxis_map_generator_1.21.2_ab' .. i
        SetMap(math.mod(i, 2) == 0 and '/maps/' .. made .. '/' .. made .. '_scenario.lua'
          or '/maps/m' .. i .. '/m' .. i .. '_scenario.lua')
        for frame = 1, 4 do
          RunThreads()
          most = math.max(most, Under('working'))
        end
        EndStopped()
      end
    )");
    EXPECT_EQ(Num("return most"), 1);
    // The launch ends the last one too, and nothing waits any more.
    Run("lobbyComm, GUI = false, false for frame = 1, 4 do RunThreads() EndStopped() end");
    EXPECT_EQ(Num("return Under('working') + ThreadCount()"), 0);
  }

  TEST_F(
    LuaLobbyMap,
    TheHostGoingBackToAMapGetsItAgain
  )
  {
    Run("SetMap(A) RunThreads() SetMap(B) SetMap(A) RunThreads() EndStopped() RunThreads() RunThreads()");
    EXPECT_EQ(Str("return Names()"), "seton.v0003 seton.v0003") << "the second goes on from what the first left";
    Run("updates = 0 Arrive(2, A) RunThreads()");
    EXPECT_EQ(Num("return updates"), 1);
    // One that was whole before it could be stopped is taken as it is.
    Run("SetMap(B) RunThreads() SetMap(A) SetMap(B) RunThreads() Arrive(3, B) updates = 0 RunThreads() RunThreads()");
    EXPECT_EQ(Num("return table.getn(jobs)"), 3);
    EXPECT_EQ(Num("return updates"), 1);
  }

  TEST_F(
    LuaLobbyMap,
    AMapThatIsHereIsNotFetchedOverForAFileItLacks
  )
  {
    Run(
      "disk[A] = true gameInfo.PlayerOptions[2].Ready = true "
      "for i = 1, 3 do SetMap('/maps/seton.v0003/evil_scenario.lua') RunThreads() said.last = said[table.getn(said)] "
      "SetMap(A) end"
    );
    EXPECT_EQ(Num("return table.getn(jobs)"), 0);
    EXPECT_EQ(Str("return said.last"), "the map seton.v0003 has no file evil_scenario.lua");
    EXPECT_EQ(Str("return readies"), "no yes no yes no yes ") << "not a map to be ready for either";
  }

  TEST_F(
    LuaLobbyMap,
    AMapFafDoesNotHaveIsSaidOnce
  )
  {
    Run(R"(SetMap(A) RunThreads()
      jobs[1].state, jobs[1].message = 'failed', "the map didn't download: the server answered HTTP 404"
      RunThreads() SetMap(A) SetMap(A) RunThreads())");
    EXPECT_EQ(Num("return table.getn(said)"), 2);
    EXPECT_EQ(Str("return said[2]"), "FAF's map vault has no map seton.v0003");
    EXPECT_EQ(Str("return (ScfaLobbyApi.MapFetch())"), "FAF's map vault has no map seton.v0003");
    EXPECT_FALSE(Bool("local _, coming = ScfaLobbyApi.MapFetch() return coming"));
    EXPECT_EQ(Num("return table.getn(jobs) + table.getn(options)"), 1) << "the host's flag stays";
    // Another reason in its own words, and no download at all.
    Run(R"(SetMap(B) RunThreads()
      jobs[2].state, jobs[2].message = 'failed', "the map didn't download: no route" RunThreads())");
    EXPECT_EQ(Str("return said[4]"), "the map theta.v0001 didn't download: no route");
    Run("function FafLibrary_InstallMap() return nil, 'no' end SetMap(A) RunThreads()");
    EXPECT_EQ(Str("return said[6]"), "the map seton.v0003 didn't download: no");
  }

  TEST_F(
    LuaLobbyMap,
    ThePlayerCanTryAgainForOneThatDidNotCome
  )
  {
    Run("SetMap(A) RunThreads() ScfaLobbyApi.FetchMapAgain() RunThreads()");
    EXPECT_EQ(Num("return table.getn(jobs)"), 1) << "it still comes";
    Run("jobs[1].state, jobs[1].message = 'failed', 'no route' RunThreads() SetMap(A) RunThreads()");
    EXPECT_EQ(Num("return table.getn(jobs)"), 1);
    Run("ScfaLobbyApi.FetchMapAgain() RunThreads() Arrive(2, A) RunThreads() ScfaLobbyApi.FetchMapAgain()");
    EXPECT_EQ(Str("return table.concat(options, ',')"), "2 BadMap=false");
    EXPECT_EQ(Num("return table.getn(jobs) + ThreadCount()"), 2);
  }

  TEST_F(
    LuaLobbyMap,
    AnArchiveWithAnotherMapIsNoSuccess
  )
  {
    Run("SetMap(A) RunThreads() Arrive(1, '/maps/seton.v0003/other_scenario.lua') RunThreads()");
    EXPECT_EQ(Num("return table.getn(options)"), 0);
    EXPECT_EQ(Str("return said[2]"), "the map seton.v0003 has no file seton_scenario.lua");
  }

  TEST_F(
    LuaLobbyMap,
    AGeneratedMapIsMadeAgain
  )
  {
    Run(
      "G = '/maps/neroxis_map_generator_1.21.2_ab_c/neroxis_map_generator_1.21.2_ab_c_scenario.lua' SetMap(G) "
      "RunThreads()"
    );
    EXPECT_EQ(Str("return jobs[1].kind .. ' ' .. jobs[1].name"), "made neroxis_map_generator_1.21.2_ab_c");
    Run("Arrive(1, G) RunThreads()");
    EXPECT_EQ(Str("return table.concat(options, ',')"), "2 BadMap=false");
  }

  TEST_F(
    LuaLobbyMap,
    ALobbyLeftOrLaunchedMeanwhileHearsNothing
  )
  {
    // Launched: FAF's lobby clears both (GameLaunched).
    Run("SetMap(A) RunThreads() lobbyComm, GUI, updates = false, false, 0 RunThreads() EndStopped() RunThreads()");
    EXPECT_TRUE(Bool("return jobs[1].forgotten and jobs[1].message == 'stopped'"));
    EXPECT_EQ(Num("return updates + table.getn(options) + table.getn(said)"), 1) << "only what was said before";
    EXPECT_TRUE(Bool("return ScfaLobbyApi.MapFetch() == nil"));
    // Left before the map was asked for.
    Run("GUI = { uiCreated = true } lobbyComm = Lobby(false) SetMap(B) GUI, lobbyComm = false, false RunThreads()");
    EXPECT_EQ(Num("return table.getn(jobs) + ThreadCount()"), 1);
  }

  TEST_F(
    LuaLobbyMap,
    TheNextLobbyWithTheSameMapGetsIt
  )
  {
    Run(
      "SetMap(A) RunThreads() lobbyComm = Lobby(false) SetMap(A) RunThreads() EndStopped() RunThreads() RunThreads()"
    );
    EXPECT_EQ(Num("return Under('working')"), 1);
    Run("updates = 0 Arrive(2, A) RunThreads()");
    EXPECT_EQ(Num("return updates"), 1);
  }

  TEST_F(
    LuaLobbyMap,
    AnObserverHasNoFlagToTakeBack
  )
  {
    Run("slot = nil SetMap(A) RunThreads() updates = 0 Arrive(1, A) RunThreads()");
    EXPECT_EQ(Num("return updates"), 1);
    EXPECT_EQ(Num("return table.getn(options)"), 0);
  }

  TEST_F(
    LuaLobbyMap,
    NothingIsFetchedForAHostASkirmishAMapThatIsHereOrOneInsideAMod
  )
  {
    Run(
      "lobbyComm = Lobby(true) SetMap(A) RunThreads() "
      "lobbyComm, singlePlayer = Lobby(false), true SetMap(A) RunThreads() "
      "singlePlayer = false disk[A] = true SetMap(A) RunThreads() "
      "SetMap('/mods/some/maps/x/x_scenario.lua') RunThreads() SetMap('') RunThreads() "
      "FafLibrary_InstallMap = nil SetMap(B) RunThreads()"
    );
    EXPECT_EQ(Num("return table.getn(jobs) + table.getn(said) + ThreadCount()"), 0);
  }

  TEST_F(
    LuaLobbyMap,
    OurScreenKeepsTheLastMapsSlotsWhileTheNextOneComes
  )
  {
    // FAF's lobby opens all of its slots for a map it can't read.
    Run("disk[A], numOpenSlots = true, 4 SetMap(A)");
    EXPECT_EQ(Num("return ScfaLobbyApi.NumSlots()"), 4);
    Run("numOpenSlots = 16 SetMap(B)");
    EXPECT_EQ(Num("return ScfaLobbyApi.NumSlots()"), 4);
    Run("gameInfo.PlayerOptions[7] = { Ready = false }");
    EXPECT_EQ(Num("return ScfaLobbyApi.NumSlots()"), 7);
    Run("numOpenSlots = 8 RunThreads() Arrive(1, B) RunThreads()");
    EXPECT_EQ(Num("return ScfaLobbyApi.NumSlots()"), 8);
    // A lobby whose first map is missing: nothing better is known than what FAF's lobby says.
    Run("numOpenSlots, lobbyComm = 16, Lobby(false) SetMap('/maps/x/x_scenario.lua')");
    EXPECT_EQ(Num("return ScfaLobbyApi.NumSlots()"), 16);
  }

  /**
   * The room screen over it: the note in the picture's place, and the map as if it had always been there afterwards.
   */
  TEST_F(
    LuaLobbyMap,
    TheRoomShowsHowFarItIsThenTheMap
  )
  {
    Run(R"(
      Theme.SetColor = function() end
      Theme.SetVisible = function(cell, visible) if cell then cell.visible = visible and true or false end end
      Theme.SetText = function(cell, text) cell.shown = text end
      Theme.Scale = function(n) return n end
      MapUtil = {
        LoadScenario = function(file) reads = (reads or 0) + 1 return DiskGetFileInfo(file) and { name = 'Seton' } end,
        GetArmies = function() return { 'a', 'b' } end,
      }
      lobbyImports['/lua/ui/maputil.lua'] = MapUtil
      LOC = function(text) return text end
    )");
    LoadModule("lobbyweather", std::string(SCFA_LAUNCHER_LUA_DIR) + "/../lobby/lobbyweather.lua");
    Run("lobbyImports['/scfa/modules/lua/ui/lobby/lobbyweather.lua'] = lobbyweather");
    Run("lobbyImports['/scfa/modules/lua/ui/room/mapmarks.lua'] = { Fit = function() end }");
    LoadModule("room", std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua");
    Run(R"(
      local Room
      for i = 1, 100 do
        local name, value = debug.getupvalue(room.Create, i)
        if name == 'LobbyView' then Room = value end
      end
      picture = { startPositions = {}, IsHidden = function() return hidden == true end,
                  SetScenario = function(self, scenario) self.shows = scenario.name end,
                  Clear = function(self) self.shows = nil end }
      screen = setmetatable({ api = setmetatable({ GUI = function() return {} end, GameInfo = function() return gameInfo end,
          IsHost = function() return false end }, { __index = ScfaLobbyApi }),
        mapName = {}, mapSizeText = {}, mapPlayers = {}, mapVersion = {}, mapDescription = {}, descriptionChars = 40,
        changeMap = { SetEnabled = function() end }, preview = picture,
        mapWeather = {}, mapNote = { SetText = function(self, text) self.text = text end }, mapAgain = {} }, Room)
      picture.shows = 'the map before'
      SetMap(A) RunThreads() RunThreads()
      screen:RefreshMap() screen:RefreshMap()
    )");
    EXPECT_TRUE(Bool("return picture.shows == nil")) << "the map before isn't this game's";
    EXPECT_EQ(Str("return screen.mapNote.text"), "Downloading the map seton.v0003...");
    EXPECT_FALSE(Bool("return screen.mapAgain.visible"));
    EXPECT_EQ(Str("return screen.mapName.shown"), "Getting the map");
    EXPECT_EQ(Num("return reads"), 1);
    Run("jobs[1].total = 100 RunThreads() hidden = true screen:RefreshMap()");
    EXPECT_EQ(Str("return screen.mapNote.text"), "Downloading the map seton.v0003...") << "another side is open";
    Run("hidden = false screen:RefreshMap()");
    EXPECT_EQ(Str("return screen.mapNote.text"), "Downloading the map seton.v0003... 0 %");
    Run("Arrive(1, A) RunThreads() screen:RefreshMap() screen:RefreshMap()");
    EXPECT_EQ(Str("return screen.mapNote.text .. picture.shows .. screen.mapName.shown"), "SetonSeton");
    EXPECT_EQ(Str("return screen.mapPlayers.shown"), "2 start positions");
    EXPECT_FALSE(Bool("return screen.mapAgain.visible"));
    EXPECT_EQ(Num("return reads"), 2);
    Run(
      "SetMap(B) RunThreads() jobs[2].state, jobs[2].message = 'failed', 'no route' RunThreads() screen:RefreshMap()"
    );
    EXPECT_EQ(Str("return screen.mapName.shown"), "Map not on this computer");
    EXPECT_EQ(Str("return screen.mapNote.text"), "the map theta.v0001 didn't download: no route");
    EXPECT_TRUE(Bool("return screen.mapAgain.visible"));
  }
} // namespace
