// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launch of a game a player hosts (server/HostedLaunch.h): the map its host picked in the lobby, read from a folder
// a map comes into while the server runs, and the players who are in on a map with fewer start spots.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "server/HostedLaunch.h"

namespace
{
  using scfa::server::ReadMapFacts;
  using scfa::server::SeatThePlayers;
  using scfa::server::SMapFacts;

  void Write(
    const std::filesystem::path& file,
    const std::string& text
  )
  {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
  }

  /**
   * A scenario as a map has it, of `spots` start spots.
   */
  std::string Scenario(
    const std::string& folder,
    const std::string& type,
    const int spots
  )
  {
    std::string armies;
    for (int i = 1; i <= spots; ++i) {
      armies += "'ARMY_" + std::to_string(i) + "', ";
    }
    const std::string files = "/maps/" + folder + "/" + folder;
    return "ScenarioInfo = {\n  name = '<LOC map_0001>The " + folder + "', type = '" + type + "',\n  map = '" + files +
      ".scmap', save = '" + files + "_save.lua', script = '" + files +
      "_script.lua',\n  Configurations = { standard = { teams = { { name = 'FFA', armies = { " + armies +
      "} } } } },\n}\n";
  }

  /**
   * The game's file system over a folder of the test: its data, and one map, which was there at the start.
   */
  class HostedMaps : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mRoot = std::filesystem::temp_directory_path() /
        ("scfa-hosted-maps-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      Write(mRoot / "data" / "lua" / "dataInit.lua", "");
      PutMap("Old", "skirmish", 8);
      Write(
        mRoot / "init.lua",
        "path = {\n  { dir = InitFileDir .. '/data', mountpoint = '/' },\n"
        "  { dir = InitFileDir .. '/maps/Old', mountpoint = '/maps/Old' },\n}\n"
      );
      ASSERT_TRUE(moho::DISK_SetupDataAndSearchPaths(fa::string((mRoot / "init.lua").string().c_str()), mRoot));
    }

    void TearDown() override
    {
      (void)moho::DISK_UnmountNow("/maps/Old"); // no file of the folder stays open
      std::error_code ignored;
      std::filesystem::remove_all(mRoot, ignored);
    }

    void PutMap(
      const std::string& folder,
      const std::string& type,
      const int spots
    )
    {
      const std::filesystem::path map = mRoot / "maps" / folder;
      Write(map / (folder + ".scmap"), "map");
      Write(map / (folder + "_save.lua"), "");
      Write(map / (folder + "_script.lua"), "");
      Write(map / (folder + "_scenario.lua"), Scenario(folder, type, spots));
    }

    SMapFacts Pick(
      const std::string& scenario
    )
    {
      return ReadMapFacts(scenario, mRoot / "maps", &mState, mNews);
    }

