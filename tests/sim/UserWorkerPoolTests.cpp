// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the client's worker pool (moho/app/UserWorkerPool.h) runs every piece once, in
// its own job, however late a worker comes to it.
#include <array>
#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <thread>

#include <gtest/gtest.h>

#include "moho/app/UserWorkerPool.h"

namespace
{
  /**
   * The pieces of one job. A record outlives its job by some others, so a worker that comes too late is seen in it.
   */
  struct SRecord
  {
    std::size_t count = 0;
    std::array<std::atomic<int>, 7> runs{};

    [[nodiscard]] std::size_t Wrong() const
    {
      std::size_t wrong = 0;
      for (std::size_t index = 0; index < runs.size(); ++index) {
        wrong += runs[index].load() != (index < count ? 1 : 0);
      }
      return wrong;
    }
  };

  TEST(
    UserWorkerPool,
    EveryPieceRunsOnceInItsOwnJob
  )
  {
    ASSERT_TRUE(moho::CUserWorkerPool::IsDispatcherThread()); // else every job runs without workers
    moho::user_Workers = 3;
    if (moho::CUserWorkerPool::ConfiguredWorkerCount() == 0u) {
      GTEST_SKIP() << "no CPU for a worker";
    }

    std::array<SRecord, 16> records{};
    std::size_t wrong = 0;
    for (std::size_t job = 0; job < 30'000u; ++job) {
      if (job % 500u == 0u) {
        moho::user_Workers = 1 + static_cast<int>(job / 500u % 4u);
      }
      SRecord& record = records[job % records.size()];
      wrong += record.Wrong();
      record.count = 2u + job % 6u;
      for (std::atomic<int>& run : record.runs) {
        run.store(0);
      }
      moho::CUserWorkerPool::Get().ParallelFor(record.count, 1u, [&record](const std::size_t begin, std::size_t) {
        record.runs[begin].fetch_add(1);
      });
      wrong += record.Wrong();
    }
    for (const SRecord& record : records) {
      wrong += record.Wrong();
    }
    EXPECT_EQ(wrong, 0u);

    // Joins the workers, so that none runs while exit destroys the statics the test used first.
    moho::user_Workers = 0;
    moho::CUserWorkerPool::Get().ParallelFor(1u, 1u, [](std::size_t, std::size_t) {});
  }

  void Add(
    void* const context
  )
  {
    static_cast<std::atomic<int>*>(context)->fetch_add(1);
  }

  TEST(
    UserWorkerPool,
    ASideTaskRunsOnceBesideTheJobs
  )
  {
    moho::CUserWorkerPool& pool = moho::CUserWorkerPool::Get();
    moho::CUserSideTask task;
    pool.Finish(task); // nothing started

    std::size_t wrong = 0;
    for (int round = 0; round < 20'000; ++round) {
      if (round % 500 == 0) {
        moho::user_Workers = round / 500 % 4; // with none, Finish does the work
      }
      std::atomic<int> runs{0};
      std::atomic<std::size_t> pieces{0};
      pool.Start(task, Add, &runs);
      wrong += !task.Started();
      if (round % 3 != 0) {
        pool.ParallelFor(4u, 1u, [&pieces](std::size_t, std::size_t) {
          pieces.fetch_add(1);
        });
        wrong += pieces.load() != 4u;
      }
      if (round % 7 == 0) { // the workers go while the task waits or runs
        moho::user_Workers = (moho::user_Workers + 1) % 4;
        pool.ParallelFor(1u, 1u, [](std::size_t, std::size_t) {});
      }
      if (round % 5 == 0) {         // a second start waits for the first
        std::atomic<int> second{0}; // of its own: a worker may do it before the next line
        pool.Start(task, Add, &second);
        wrong += runs.load() != 1;
        pool.Finish(task);
        wrong += runs.load() != 1 || second.load() != 1;
        continue;
      }
      pool.Finish(task);
      wrong += runs.load() != 1 || task.Started();
      pool.Finish(task);
      wrong += runs.load() != 1;
    }
    EXPECT_EQ(wrong, 0u);

    moho::user_Workers = 0;
    pool.ParallelFor(1u, 1u, [](std::size_t, std::size_t) {});
  }

  TEST(
    UserWorkerPool,
    WhatASideTaskThrowsComesOutOfFinish
  )
  {
    moho::CUserWorkerPool& pool = moho::CUserWorkerPool::Get();
    const auto fail = [](void* const started) {
      static_cast<std::atomic<bool>*>(started)->store(true);
      throw std::runtime_error("side task");
    };
    for (const int workers : {0, 2}) {
      moho::user_Workers = workers;
      moho::CUserSideTask task;
      std::atomic<bool> started{false};
      pool.Start(task, fail, &started);
      while (moho::CUserWorkerPool::ConfiguredWorkerCount() > 0u && !started.load()) {
        std::this_thread::yield();
      }
      EXPECT_THROW(pool.Finish(task), std::runtime_error);
      EXPECT_FALSE(task.Started());
      pool.Finish(task);
    }

    moho::user_Workers = 0;
    pool.ParallelFor(1u, 1u, [](std::size_t, std::size_t) {});
  }
} // namespace
