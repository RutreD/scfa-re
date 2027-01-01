// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The server's view threads (remote/ViewJobs.h) when the system gives fewer than asked for, or none: every job of a
// batch runs once, on those there are or on the caller.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <utility>

#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimWorkerPool.h"
#include "remote/ViewJobs.h"

TEST(
  ViewJobs,
  GoesOnWithTheThreadsTheSystemGives
)
{
  for (int given = 0; given <= 4; ++given) {
    SCOPED_TRACE(given);
    moho::sim_WorkerStartLimit = given;
    scfa::remote::CViewJobs jobs(3u);
    moho::sim_WorkerStartLimit = -1;
    ASSERT_EQ(jobs.Threads(), static_cast<std::size_t>(std::min(given, 3)));
    for (int batch = 0; batch < 100; ++batch) {
      std::array<std::atomic<int>, 30> runs{};
      std::atomic<int> asWorker = 0;
      moho::tIsSimThread = true; // the server starts them on the sim's thread
      jobs.Start(runs.size(), [&runs, &asWorker](const std::size_t index) {
        runs[index].fetch_add(1);
        // A job that counts as the sim's thread could take a number from the sim's list (moho/sim/SimBlockLane.h).
        asWorker.fetch_add(moho::IsSimWorkerThread() && !moho::IsSimThread() ? 1 : 0);
      });
      jobs.Wait();
      ASSERT_TRUE(std::ranges::all_of(runs, [](const std::atomic<int>& run) {
        return run.load() == 1;
      }));
      ASSERT_EQ(asWorker.load(), 30);
      ASSERT_FALSE(moho::IsSimWorkerThread());
      ASSERT_TRUE(std::exchange(moho::tIsSimThread, false));
    }
  }
}

TEST(
  ViewJobs,
  GivesTheThreadItsRoleBackWhenAJobThrows
)
{
  moho::sim_WorkerStartLimit = 0;
  scfa::remote::CViewJobs jobs(3u);
  moho::sim_WorkerStartLimit = -1;
  moho::tIsSimThread = true;
  const auto start = [&jobs] {
    jobs.Start(1u, [](std::size_t) {
      throw std::runtime_error("a job's");
    });
  };
  EXPECT_THROW(start(), std::runtime_error);
  EXPECT_FALSE(moho::IsSimWorkerThread());
  EXPECT_TRUE(std::exchange(moho::tIsSimThread, false));
}
