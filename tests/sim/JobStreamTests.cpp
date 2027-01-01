// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sim job stream (moho/sim/SimJobStream.h) with the pool's one worker: FinishAll runs the jobs no worker has
// claimed on the thread that asks for them while the worker still runs an older one, and then waits only for what the
// worker runs; every job runs once, wherever it runs. Close waits for the jobs only, not for a worker to leave.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include <gtest/gtest.h>

#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"

namespace moho
{
  extern int sim_JobStreamPublishBatch; // SimJobStream.cpp's console variables
  extern bool sim_JobStreamFinishAllSteal;
} // namespace moho

namespace
{
  using Clock = std::chrono::steady_clock;
  constexpr auto kPatience = std::chrono::seconds(5);

  /**
   * One worker, and each job shown to it as it is queued: the first job queued is the worker's at once.
   */
  moho::CSimJobStream& OneWorkerStream()
  {
    moho::sim_Workers = 1;
    moho::sim_JobStreamPublishBatch = 1;
    moho::sim_JobStreamFinishAllSteal = true;
    EXPECT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
    moho::CSimWorkerPool::Get().ParallelFor(2u, 1u, [](std::size_t, std::size_t) {}); // the pool resizes here
    EXPECT_EQ(moho::CSimWorkerPool::Get().WorkerCount(), 1u);
    return moho::CSimJobStream::Get();
  }

  /**
   * The first job holds the pool's one worker until every job queued behind it has run elsewhere, kPatience at most.
   * A FinishAll that waits for the oldest job before it runs the rest waits out that patience, and runs the others
   * only after it.
   */
  struct SHeldWorker
  {
    static constexpr int kJobs = 64;

    struct SJob
    {
      SHeldWorker* test = nullptr;
      std::atomic<int> runs{0};
      std::atomic<bool> onAsker{false};

      void Record()
      {
        onAsker.store(std::this_thread::get_id() == test->asker);
        runs.fetch_add(1);
      }
    };

    std::thread::id asker = std::this_thread::get_id();
    SJob jobs[kJobs];
    std::atomic<bool> heldStarted{false};
    std::atomic<int> othersDone{0};
    std::atomic<bool> heldSawOthers{false};

    SHeldWorker()
    {
      for (SJob& job : jobs) {
        job.test = this;
      }
    }

    static void Held(
      void* const context
    )
    {
      SJob& job = *static_cast<SJob*>(context);
      SHeldWorker& test = *job.test;
      test.heldStarted.store(true);
      const auto until = Clock::now() + kPatience;
      while (test.othersDone.load() < kJobs - 1 && Clock::now() < until) {
        std::this_thread::yield();
      }
      test.heldSawOthers.store(test.othersDone.load() == kJobs - 1);
      job.Record();
    }

    static void Other(
      void* const context
    )
    {
      SJob& job = *static_cast<SJob*>(context);
      job.Record();
      job.test->othersDone.fetch_add(1);
    }

    [[nodiscard]] bool WaitForHeldStart() const
    {
      const auto until = Clock::now() + kPatience;
      while (!heldStarted.load()) {
        if (Clock::now() >= until) {
          return false;
        }
        std::this_thread::yield();
      }
      return true;
    }
  };
} // namespace

TEST(
  SimJobStream,
  FinishAllRunsTheUnclaimedJobsWhileTheWorkerRunsAnOlderOne
)
{
  moho::CSimJobStream& stream = OneWorkerStream();
  SHeldWorker test;
  EXPECT_NE(stream.Enqueue(&SHeldWorker::Held, &test.jobs[0]), moho::CSimJobStream::kRanInline);
  // No ASSERT: the jobs live in `test`, so the stream has to finish them before this returns.
  EXPECT_TRUE(test.WaitForHeldStart()) << "the worker did not take the first job";
  for (int index = 1; index < SHeldWorker::kJobs; ++index) {
    EXPECT_NE(stream.Enqueue(&SHeldWorker::Other, &test.jobs[index]), moho::CSimJobStream::kRanInline);
  }

  const auto start = Clock::now();
  stream.FinishAll();
  const auto took = Clock::now() - start;
  EXPECT_TRUE(test.heldSawOthers.load()) << "the held job gave up waiting for the others";
  EXPECT_LT(took, kPatience);
  EXPECT_EQ(test.jobs[0].runs.load(), 1);
  EXPECT_FALSE(test.jobs[0].onAsker.load());
  for (int index = 1; index < SHeldWorker::kJobs; ++index) {
    EXPECT_EQ(test.jobs[index].runs.load(), 1) << "job " << index;
    EXPECT_TRUE(test.jobs[index].onAsker.load()) << "job " << index << " ran on the held worker";
  }
  EXPECT_TRUE(stream.IsOpen()); // FinishAll keeps the stream open
  stream.Close();
  EXPECT_FALSE(stream.IsOpen());
}

/**
 * Rounds of jobs of a few microseconds each, some finished on their own as a pose reader does (Finish). A round ends
 * with FinishAll, the stream kept open; every fourth instead with Close while its jobs are pending, as the end of task
 * stage A closes it, and the next round opens the stream again with the switch flipped, so that both of FinishAll's
 * orders run. Every job runs once, before its round ends.
 */
