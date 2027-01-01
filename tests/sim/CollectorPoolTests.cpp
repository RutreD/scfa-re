// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the Lua collections' own worker pool (moho/sim/SimWorkerPool.h,
// `lua_GcWorkers`) follows its own console variable, leaves the sim workers' count alone, and runs every item once.
// A pool never waits for a worker that took no work (moho/sim/WorkerJobChunks.h).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WorkerJobChunks.h"

namespace
{
  /**
   * Runs `count` items on the collectors' pool and returns how often each ran.
   */
  std::vector<int> RunOnCollectors(
    const std::size_t count
  )
  {
    std::vector<std::atomic<int>> runs(count);
    moho::CSimWorkerPool::GetCollector().ParallelFor(
      count, 1u, [&runs](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        runs[index].fetch_add(1);
      }
    }
    );
    std::vector<int> result;
    result.reserve(count);
    for (const std::atomic<int>& run : runs) {
      result.push_back(run.load());
    }
    return result;
  }

  TEST(
    CollectorPool,
    UnsetCountTakesTheExeDefault
  )
  {
    // -1 resolves once, to the exe's default capped at the process's CPUs less two, and stays resolved.
    moho::lua_GcWorkers = -1;
    moho::gLuaGcDefaultWorkers = 2;
    const unsigned int wanted = moho::CSimWorkerPool::GetCollector().WantedWorkerCount();
    moho::gLuaGcDefaultWorkers = 0;
    EXPECT_GE(moho::lua_GcWorkers, 0);
    EXPECT_LE(moho::lua_GcWorkers, 2);
    EXPECT_EQ(wanted, static_cast<unsigned int>(moho::lua_GcWorkers));
    EXPECT_EQ(moho::CSimWorkerPool::GetCollector().WantedWorkerCount(), wanted);
  }

  TEST(
    CollectorPool,
    FollowsItsOwnCountAndLeavesTheSimWorkers
  )
  {
    moho::sim_Workers = 1;
    ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
    moho::CSimWorkerPool::Get().ParallelFor(4u, 1u, [](std::size_t, std::size_t) {});
    const unsigned int simWorkers = moho::CSimWorkerPool::Get().WorkerCount();
    ASSERT_EQ(simWorkers, 1u);

    // The pool takes at most what is asked, fewer on a machine with fewer usable CPUs.
    moho::lua_GcWorkers = 3;
    const std::vector<int> runs = RunOnCollectors(1000u);
    EXPECT_TRUE(std::all_of(runs.begin(), runs.end(), [](const int run) {
      return run == 1;
    }));
    EXPECT_GE(moho::CSimWorkerPool::GetCollector().WorkerCount(), 1u);
    EXPECT_LE(moho::CSimWorkerPool::GetCollector().WorkerCount(), 3u);
    EXPECT_EQ(moho::CSimWorkerPool::Get().WorkerCount(), simWorkers);
  }

  TEST(
    CollectorPool,
    ResizesWhenItsCountChanges
  )
  {
    moho::lua_GcWorkers = 2;
    std::vector<int> runs = RunOnCollectors(257u);
    EXPECT_TRUE(std::all_of(runs.begin(), runs.end(), [](const int run) {
      return run == 1;
    }));
    EXPECT_GE(moho::CSimWorkerPool::GetCollector().WorkerCount(), 1u);
    EXPECT_LE(moho::CSimWorkerPool::GetCollector().WorkerCount(), 2u);

    // 0 runs every item on the calling thread.
    moho::lua_GcWorkers = 0;
    runs = RunOnCollectors(64u);
    EXPECT_TRUE(std::all_of(runs.begin(), runs.end(), [](const int run) {
      return run == 1;
    }));
    EXPECT_EQ(moho::CSimWorkerPool::GetCollector().WorkerCount(), 0u);
  }

  TEST(
    WorkerJobChunks,
    AThreadOfAnEarlierJobGetsNothing
  )
  {
    moho::CWorkerJobChunks chunks;
    chunks.Begin(7u, 2u);
    EXPECT_EQ(chunks.Claim(6u, 100u), std::nullopt);
    EXPECT_EQ(chunks.Claim(7u, 2u), std::optional<std::size_t>(0u));
    EXPECT_EQ(chunks.Claim(7u, 2u), std::optional<std::size_t>(1u));
    EXPECT_EQ(chunks.Claim(7u, 2u), std::nullopt);
    EXPECT_FALSE(chunks.Finish());
    EXPECT_FALSE(chunks.Done());
    EXPECT_TRUE(chunks.Finish());
    EXPECT_TRUE(chunks.Done());

    // Job 7's late thread takes none of job 8's chunks, however many it believes there are.
    chunks.Begin(8u, 1u);
    EXPECT_EQ(chunks.Claim(7u, 2u), std::nullopt);
    EXPECT_EQ(chunks.Claim(8u, 1u), std::optional<std::size_t>(0u));
  }

  /**
   * A pool of collectors whose workers wait `delay` microseconds before each piece they take.
   */
  class LateWorkers : public testing::Test
  {
  protected:
    void Start(
      const int delay
    )
    {
      moho::lua_GcWorkers = 3;
      (void)RunOnCollectors(64u);
      if (moho::CSimWorkerPool::GetCollector().WorkerCount() == 0u) {
        GTEST_SKIP() << "no CPU for a worker";
      }
      moho::sim_WorkerJobDelayUs = delay;
    }

    void TearDown() override
    {
      moho::sim_WorkerJobDelayUs = 0;
    }
  };

  TEST_F(
    LateWorkers,
    AJobDoesNotWaitForAWorkerWithoutWork
  )
  {
    Start(3'000'000);
    const auto start = std::chrono::steady_clock::now();
    for (int job = 0; job < 3; ++job) {
      std::array<std::atomic<int>, 20> runs{};
      // Long enough for the workers to wake up; they are three seconds away from their first piece then.
      moho::CSimWorkerPool::GetCollector().ParallelFor(runs.size(), 1u, [&runs](const std::size_t begin, std::size_t) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        runs[begin].fetch_add(1);
      });
      EXPECT_TRUE(std::ranges::all_of(runs, [](const std::atomic<int>& run) {
        return run.load() == 1;
      }));
    }
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
  }

  TEST_F(
    LateWorkers,
    EveryPieceRunsOnceInItsOwnJob
  )
  {
    Start(2);
    std::size_t wrong = 0;
    for (std::size_t job = 0; job < 30'000u; ++job) {
      // The job's data is on this stack: a late worker that ran a piece of a finished job would write into the next.
      std::array<std::atomic<std::size_t>, 7> seen{};
      const std::size_t count = 2u + job % 6u;
      moho::CSimWorkerPool::GetCollector().ParallelFor(count, 1u, [&seen, job](const std::size_t begin, std::size_t) {
        seen[begin].fetch_add(job + 1u, std::memory_order_relaxed);
      });
      for (std::size_t index = 0; index < seen.size(); ++index) {
        wrong += seen[index].load() != (index < count ? job + 1u : 0u);
      }
    }
    EXPECT_EQ(wrong, 0u);
  }
} // namespace