    std::filesystem::path mRoot;
    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};
    std::vector<std::string> mNews;
  };

  TEST_F(
    HostedMaps,
    AMapThatWasThereIsReadAsItIs
  )
  {
    const moho::CVirtualFileSystem* const mounted = moho::DISK_GetVFS();
    const SMapFacts old = Pick("/maps/old/old_scenario.lua"); // the lobby's paths are in lower case
    EXPECT_TRUE(old.found);
    EXPECT_EQ(old.name, "The Old");
    EXPECT_EQ(old.type, "skirmish");
    EXPECT_EQ(old.startSpots, 8);
    EXPECT_EQ(moho::DISK_GetVFS(), mounted);
    EXPECT_TRUE(mNews.empty());
  }

  TEST_F(
    HostedMaps,
    AMapThatCameLaterIsMountedOnce
  )
  {
    const moho::CVirtualFileSystem* const before = moho::DISK_GetVFS();
    EXPECT_FALSE(Pick("/maps/new map/new map_scenario.lua").found);
    PutMap("New Map", "skirmish", 2);
    const SMapFacts picked = Pick("/maps/new map/new map_scenario.lua");
    EXPECT_TRUE(picked.found);
    EXPECT_EQ(picked.name, "The New Map");
    EXPECT_EQ(picked.startSpots, 2);
    ASSERT_EQ(mNews.size(), 1u);
    EXPECT_EQ(mNews.front(), "the map New Map is new since this server started; mounted");
    const moho::CVirtualFileSystem* const after = moho::DISK_GetVFS();
    EXPECT_NE(after, before);

    EXPECT_TRUE(Pick("/maps/new map/new map_scenario.lua").found);
    EXPECT_TRUE(Pick("/maps/old/old_scenario.lua").found);
    EXPECT_EQ(moho::DISK_GetVFS(), after);
    EXPECT_EQ(mNews.size(), 1u);
  }

  /**
   * Each mount keeps the file system before it for good, and the lobby's host may be another than this PC's player.
   */
  TEST_F(
    HostedMaps,
    AScenarioThatIsNotThereMountsNothing
  )
  {
    std::filesystem::create_directories(mRoot / "maps" / "Empty");
    const moho::CVirtualFileSystem* const mounted = moho::DISK_GetVFS();
    for (const char* const scenario :
         {"/maps/old/nothere_scenario.lua",
          "/maps/empty/empty_scenario.lua",
          "/maps/none/none_scenario.lua",
          "/maps/old/old_script.lua",
          "/maps/../maps/old_scenario.lua",
          "/lua/dataInit.lua"}) {
      EXPECT_FALSE(Pick(scenario).found) << scenario;
    }
    EXPECT_EQ(moho::DISK_GetVFS(), mounted);
    EXPECT_TRUE(mNews.empty());
  }

  TEST_F(
    HostedMaps,
    WhatCannotBePlayedIsNotFound
  )
  {
    PutMap("Broken", "skirmish", 2);
    Write(mRoot / "maps" / "Broken" / "Broken_scenario.lua", "ScenarioInfo = {");
    EXPECT_FALSE(Pick("/maps/broken/broken_scenario.lua").found);

    PutMap("Odd", "skirmish", 2);
    Write(
      mRoot / "maps" / "Odd" / "Odd_scenario.lua",
      "ScenarioInfo = { type = 'skirmish', Configurations = { standard = { teams = { 5 } } } }"
    );
    EXPECT_FALSE(Pick("/maps/odd/odd_scenario.lua").found);
    ASSERT_FALSE(mNews.empty());
    EXPECT_NE(mNews.back().find("can't be read"), std::string::npos) << mNews.back();

    PutMap("Half", "skirmish", 2);
    std::filesystem::remove(mRoot / "maps" / "Half" / "Half.scmap");
    EXPECT_FALSE(Pick("/maps/half/half_scenario.lua").found);

    PutMap("Story", "campaign", 1);
    const SMapFacts story = Pick("/maps/story/story_scenario.lua");
    EXPECT_TRUE(story.found);
    EXPECT_EQ(story.type, "campaign");
  }

  /**
   * A match of eight humans, uid 1001 in seat 1 to 1008 in seat 8, and the server's own observer entry.
   */
  LuaPlus::LuaObject Match(
    LuaPlus::LuaState& state
  )
  {
    LuaPlus::LuaObject config;
    config.AssignNewTable(&state, 0, 0u);
    LuaPlus::LuaObject players;
    players.AssignNewTable(&state, 0, 0u);
    for (int seat = 1; seat <= 8; ++seat) {
      LuaPlus::LuaObject player;
      player.AssignNewTable(&state, 0, 0u);
      player.SetBoolean("Human", true);
      player.SetString("OwnerID", std::to_string(1000 + seat).c_str());
      player.SetString("PlayerName", ("Player " + std::to_string(seat)).c_str());
      player.SetInteger("StartSpot", seat);
      players.SetObject(seat, player);
    }
    LuaPlus::LuaObject server;
    server.AssignNewTable(&state, 0, 0u);
    server.SetString("OwnerID", "0");
    LuaPlus::LuaObject observers;
    observers.AssignNewTable(&state, 0, 0u);
    observers.SetObject(1, server);
    config.SetObject("PlayerOptions", players);
    config.SetObject("Observers", observers);
    return config;
  }

  /**
   * "slot=uid" of each of the first eight slots somebody is in.
   */
  std::string Slots(
    const LuaPlus::LuaObject& config
  )
  {
    std::string text;
    const LuaPlus::LuaObject players = config["PlayerOptions"];
    for (int slot = 1; slot <= 8; ++slot) {
      if (const LuaPlus::LuaObject player = players[slot]; player.IsTable()) {
        text += (text.empty() ? "" : " ") + std::to_string(slot) + "=" + player["OwnerID"].GetString();
      }
    }
    return text;
  }

  /**
   * The start spots of the players in slots 1 to 8, which a save of the game seats them by.
   */
  std::vector<int> StartSpots(
    const LuaPlus::LuaObject& config
  )
  {
    std::vector<int> spots;
    const LuaPlus::LuaObject players = config["PlayerOptions"];
    for (int slot = 1; slot <= 8; ++slot) {
      if (const LuaPlus::LuaObject player = players[slot]; player.IsTable()) {
        spots.push_back(player["StartSpot"].GetInteger());
      }
    }
    return spots;
  }

  /**
   * The game starts without the host's launch (the lobby's time ran out): two players in seats 3 and 7 fit on a map of
   * two start spots, and who isn't in has no army.
   */
  TEST(
    HostedSeats,
    PlayersTakeTheFirstSlotsOfAnotherMap
  )
  {
    LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
    LuaPlus::LuaObject config = Match(state);
    const LuaPlus::LuaObject kept = config["PlayerOptions"];
    SeatThePlayers(&state, config, nullptr, {1003, 1007}, true);
    EXPECT_EQ(Slots(config), "1=1003 2=1007");
    EXPECT_EQ(StartSpots(config), (std::vector<int>{1, 2}));
    LuaPlus::LuaObject observers = config["Observers"];
    ASSERT_EQ(observers.GetN(), 7); // the six who aren't in, then the server
    EXPECT_STREQ(LuaPlus::LuaObject(observers[7])["OwnerID"].GetString(), "0");

    // On the match's own map each keeps their seat's start spot; what the match had can be put back whole.
    config = Match(state);
    SeatThePlayers(&state, config, nullptr, {1003, 1007}, false);
    EXPECT_EQ(Slots(config), "3=1003 7=1007");
    EXPECT_EQ(StartSpots(config), (std::vector<int>{3, 7}));
    config.SetObject("PlayerOptions", kept);
    EXPECT_EQ(StartSpots(config), (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(Slots(config), "1=1001 2=1002 3=1003 4=1004 5=1005 6=1006 7=1007 8=1008");
  }

  TEST(
    HostedSeats,
    TheHostsLaunchHasTheHostsSlots
  )
  {
    LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
    LuaPlus::LuaObject config = Match(state);
    LuaPlus::LuaObject launch = Match(state);
    LuaPlus::LuaObject slots;
    slots.AssignNewTable(&state, 0, 0u);
    const LuaPlus::LuaObject made = launch["PlayerOptions"];
    slots.SetObject(2, LuaPlus::LuaObject(made[3]));
    slots.SetObject(4, LuaPlus::LuaObject(made[1]));
    slots.SetObject(5, LuaPlus::LuaObject(made[8])); // left before the launch came
    launch.SetObject("PlayerOptions", slots);
    SeatThePlayers(&state, config, &launch, {1001, 1003}, false);
    EXPECT_EQ(Slots(config), "2=1003 4=1001");
  }
} // namespace

// How far behind the game its spectators watch: the match's rule, else the lobby option, else 10 minutes.
TEST(
  SpectatorDelay,
  TheRuleThenTheOptionThenTenMinutes
)
{
  using scfa::server::SpectatorDelaySeconds;
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  LuaPlus::LuaObject options;
  EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 600.0); // a match with no options
  options.AssignNewTable(&state, 0, 1u);
  EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 600.0);
  options.SetString(scfa::server::kSpectatorDelayOption, "300");
  EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 300.0);
  EXPECT_EQ(SpectatorDelaySeconds(options, 45.0), 45.0);
  EXPECT_EQ(SpectatorDelaySeconds(options, 0.0), 0.0);
  options.SetString(scfa::server::kSpectatorDelayOption, "0");
  EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 0.0);
  options.SetNumber(scfa::server::kSpectatorDelayOption, 120.0f);
  EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 120.0);
  // Never live by mistake.
  for (const char* const bad : {"", "live", "-1", "5 minutes", "nan", "inf", "86401"}) {
    options.SetString(scfa::server::kSpectatorDelayOption, bad);
    EXPECT_EQ(SpectatorDelaySeconds(options, std::nullopt), 600.0) << bad;
  }
}

