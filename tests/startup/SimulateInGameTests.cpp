// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// How a simulating PC's part starts on threads of the game (net_CarryInProcess, src/headless/SimulateInGame.cpp): it
// waits for the map the lobby loads, can be stopped while it waits, and one that can't start says why, so the game
// starts the second program. The game it would play is a stand-in here.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "../../src/headless/SimulateInGame.cpp"

namespace
{
  std::atomic<int> gPlayed{0};
  std::atomic<std::thread::id> gPlayedOn{};
} // namespace

// In place of the live lockstep player (ReplayRunner.cpp, LiveLockstep.cpp): it serves until the game stops it.
scfa::headless::SReplayResult scfa::headless::RunReplay(
  const SReplayOptions& options
)
{
  gPlayedOn = std::this_thread::get_id();
  ++gPlayed;
  options.live.inGame->serving = true;
  while (!options.stop->load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  SReplayResult result;
  result.stopped = true;
  result.lastBeat = 7;
  return result;
}

void scfa::headless::LIVE_Forget() {}

namespace
{
  class SimulateInGame : public testing::Test
  {
  protected:
    void SetUp() override
    {
      gPlayed = 0;
      const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa_simulate_in_game_tests";
      std::filesystem::create_directories(folder);
      std::ofstream(folder / "match.lua") << "MatchSeed = 1\n";
      mSpec.matchFile = (folder / "match.lua").string();
      mSpec.uid = 1;
      mSpec.listen = "127.0.0.1:27350";
      mSpec.signalFolder = (folder / "signal").string();
      mSpec.folder = folder.string();
    }

    void TearDown() override
    {
      moho::GetWldSessionLoader()->mActiveLoadScenario = nullptr;
    }

    /**
     * The lobby's map is on its way until this is called with false.
     */
    void LobbyLoads(
      const bool loads
    )
    {
      moho::GetWldSessionLoader()->mCreated = true;
      moho::GetWldSessionLoader()->mActiveLoadScenario = loads ? &mMap : nullptr;
    }

    [[nodiscard]] static bool SoonServes(
      scfa::online::ISimulatingPart& part
    )
    {
      for (int i = 0; i < 5000 && part.Running(); ++i) {
        if (part.Serving()) {
          return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return false;
    }

    scfa::online::SimulatingProgramSpec mSpec;
    moho::SWldScenarioInfo mMap{"/maps/test/test_scenario.lua", {}};
  };
} // namespace

TEST_F(
  SimulateInGame,
  StartsAtOnceWhenNothingLoads
)
{
  auto part = StartInGame(mSpec);
  ASSERT_TRUE(part.has_value()) << part.error();
  EXPECT_TRUE(SoonServes(**part));
  EXPECT_EQ(gPlayed, 1);
  EXPECT_NE(gPlayedOn.load(), std::this_thread::get_id());
  EXPECT_TRUE(moho::SIM_EmbeddedRuns());

  (*part)->Stop();
  EXPECT_FALSE((*part)->Running());
  EXPECT_FALSE((*part)->Serving());
  EXPECT_EQ((*part)->LastOutputLine(), "this game stopped it at beat 7");
  EXPECT_FALSE(moho::SIM_EmbeddedRuns());
}

TEST_F(
  SimulateInGame,
  WaitsForTheMapTheLobbyLoadsAndThenStarts
)
{
  LobbyLoads(true);
  auto part = StartInGame(mSpec);
  ASSERT_TRUE(part.has_value()) << part.error();
  for (int frame = 0; frame < 50; ++frame) {
    EXPECT_TRUE((*part)->Running()); // the game goes on waiting for it
    EXPECT_FALSE((*part)->Serving());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_EQ(gPlayed, 0);

  LobbyLoads(false);
  EXPECT_TRUE(SoonServes(**part));
  EXPECT_EQ(gPlayed, 1);
}

TEST_F(
  SimulateInGame,
  StoppedWhileItWaitsItIsOverAndTheNextGameStarts
)
{
  LobbyLoads(true);
  auto part = StartInGame(mSpec);
  ASSERT_TRUE(part.has_value()) << part.error();
  EXPECT_TRUE(moho::SIM_EmbeddedRuns());

  moho::gStopEmbeddedSim(); // another game begins
  EXPECT_FALSE((*part)->Running());
  EXPECT_EQ((*part)->LastOutputLine(), "it was stopped before it started");
  EXPECT_FALSE(moho::SIM_EmbeddedRuns());

  LobbyLoads(false);
  EXPECT_FALSE((*part)->Running());
  EXPECT_EQ(gPlayed, 0);

  // The next lobby game's part is made while the last game still holds this one.
  auto next = StartInGame(mSpec);
  ASSERT_TRUE(next.has_value()) << next.error();
  part->reset();
  EXPECT_TRUE(SoonServes(**next));
  EXPECT_EQ(gPlayed, 1);
  moho::gStopEmbeddedSim();
  EXPECT_FALSE((*next)->Running());
}

TEST_F(
  SimulateInGame,
  GoneWhileItWaitsItLeavesNothingBehind
)
{
  LobbyLoads(true);
  {
    const auto part = StartInGame(mSpec);
    ASSERT_TRUE(part.has_value()) << part.error();
  }
  EXPECT_FALSE(moho::SIM_EmbeddedRuns());
  moho::gStopEmbeddedSim(); // no part is left to stop
  EXPECT_EQ(gPlayed, 0);
}

TEST_F(
  SimulateInGame,
  SaysWhyItCantStart
)
{
  {
    const auto first = StartInGame(mSpec);
    ASSERT_TRUE(first.has_value()) << first.error();
    const auto second = StartInGame(mSpec);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error(), "another game's simulating part still runs in it");
  }

  moho::Sim* const sim = std::exchange(moho::Sim::sInstance, reinterpret_cast<moho::Sim*>(&mSpec)); // only its address
  const auto withSim = StartInGame(mSpec);
  moho::Sim::sInstance = sim;
  ASSERT_FALSE(withSim.has_value());
  EXPECT_EQ(withSim.error(), "it already runs a game's sim");

  mSpec.engineArgs = {"--stop-beat", "soon"};
  const auto badOption = StartInGame(mSpec);
  ASSERT_FALSE(badOption.has_value());
  EXPECT_EQ(badOption.error(), "its options don't read as numbers");
  EXPECT_FALSE(moho::SIM_EmbeddedRuns());
}
