// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issues #632, #633): the sim and UI worker pools' dispatches ask
// the kernel for the process's CPUs at most once per refresh period, and at every dispatch with
// `/nocpucountcache`. On macOS GetProcessAffinityMask asks sysctlbyname("hw.logicalcpu"); this program
// defines sysctlbyname itself, so the engine's calls come here, are counted, and go on to the system's.

#include <gtest/gtest.h>

#include <dlfcn.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <Windows.h>

#include "moho/app/UserWorkerPool.h"
#include "moho/core/CpuBudget.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/SimWorkerPool.h"

namespace
{
  std::atomic<int> gLogicalCpuQueries{0};

  using SysctlByName = int (*)(const char*, void*, std::size_t*, void*, std::size_t);
} // namespace

extern "C" int sysctlbyname(
  const char* const name,
  void* const oldValue,
  std::size_t* const oldSize,
  void* const newValue,
  const std::size_t newSize
)
{
  if (name != nullptr && std::strcmp(name, "hw.logicalcpu") == 0) {
    gLogicalCpuQueries.fetch_add(1, std::memory_order_relaxed);
  }
  static const auto system = reinterpret_cast<SysctlByName>(::dlsym(RTLD_NEXT, "sysctlbyname"));
  return system(name, oldValue, oldSize, newValue, newSize);
}

namespace
{
  /**
   * Places the main thread before any pool starts a worker, as the client does, so the workers only read the
   * placement mode it settles. Joins both pools' workers once the tests are done, so
   * that none runs while exit destroys the statics that the tests used first.
   */
  class PoolWorkersEnvironment final : public testing::Environment
  {
  public:
    void SetUp() override
    {
      moho::PlaceCurrentThread(moho::EThreadRole::Main);
    }

    void TearDown() override
    {
      const auto body = [](std::size_t, std::size_t) {};
      moho::sim_Workers = 0;
      moho::CSimWorkerPool::Get().ParallelFor(1u, 1u, body);
      moho::user_Workers = 0;
      moho::CUserWorkerPool::Get().ParallelFor(1u, 1u, body);
    }
  };

  testing::Environment* const gPoolWorkers = testing::AddGlobalTestEnvironment(new PoolWorkersEnvironment);

  /**
   * The engine's queries per read of the OS.
   */
  [[nodiscard]] int QueriesPerRead()
  {
    const int before = gLogicalCpuQueries.load();
    (void)moho::ProcessCpuBudget().Refresh();
    return gLogicalCpuQueries.load() - before;
  }
} // namespace

TEST(
  MacOsWorkerPool,
  DispatchesAskTheKernelOnlyOncePerRefreshPeriod
)
{
  moho::sim_Workers = 1;
  moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
  std::atomic<std::size_t> items{0};
  const auto body = [&items](const std::size_t begin, const std::size_t end) {
    items.fetch_add(end - begin, std::memory_order_relaxed);
  };
  const auto asyncBody = [](void* const context, const std::size_t begin, const std::size_t end) {
    static_cast<std::atomic<std::size_t>*>(context)->fetch_add(end - begin, std::memory_order_relaxed);
  };
  // Starts the worker, so every dispatch below takes a parallel path.
  pool.ParallelFor(4u, 1u, body);

  const int queriesPerRead = QueriesPerRead();
  ASSERT_GT(queriesPerRead, 0);

  const int before = gLogicalCpuQueries.load();
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i) {
    pool.ParallelFor(4u, 1u, body);
    ASSERT_TRUE(pool.StartAsync(4u, 1u, asyncBody, &items));
    pool.FinishAsync();
  }
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_EQ(items.load(), 4u + 1000u * 8u);

  // Reads by age are at least a refresh period apart.
  const auto periods = elapsed / std::chrono::nanoseconds(moho::CCpuBudget::kRefreshPeriodNs) + 1;
  EXPECT_LE(gLogicalCpuQueries.load() - before, queriesPerRead * periods);
}

TEST(
  MacOsWorkerPool,
  WithTheCacheOffEveryDispatchAsksTheKernel
)
{
  // Only its own CTest entry runs it, with the switch: macos_worker_pool_cpu_queries_uncached.
  ASSERT_TRUE(moho::CFG_HasProcessArg("/nocpucountcache"));
  moho::sim_Workers = 1;
  moho::user_Workers = 1;
  moho::CSimWorkerPool& sim = moho::CSimWorkerPool::Get();
  moho::CUserWorkerPool& user = moho::CUserWorkerPool::Get();
  const auto body = [](std::size_t, std::size_t) {};
  const auto asyncBody = [](void*, std::size_t, std::size_t) {};
  // Starts each pool's worker, so every dispatch below takes a parallel path.
  sim.ParallelFor(4u, 1u, body);
  user.ParallelFor(4u, 1u, body);
  const int queriesPerRead = QueriesPerRead();
  ASSERT_GT(queriesPerRead, 0);

  const auto queriesOf100 = [](const auto& dispatch) {
    const int before = gLogicalCpuQueries.load();
    for (int i = 0; i < 100; ++i) {
      dispatch();
    }
    return gLogicalCpuQueries.load() - before;
  };
  const auto simRun = [&] {
    sim.ParallelFor(4u, 1u, body);
  };
  const auto simAsync = [&] {
    ASSERT_TRUE(sim.StartAsync(4u, 1u, asyncBody, nullptr));
    sim.FinishAsync();
  };
  const auto userRun = [&] {
    user.ParallelFor(4u, 1u, body);
  };
  EXPECT_GE(queriesOf100(simRun), queriesPerRead * 100);
  EXPECT_GE(queriesOf100(simAsync), queriesPerRead * 100);
  EXPECT_GE(queriesOf100(userRun), queriesPerRead * 100);
}