TEST(
  SimJobStream,
  EveryJobRunsOnceWithFinishFinishAllAndCloseAmongTheJobs
)
{
  constexpr int kRounds = 40;
  constexpr int kRoundJobs = 300;
  std::atomic<int> runs[kRoundJobs]{};
  const auto work = [](void* const context) {
    const auto until = Clock::now() + std::chrono::microseconds(5);
    while (Clock::now() < until) {}
    static_cast<std::atomic<int>*>(context)->fetch_add(1);
  };

  moho::CSimJobStream& stream = OneWorkerStream();
  const std::uint64_t stolenBefore = stream.Stats().mStolen;
  std::int32_t tickets[kRoundJobs]{};
  for (int round = 0; round < kRounds; ++round) {
    const bool steals = moho::sim_JobStreamFinishAllSteal; // as the stream read it when it opened
    const bool closes = round % 4 == 3;
    for (std::atomic<int>& count : runs) {
      count.store(0);
    }
    for (int index = 0; index < kRoundJobs; ++index) {
      tickets[index] = stream.Enqueue(work, &runs[index]);
      if (index % 37 == 36) {
        stream.Finish(tickets[index - 20]);
        EXPECT_EQ(runs[index - 20].load(), 1) << "round " << round << ", job " << index - 20;
      }
    }
    if (closes) {
      stream.Close();
    } else {
      stream.FinishAll();
    }
    int missed = 0;
    for (const std::atomic<int>& count : runs) {
      missed += count.load() == 1 ? 0 : 1;
    }
    EXPECT_EQ(missed, 0) << "round " << round << (steals ? "" : ", switch off") << (closes ? ", closed" : "");
    if (closes) {
      moho::sim_JobStreamFinishAllSteal = !steals; // the next round's first Enqueue opens the stream again
    }
  }
  stream.Close();
  moho::sim_JobStreamFinishAllSteal = true;
  // The asking thread ran some of them itself.
  EXPECT_GT(stream.Stats().mStolen, stolenBefore);
}

/**
 * A worker that is about to claim a job and loses its core: Close runs the job itself and returns, and the worker, back
 * after the round was closed, runs nothing.
 */
TEST(
  SimJobStream,
  CloseDoesNotWaitForAWorkerThatRunsNoJob
)
{
  moho::CSimJobStream& stream = OneWorkerStream();
  moho::sim_WorkerJobDelayUs = 1'000'000; // before each piece of a pool's job, and before each claim here
  stream.Warm();
  ASSERT_TRUE(stream.IsOpen());
  std::this_thread::sleep_for(std::chrono::milliseconds(1200)); // the worker is in the stream and finds no job
  std::atomic<int> runs[8]{};
  for (std::atomic<int>& run : runs) {
    EXPECT_NE(
      stream.Enqueue(
        [](void* const context) {
      static_cast<std::atomic<int>*>(context)->fetch_add(1);
    }, &run
      ),
      moho::CSimJobStream::kRanInline
    );
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(100)); // it has seen the jobs, and is 0.9 s away from its claim
  const auto start = Clock::now();
  stream.Close();
  EXPECT_LT(Clock::now() - start, std::chrono::milliseconds(500));
  moho::sim_WorkerJobDelayUs = 0;
  std::this_thread::sleep_for(std::chrono::seconds(1));
  for (const std::atomic<int>& run : runs) {
    EXPECT_EQ(run.load(), 1);
  }
}

/**
 * Many short rounds with workers that come late: every job runs once and in its own round. The jobs' data is on this
 * stack, so a worker that ran one of a closed round would count in the next.
 */
TEST(
  SimJobStream,
  LateWorkersStayOutOfTheRoundsAfterTheirs
)
{
  struct SRun
  {
    std::atomic<std::uint32_t> sum{0};
    std::uint32_t add = 0;
  };
  moho::CSimJobStream& stream = OneWorkerStream();
  moho::sim_Workers = 3;
  moho::CSimWorkerPool::Get().ParallelFor(8u, 1u, [](std::size_t, std::size_t) {});
  int wrong = 0;
  for (std::uint32_t round = 1; round <= 40'000u; ++round) {
    moho::sim_WorkerJobDelayUs = static_cast<int>(round % 3u);
    SRun runs[6];
    const std::uint32_t count = 1u + round % 6u;
    for (std::uint32_t index = 0; index < count; ++index) {
      runs[index].add = round;
      (void)stream.Enqueue([](void* const context) {
        SRun& run = *static_cast<SRun*>(context);
        run.sum.fetch_add(run.add, std::memory_order_relaxed);
      }, &runs[index]);
    }
    stream.Close();
    for (std::uint32_t index = 0; index < 6u; ++index) {
      wrong += runs[index].sum.load() != (index < count ? round : 0u);
    }
  }
  moho::sim_WorkerJobDelayUs = 0;
  EXPECT_EQ(wrong, 0);
}
