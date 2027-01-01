// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sim thread and the main thread each collect their own Lua state at the same time. What the collector keeps per
// process belongs to the sim's collections, and another thread's collection must leave it alone.

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaGcSwitches.h"
#include "moho/sim/SimThreadRole.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  extern bool lua_LeanInterpreterCheck;
}

namespace
{
  constexpr const char* kFill = "keep = {} for i = 1, 200 do keep[i] = {i, {}, name = 'n' .. i} end setmetatable(keep, "
                                "{__mode = 'v'}) held = {keep[1]}";
  constexpr const char* kCollect =
    "for i = 1, 20 do held[i] = {i} held[i].x = {} end for i = 1, 5 do local t = {i} t[2] = t end collectgarbage()";

  /**
   * Registered on construction (LogTarget(true)); keeps the logged comparisons' numbers, counts the differences.
   */
  class CheckLog final : public scfa::LogTarget
  {
  public:
    CheckLog()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      const scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      const int
    ) override
    {
      const std::string_view text(message.c_str());
      std::lock_guard lock(mLock);
      long number = 0;
      if (std::sscanf(message.c_str(), "[GCCHECK-OK] collection %ld:", &number) == 1) {
        compared.push_back(number);
      }
      differences += text.contains("[GCCHECK] ") ? 1 : 0;
    }

    std::vector<long> compared;
    int differences = 0;

  private:
    std::mutex mLock;
  };

  void RunIn(
    LuaPlus::LuaState& state,
    const char* const source
  )
  {
    lua_State* const lua = state.GetCState();
    ASSERT_EQ(luaL_loadbuffer(lua, source, std::string_view(source).size(), "=test"), 0);
    ASSERT_EQ(LuaCallProtected(lua, 0, 0), 0);
  }

  /**
   * `rounds` collections of a state marked as the sim's, while another thread collects its own state all the time.
   */
  void CollectOnTwoThreads(
    const int rounds
  )
  {
    std::atomic<bool> otherRuns{false};
    std::atomic<bool> stop{false};
    std::thread other([&] {
      LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
      RunIn(state, kFill);
      while (!stop.load(std::memory_order_relaxed)) {
        RunIn(state, kCollect);
        otherRuns.store(true, std::memory_order_relaxed);
      }
    });
    std::thread sim([&] {
      moho::tIsSimThread = true;
      LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
      RunIn(state, kFill);
      while (!otherRuns.load(std::memory_order_relaxed)) {
        std::this_thread::yield();
      }
      for (int i = 0; i < rounds; ++i) {
        RunIn(state, kCollect);
      }
    });
    sim.join();
    stop.store(true, std::memory_order_relaxed);
    other.join();
  }

  struct LuaGcThreads : testing::Test
  {
    void TearDown() override
    {
      moho::lua_GcCheck = mGcCheck;
      moho::lua_LeanInterpreterCheck = mLeanCheck;
    }

    const bool mGcCheck = moho::lua_GcCheck;
    const bool mLeanCheck = moho::lua_LeanInterpreterCheck;
  };

  /**
   * Shows a fault only under the thread checker.
   */
  TEST_F(
    LuaGcThreads,
    TwoStatesCollectAtTheSameTime
  )
  {
    moho::lua_GcCheck = false;
    CollectOnTwoThreads(200);
  }

  /**
   * lua_LeanInterpreterCheck counts what it compares, a field found through __index, on every thread that runs Lua.
   * Shows a fault only under the thread checker.
   */
  TEST_F(
    LuaGcThreads,
    TwoThreadsCountTheInterpretersComparisons
  )
  {
    moho::lua_LeanInterpreterCheck = true;
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; ++i) {
      threads.emplace_back([] {
        LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
        RunIn(
          state,
          "local t = setmetatable({}, {__index = {name = 1}}) local n = 0 "
          "for i = 1, 20000 do n = n + t.name end assert(n == 20000)"
        );
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
  }

  /**
   * One comparison in 50 is logged, so 1000 of the sim's collections log at least 20, 50 apart; a gap is a comparison
   * lost to the other thread's collection.
   */
  TEST_F(
    LuaGcThreads,
    EveryCollectionOfTheSimIsComparedWhileAnotherThreadCollects
  )
  {
    moho::lua_GcCheck = true;
    CheckLog log;
    CollectOnTwoThreads(1000);
    EXPECT_GE(log.compared.size(), 20u);
    for (std::size_t i = 1; i < log.compared.size(); ++i) {
      EXPECT_EQ(log.compared[i] - log.compared[i - 1], 50);
    }
    EXPECT_EQ(log.differences, 0);
  }

  /**
   * A sweep on one thread keeps a copy of the list of survivors, in room made for a quarter more than last time.
   * lua_GcCheck compares the copy with the list after each collection, here with far more survivors, fewer and none.
   */
  TEST_F(
    LuaGcThreads,
    TheSurvivorsAreCopiedWhenTheirNumberJumps
  )
  {
    moho::lua_GcCheck = true;
    CheckLog log;
    std::thread sim([] {
      moho::tIsSimThread = true;
      LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
      RunIn(
        state,
        "for _, n in ipairs({10, 20000, 20000, 300, 0, 9000, 60000, 1}) do held = {} for i = 1, n do held[i] = {i} end "
        "collectgarbage() for i = 1, n do assert(held[i][1] == i) end collectgarbage() end"
      );
    });
    sim.join();
    EXPECT_EQ(log.differences, 0);
  }
} // namespace