TEST(
  MacOsWorkerPool,
  UserDispatchesAskTheKernelOnlyOncePerRefreshPeriod
)
{
  ASSERT_TRUE(moho::CUserWorkerPool::IsDispatcherThread());
  moho::user_Workers = 1;
  moho::CUserWorkerPool& pool = moho::CUserWorkerPool::Get();
  std::atomic<std::size_t> items{0};
  const auto body = [&items](const std::size_t begin, const std::size_t end) {
    items.fetch_add(end - begin, std::memory_order_relaxed);
  };
  // Starts the worker, so every dispatch below takes the parallel path.
  pool.ParallelFor(4u, 1u, body);
  const int queriesPerRead = QueriesPerRead();
  ASSERT_GT(queriesPerRead, 0);

  const int before = gLogicalCpuQueries.load();
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i) {
    pool.ParallelFor(4u, 1u, body);
  }
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_EQ(items.load(), 4u + 1000u * 4u);

  const auto periods = elapsed / std::chrono::nanoseconds(moho::CCpuBudget::kRefreshPeriodNs) + 1;
  EXPECT_LE(gLogicalCpuQueries.load() - before, queriesPerRead * periods);
}

TEST(
  MacOsWorkerPool,
  UserDispatchesSizeToTheCpusTheEngineSets
)
{
  if (std::thread::hardware_concurrency() < 3u) {
    GTEST_SKIP() << "needs three CPUs or more";
  }
  moho::user_Workers = 8;
  ASSERT_TRUE(moho::SetProcessCpus(0x3u));
  EXPECT_EQ(moho::CUserWorkerPool::ConfiguredWorkerCount(), 2u);
  ASSERT_TRUE(moho::SetProcessCpus(~std::uintptr_t{0}));
  EXPECT_GT(moho::CUserWorkerPool::ConfiguredWorkerCount(), 2u);
}

TEST(
  MacOsWorkerPool,
  TheAutomaticSimWorkerCountReadsTheCpusNow
)
{
  if (std::thread::hardware_concurrency() < 4u) {
    GTEST_SKIP() << "needs four CPUs or more";
  }
  moho::gSimDefaultWorkers = 4;
  (void)moho::ProcessCpuBudget().Refresh();
  // Changed past the engine's setter, within the budget's refresh period.
  ASSERT_TRUE(::SetProcessAffinityMask(::GetCurrentProcess(), 0x3u));
  moho::sim_Workers = -1;
  // Kept in sim_Workers: two CPUs leave none for workers.
  EXPECT_FALSE(moho::CSimWorkerPool::ParallelEnabled());
  // That read is the budget's answer too, so the pool's clamp sizes to the same two CPUs.
  EXPECT_EQ(moho::ProcessCpuBudget().UsableCpus(), 2u);

  ASSERT_TRUE(moho::SetProcessCpus(~std::uintptr_t{0}));
  moho::sim_Workers = -1;
  EXPECT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
}

TEST(
  MacOsWorkerPool,
  AMatchsLaunchArgumentsLeaveTheCacheOn
)
{
  // Only its own CTest entry runs it (macos_worker_pool_cpu_queries_launch_args), so no dispatch has read
  // the switch yet: a match's arguments arrive after the process started, and the switch is the process's.
  moho::CFG_SetLaunchArgs({"/nocpucountcache"});
  ASSERT_TRUE(moho::CFG_GetArgOption("/nocpucountcache", 0u, nullptr));
  moho::sim_Workers = 1;
  moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
  const auto body = [](std::size_t, std::size_t) {};
  pool.ParallelFor(4u, 1u, body);
  const int queriesPerRead = QueriesPerRead();
  ASSERT_GT(queriesPerRead, 0);

  const int before = gLogicalCpuQueries.load();
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i) {
    pool.ParallelFor(4u, 1u, body);
  }
  const auto periods =
    (std::chrono::steady_clock::now() - start) / std::chrono::nanoseconds(moho::CCpuBudget::kRefreshPeriodNs) + 1;
  EXPECT_LE(gLogicalCpuQueries.load() - before, queriesPerRead * periods);
  moho::CFG_SetLaunchArgs({});
}
