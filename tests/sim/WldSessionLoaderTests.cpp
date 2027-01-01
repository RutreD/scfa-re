// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The session loader's scenarios (src/moho/sim/CWldSessionLoaderImpl.cpp): one whose load stopped at an error, with no
// map, isn't handed out again; the next request for that map loads it afresh, as its file may be there by then.

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WldSessionInfo.h"

namespace
{
  constexpr const char* kMap = "/maps/scmp_019/scmp_019.scmap";

  int gLoadedValue = 0; // what the test's load leaves for the main thread, as the real one leaves the map

  void LoadAValue(
    moho::SWldScenarioInfo*,
    moho::CBackgroundTaskControl*
  )
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    gLoadedValue = 42;
  }

  TEST(
    WldSessionLoader,
    AScenarioWhoseLoadFailedIsLoadedAgain
  )
  {
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const failed = loader.GetScenarioInfo(kMap, &mods, true);
    failed->mLoaded = true; // what Update sets when the load stops at an error: loaded, with no map

    moho::SWldScenarioInfo* const again = loader.GetScenarioInfo(kMap, &mods, true);
    EXPECT_NE(again, failed);
    EXPECT_TRUE(failed->mUnloadRequested);
    EXPECT_FALSE(again->mLoaded);
    EXPECT_EQ(loader.mGameData, again);
  }

  TEST(
    WldSessionLoader,
    ALaunchAfterAFailedPrefetchLoadsTheMapAgain
  )
  {
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const failed = loader.GetScenarioInfo(kMap, &mods, true);
    failed->mLoaded = true;

    moho::SWldScenarioInfo* const launch = loader.CreateScenarioInfo(kMap, &mods);
    EXPECT_NE(launch, failed);
    EXPECT_TRUE(failed->mUnloadRequested);
    EXPECT_FALSE(launch->mLoaded);
  }

  TEST(
    WldSessionLoader,
    TakingTheGameDataLetsGoOfItAsTheActiveLoad
  )
  {
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const scenario = loader.GetScenarioInfo(kMap, &mods, true);
    scenario->mLoaded = true;
    loader.mActiveLoadScenario = scenario; // the load ended after Update's check of the active load

    moho::SWldGameData gameData{};
    (void)loader.LoadGameData(&gameData);
    EXPECT_EQ(loader.mActiveLoadScenario, nullptr);
    EXPECT_EQ(loader.mGameData, nullptr);
  }

  TEST(
    WldSessionLoader,
    AScenarioStillLoadingIsHandedOutAgain
  )
  {
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const first = loader.GetScenarioInfo(kMap, &mods, true);
    EXPECT_EQ(loader.GetScenarioInfo(kMap, &mods, true), first);
    EXPECT_FALSE(first->mUnloadRequested);
  }

  /**
   * The game goes to another featured mod's files while it runs: a load that finished on the old ones is not taken.
   */
  TEST(
    WldSessionLoader,
    AScenarioOfOtherFilesIsForgotten
  )
  {
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const old = loader.GetScenarioInfo(kMap, &mods, true);
    loader.ForgetScenarios();
    EXPECT_EQ(loader.mGameData, nullptr);
    EXPECT_NE(loader.GetScenarioInfo(kMap, &mods, true), old);
    EXPECT_TRUE(old->mUnloadRequested);

    loader.ForgetScenarios();
    loader.Update();
    EXPECT_EQ(loader.mScenarioHead.mNext, &loader.mScenarioHead); // nothing kept
  }

  /**
   * The main thread asks for the load's state every frame while the worker changes it; once it says the load ended,
   * what the worker loaded is the main thread's to read. Shows a fault only under the thread checker.
   */
  TEST(
    WldSessionLoader,
    WhatTheWorkerLoadedIsThereOnceTheScenarioCountsAsLoaded
  )
  {
    gLoadedValue = 0;
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const scenario = loader.GetScenarioInfo(kMap, &mods, true);
    scenario->mLoadTask = moho::SWldScenarioLoadTask::Create("loader test", scenario, &LoadAValue);

    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!scenario->mLoaded && std::chrono::steady_clock::now() < giveUp) {
      loader.Update();
      std::this_thread::yield();
    }
    ASSERT_TRUE(scenario->mLoaded);
    EXPECT_EQ(gLoadedValue, 42);
  }

  std::atomic<bool> gLetLoadEnd{false};

  void LoadUntilTold(
    moho::SWldScenarioInfo*,
    moho::CBackgroundTaskControl*
  )
  {
    while (!gLetLoadEnd) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  /**
   * A script that never comes back: the program's end hears of it instead of waiting for the thread.
   */
  TEST(
    WldSessionLoader,
    ALoadThatDoesntStopIsHeardOf
  )
  {
    gLetLoadEnd = false;
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const scenario = loader.GetScenarioInfo(kMap, &mods, true);
    scenario->mLoadTask = moho::SWldScenarioLoadTask::Create("loader test", scenario, &LoadUntilTold);
    loader.Update();
    EXPECT_FALSE(loader.StopWithin(std::chrono::milliseconds(50)));
    gLetLoadEnd = true;
    EXPECT_TRUE(loader.StopWithin(std::chrono::seconds(10)));
    loader.Finalize();
  }

  /**
   * The system refuses the worker for a while: the loader asks again at each update, tells for how long it has been
   * refused, and loads once it gets the thread.
   */
  TEST(
    WldSessionLoader,
    ARefusedWorkerIsAskedForAgain
  )
  {
    gLoadedValue = 0;
    moho::CWldSessionLoaderImpl loader;
    fa::string mods;
    moho::SWldScenarioInfo* const scenario = loader.GetScenarioInfo(kMap, &mods, true);
    scenario->mLoadTask = moho::SWldScenarioLoadTask::Create("loader test", scenario, &LoadAValue);

    moho::sim_RefuseNeededThread = static_cast<int>(moho::ENeededThread::MapReader);
    for (int update = 0; update < 5; ++update) {
      EXPECT_NO_THROW(loader.Update());
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    moho::sim_RefuseNeededThread = 0;
    EXPECT_GT(moho::WLD_MapReaderRefusedSeconds(), 0.03);
    EXPECT_FALSE(scenario->mLoaded);
    EXPECT_EQ(gLoadedValue, 0);

    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!scenario->mLoaded && std::chrono::steady_clock::now() < giveUp) {
      loader.Update();
      std::this_thread::yield();
    }
    ASSERT_TRUE(scenario->mLoaded);
    EXPECT_EQ(gLoadedValue, 42);
    EXPECT_EQ(moho::WLD_MapReaderRefusedSeconds(), 0.0);
  }
} // namespace