TEST(
  SpectatorDelay,
  ARecoveredGameKeepsTheDelayItsLobbyHad
)
{
  using scfa::server::SpectatorDelaySeconds;
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  LuaPlus::LuaObject recorded;
  recorded.AssignNewTable(&state, 0, 1u);
  LuaPlus::LuaObject options = recorded.CreateTable("Options", 0, 1u);
  options.SetString(scfa::server::kSpectatorDelayOption, "1800");
  const fa::string written = moho::SCR_ToString(recorded);

  LuaPlus::LuaObject match;
  match.AssignNewTable(&state, 0, 1u);
  match.SetString(scfa::server::kSpectatorDelayOption, "600");
  scfa::server::TakeRecordedSpectatorDelay("no scenario", match);
  EXPECT_EQ(SpectatorDelaySeconds(match, std::nullopt), 600.0);
  scfa::server::TakeRecordedSpectatorDelay(std::string(written.data(), written.size()), match);
  EXPECT_EQ(SpectatorDelaySeconds(match, std::nullopt), 1800.0);
}

/**
 * How long a player may be away in all: the match's rule, else the lobby option, else 5 minutes; off is FAF's delay.
 */
TEST(
  RejoinWait,
  TheRuleThenTheOptionThenFiveMinutes
)
{
  using scfa::server::RejoinWaitSeconds;
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  LuaPlus::LuaObject options;
  EXPECT_EQ(RejoinWaitSeconds(options, std::nullopt), 300.0);
  options.AssignNewTable(&state, 0, 2u);
  options.SetString(scfa::server::kRejoinWaitOption, "120");
  EXPECT_EQ(RejoinWaitSeconds(options, std::nullopt), 120.0);
  EXPECT_EQ(RejoinWaitSeconds(options, 45.0), 45.0);
  options.SetString(scfa::server::kRejoinWaitOption, "soon");
  EXPECT_EQ(RejoinWaitSeconds(options, std::nullopt), 300.0);
  options.SetString(scfa::server::kRejoinWaitOption, "0");
  EXPECT_EQ(RejoinWaitSeconds(options, std::nullopt), 90.0);
  options.SetString("DisconnectionDelay02", "10");
  EXPECT_EQ(RejoinWaitSeconds(options, std::nullopt), 10.0);
}
