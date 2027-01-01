// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sim driver's state is asked for without its lock (the server's and the replay runner's loops, the crash report)
// while the driver's own threads change it.

#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

#include "NoRules.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/SimWorkerPool.h"

namespace
{
  /**
   * Rules that stop the sim's construction at its first use of them, so the driver ends in Failed.
   */
  class StoppingRules final : public scfa::tests::NoRules
  {
  public:
    void ExportToLuaState(
      LuaPlus::LuaState*
    ) override
    {
      throw std::runtime_error("no blueprints in this test");
    }
  };

  /**
   * Rules whose script never comes back, as one of a mod may.
   */
  class EndlessRules final : public scfa::tests::NoRules
  {
  public:
    void ExportToLuaState(
      LuaPlus::LuaState* const state
    ) override
    {
      constexpr std::string_view kSource = "while true do end";
      lua_State* const raw = state->GetCState();
      if (luaL_loadbuffer(raw, kSource.data(), kSource.size(), "=endless") == 0) {
        lua_call(raw, 0, 0);
      }
    }
  };

  class TestLaunch final : public moho::LaunchInfoBase
  {
  public:
    void Create(
      std::shared_ptr<void>&
    ) override
    {}
  };

  /**
   * On the heap, as in the game.
   */
  std::unique_ptr<moho::CSimDriver> MakeDriver(
    moho::RRuleGameRules& rules
  )
  {
    const auto launch = std::make_shared<TestLaunch>();
    launch->mGameRules = &rules;
    return std::unique_ptr<moho::CSimDriver>(new moho::CSimDriver(
      fa::auto_ptr<scfa::Stream>(),
      fa::auto_ptr<moho::CClientManagerImpl>(moho::CLIENT_CreateClientManager(1u, nullptr, 0, true)),
      launch,
      0u
    ));
  }

  /**
   * Shows a fault only under the thread checker.
   */
  TEST(
    SimDriverState,
    TheStateCanBeAskedForWhileTheSimIsMade
  )
  {
    StoppingRules rules;
    const std::unique_ptr<moho::CSimDriver> driver = MakeDriver(rules);

    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (driver->DiagDriverState() != moho::EDriverState::Failed && std::chrono::steady_clock::now() < giveUp) {
      EXPECT_EQ(driver->DiagDispatchBeat(), 1);
      EXPECT_EQ(driver->DiagNextIssueBeat(), 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(driver->DiagDriverState(), moho::EDriverState::Failed);
    std::string why;
    EXPECT_EQ(moho::SIM_DriverFailure(driver.get(), &why), moho::EDriverFailure::Error);
    EXPECT_EQ(why, "no blueprints in this test");
  }

  /**
   * Whoever made the driver gets one that says so, can end it at once, and the next game's isn't held for failed.
   */
  TEST(
    SimDriverState,
    ARefusedThreadLeavesADriverThatSaysSoAndTheNextOneStarts
  )
  {
    StoppingRules rules;
    for (int game = 0; game < 3; ++game) {
      moho::sim_RefuseNeededThread = static_cast<int>(moho::ENeededThread::Sim);
      std::unique_ptr<moho::CSimDriver> driver = MakeDriver(rules);
      moho::sim_RefuseNeededThread = 0;
      EXPECT_EQ(driver->DiagDriverState(), moho::EDriverState::Failed);
      EXPECT_EQ(moho::SIM_DriverFailure(driver.get()), moho::EDriverFailure::NoThread);
      EXPECT_FALSE(driver->HasSyncData());
      driver->Dispatch();
      driver->ShutDown();
      const moho::CSimDriver* const gone = driver.get();
      driver.reset();
      EXPECT_EQ(moho::SIM_DriverFailure(gone), moho::EDriverFailure::None);
    }
    EXPECT_EQ(moho::SIM_DriverFailure(nullptr), moho::EDriverFailure::None);
  }

  /**
   * A seek or a saved game whose sim got no thread: the next game would take the saved one's beat and checksums.
   */
  TEST(
    SimDriverState,
    ARestoreThatNoSimTookIsNotTheNextGames
  )
  {
    StoppingRules rules;
    moho::SSimKeyframeHeader header{};
    header.beat = 101u;
    moho::SIM_BeginKeyframeRestore(header);
    moho::sim_RefuseNeededThread = static_cast<int>(moho::ENeededThread::Sim);
    std::unique_ptr<moho::CSimDriver> driver = MakeDriver(rules);
    moho::sim_RefuseNeededThread = 0;
    driver->ShutDown();
    driver.reset();
    ASSERT_NE(moho::SIM_KeyframeRestore(), nullptr);

    moho::SIM_DropKeyframeRestore();
    EXPECT_EQ(moho::SIM_KeyframeRestore(), nullptr);
    EXPECT_FALSE(moho::gSimKeyframeRestoring.load());
    EXPECT_FALSE(moho::gSimExactArchive.load());
    moho::SIM_DropKeyframeRestore(); // nothing left to end
    moho::gSimBeatOrigin.store(0);
  }

  /**
   * A game that is left waits for the sim's thread: a script that never comes back held the program for two minutes.
   */
  TEST(
    SimDriverState,
    AScriptThatNeverComesBackEndsWhenItsGameIsLeft
  )
  {
    EndlessRules rules;
    moho::SIM_SetScriptPatience(3.0); // as a player's program has it
    const std::unique_ptr<moho::CSimDriver> driver = MakeDriver(rules);
    const auto begin = std::chrono::steady_clock::now();
    EXPECT_FALSE(driver->StopStep()); // comes back at once, so the window goes on
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(1));
    while (!driver->StopStep()) {
      ASSERT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(30));
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_GE(driver->StopSeconds(), 3.0); // a long beat has its time
    EXPECT_EQ(driver->DiagDriverState(), moho::EDriverState::Failed);
    driver->ShutDown();
    moho::SIM_SetScriptPatience(60.0);
    EXPECT_TRUE(moho::SIM_StopStep(nullptr));
  }
} // namespace
