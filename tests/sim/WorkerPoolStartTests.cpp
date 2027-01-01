// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: a worker pool that the system gives fewer threads than it asked for, or none,
// goes on with those it has: every piece runs once, nothing waits for a thread that isn't there, the pool says how
// many it has, and it asks again only when its setting changes or its threads made room for another.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/app/UserWorkerPool.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerPool.h"

namespace
{
  constexpr int kAsked = 3;

  class WorkerPoolStart : public testing::TestWithParam<int>
  {
  protected:
    void SetUp() override
    {
      Retire();
      moho::sim_Workers = kAsked;
      moho::lua_GcWorkers = kAsked;
      moho::user_Workers = kAsked;
      if (moho::CSimWorkerPool::Get().WantedWorkerCount() < 3u) {
        GTEST_SKIP() << "fewer than 3 CPUs";
      }
      moho::sim_WorkerStartLimit = GetParam();
    }

    void TearDown() override
    {
      moho::CSimJobStream::Get().Close();
      moho::sim_WorkerStartLimit = -1;
      Retire();
    }

    /**
     * No threads in any pool: each takes its setting, and its setting is 0.
     */
    static void Retire()
    {
      moho::sim_Workers = 0;
      moho::lua_GcWorkers = 0;
      moho::user_Workers = 0;
      EXPECT_TRUE(EachOnce(moho::CSimWorkerPool::Get(), 4u));
      EXPECT_TRUE(EachOnce(moho::CSimWorkerPool::GetCollector(), 4u));
      EXPECT_TRUE(EachOnce(moho::CUserWorkerPool::Get(), 4u));
    }

    template <class Pool>
    static bool EachOnce(
      Pool& pool,
      const std::size_t count
    )
    {
      std::vector<std::atomic<int>> runs(count);
      pool.ParallelFor(count, 1u, [&runs](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          runs[index].fetch_add(1);
        }
      });
      return std::all_of(runs.begin(), runs.end(), [](const std::atomic<int>& run) {
        return run.load() == 1;
      });
    }

    [[nodiscard]] static unsigned int Given()
    {
      return static_cast<unsigned int>(std::min(GetParam(), kAsked));
    }
  };

  TEST_P(
    WorkerPoolStart,
    RunsEveryPieceOnceAndSaysWhatItHas
  )
  {
    for (moho::CSimWorkerPool* const pool : {&moho::CSimWorkerPool::Get(), &moho::CSimWorkerPool::GetCollector()}) {
      EXPECT_EQ(pool->WantedWorkerCount(), 3u); // nothing was asked of the system yet
      for (int job = 0; job < 200; ++job) {
        ASSERT_TRUE(EachOnce(*pool, 1u + static_cast<std::size_t>(job) % 37u));
      }
      EXPECT_EQ(pool->WorkerCount(), Given());
      EXPECT_EQ(pool->WantedWorkerCount(), Given());
    }
    for (int job = 0; job < 200; ++job) {
      ASSERT_TRUE(EachOnce(moho::CUserWorkerPool::Get(), 1u + static_cast<std::size_t>(job) % 37u));
    }
  }

  TEST_P(
    WorkerPoolStart,
    AsksAgainOnlyWhenItsSettingChanges
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    ASSERT_TRUE(EachOnce(pool, 64u));
    moho::sim_WorkerStartLimit = -1;
    ASSERT_TRUE(EachOnce(pool, 64u));
    EXPECT_EQ(pool.WorkerCount(), Given());

    moho::sim_Workers = 2;
    EXPECT_EQ(pool.WantedWorkerCount(), 2u);
    ASSERT_TRUE(EachOnce(pool, 64u));
    EXPECT_EQ(pool.WorkerCount(), 2u);
  }

  TEST_P(
    WorkerPoolStart,
    GivesItsThreadsUpAndAsksAgain
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    ASSERT_TRUE(EachOnce(pool, 64u));
    EXPECT_EQ(moho::CSimWorkerPool::GiveUpThreads(), Given() > 0u);
    EXPECT_FALSE(moho::CSimWorkerPool::GiveUpThreads());
    EXPECT_EQ(pool.WorkerCount(), 0u);
    ASSERT_TRUE(EachOnce(pool, 64u)); // the next game's jobs, or the next of this one
    EXPECT_EQ(pool.WorkerCount(), Given());

    std::atomic<int> refused{0};
    pool.ParallelFor(32u, 1u, [&refused](std::size_t, std::size_t) {
      refused.fetch_add(moho::CSimWorkerPool::GiveUpThreads() ? 0 : 1); // a job never ends its own workers
    });
    EXPECT_EQ(refused.load(), 32);
    EXPECT_EQ(pool.WorkerCount(), Given());
  }

  /**
   * As the replay's keyframe files do: their thread is asked for while the sim's jobs go on.
   */
  TEST_P(
    WorkerPoolStart,
    AnotherThreadTakesTheWorkersWhileJobsRun
  )
  {
    // One pool at a time: the other has no threads then, so what was given up is this one's.
    for (moho::CSimWorkerPool* const each : {&moho::CSimWorkerPool::Get(), &moho::CSimWorkerPool::GetCollector()}) {
      moho::CSimWorkerPool& pool = *each;
      (void)moho::CSimWorkerPool::GiveUpThreads();
      std::atomic<bool> stop{false};
      std::atomic<int> given{0};
      std::thread other([&stop, &given] {
        while (!stop.load()) {
          given.fetch_add(moho::CSimWorkerPool::GiveUpThreads() ? 1 : 0);
          std::this_thread::yield();
        }
      });
      // On a busy PC the other thread may take a while to come in between.
      for (int round = 0; round < 400 || (given.load() == 0 && Given() > 0u && round < 200000); ++round) {
        EXPECT_TRUE(EachOnce(pool, 64u));
        std::array<std::atomic<int>, 64> runs{};
        const auto count = [](void* const context, const std::size_t begin, const std::size_t end) {
          for (std::size_t index = begin; index < end; ++index) {
            (*static_cast<std::array<std::atomic<int>, 64>*>(context))[index].fetch_add(1);
          }
        };
        (void)pool.StartAsync(runs.size(), 1u, count, &runs);
        pool.FinishAsync();
        EXPECT_TRUE(std::ranges::all_of(runs, [](const std::atomic<int>& times) {
          return times.load() == 1;
        }));
      }
      stop.store(true);
      other.join();
      EXPECT_EQ(given.load() > 0, Given() > 0u);
    }
  }

  TEST_P(
    WorkerPoolStart,
    AThreadTheGameNeedsTakesTheWorkersPlace
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    ASSERT_TRUE(EachOnce(pool, 64u));
    int calls = 0;
    const auto refuse = [&calls](const int times) {
      if (++calls <= times) {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
      }
    };
    moho::CSimWorkerPool::StartNeededThread(moho::ENeededThread::Sim, [&refuse] {
      refuse(0);
    });
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(pool.WorkerCount(), Given());

    calls = 0;
    if (Given() > 0u) {
      EXPECT_NO_THROW(moho::CSimWorkerPool::StartNeededThread(moho::ENeededThread::Sim, [&refuse] {
        refuse(1);
      }));
      EXPECT_EQ(calls, 2);
      EXPECT_EQ(pool.WorkerCount(), 0u);
      ASSERT_TRUE(EachOnce(pool, 64u));
      calls = 0;
    }
    EXPECT_THROW(
      moho::CSimWorkerPool::StartNeededThread(
        moho::ENeededThread::Sim,
        [&refuse] {
      refuse(2);
    }
      ),
      std::system_error
    );
    EXPECT_EQ(calls, Given() > 0u ? 2 : 1);
    EXPECT_TRUE(EachOnce(pool, 64u));

    // The switch refuses the thread it names, whatever the workers gave up, and no other.
    calls = 0;
    moho::sim_RefuseNeededThread = static_cast<int>(moho::ENeededThread::Beats);
    EXPECT_THROW(
      moho::CSimWorkerPool::StartNeededThread(
        moho::ENeededThread::Beats,
        [&refuse] {
      refuse(0);
    }
      ),
      std::system_error
    );
    EXPECT_EQ(calls, 0);
    EXPECT_NO_THROW(moho::CSimWorkerPool::StartNeededThread(moho::ENeededThread::Sim, [&refuse] {
      refuse(0);
    }));
    EXPECT_EQ(calls, 1);
    moho::sim_RefuseNeededThread = 0;
  }

  TEST_P(
    WorkerPoolStart,
    TellsWhatWasAskedFromWhatItGot
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    EXPECT_FALSE(pool.CountIsKnown());
    ASSERT_TRUE(EachOnce(pool, 64u));
    EXPECT_TRUE(pool.CountIsKnown());
    EXPECT_EQ(pool.AskedWorkerCount(), 3u);
    EXPECT_EQ(pool.WantedWorkerCount(), Given());
    moho::sim_Workers = 2;
    EXPECT_FALSE(pool.CountIsKnown());
    moho::sim_Workers = 0;
    ASSERT_TRUE(EachOnce(pool, 4u));
    EXPECT_TRUE(pool.CountIsKnown());
  }

  TEST_P(
    WorkerPoolStart,
    AsyncJobsAndNestedJobsEnd
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    ASSERT_TRUE(EachOnce(pool, 64u)); // a new setting is taken here, not by the two calls that don't wait
    for (int job = 0; job < 50; ++job) {
      std::array<std::atomic<int>, 40> runs{};
      const bool later =
        pool.StartAsync(runs.size(), 1u, [](void* const context, const std::size_t begin, std::size_t) {
        (*static_cast<std::array<std::atomic<int>, 40>*>(context))[begin].fetch_add(1);
      }, &runs);
      EXPECT_EQ(later, Given() > 0u);
      pool.FinishAsync();
      EXPECT_TRUE(std::all_of(runs.begin(), runs.end(), [](const std::atomic<int>& run) {
        return run.load() == 1;
      }));

      std::atomic<int> inner{0};
      pool.ParallelFor(8u, 1u, [&](std::size_t, std::size_t) {
        pool.ParallelFor(4u, 1u, [&inner](std::size_t, std::size_t) {
          inner.fetch_add(1);
        });
      });
      EXPECT_EQ(inner.load(), 32);
    }

    static std::atomic<int> sHelped{0}; // a helper may come after the job's end
    EXPECT_EQ(
      pool.StartHelpers(
        [](void*, std::size_t, std::size_t) {
      sHelped.fetch_add(1);
    }, nullptr, 7u
      ),
      Given() > 0u
    );
    pool.FinishAsync();
    EXPECT_TRUE(EachOnce(pool, 64u));
  }

  TEST_P(
    WorkerPoolStart,
    AnErrorInAPieceReachesTheCallerAndThePoolGoesOn
  )
  {
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    EXPECT_THROW(
      pool.ParallelFor(
        16u,
        1u,
        [](const std::size_t begin, std::size_t) {
      if (begin == 5u) {
        throw std::runtime_error("piece 5");
      }
    }
      ),
      std::runtime_error
    );
    EXPECT_TRUE(EachOnce(pool, 64u));
  }

  TEST_P(
    WorkerPoolStart,
    TheJobStreamFinishesItsJobs
  )
  {
    ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
    moho::CSimJobStream& stream = moho::CSimJobStream::Get();
    std::array<std::atomic<int>, 500> runs{};
    for (int beat = 0; beat < 5; ++beat) {
      std::vector<std::int32_t> tickets;
      for (std::atomic<int>& run : runs) {
        tickets.push_back(stream.Enqueue([](void* const context) {
          static_cast<std::atomic<int>*>(context)->fetch_add(1);
        }, &run));
      }
      stream.Finish(tickets[250]);
      EXPECT_EQ(runs[250].load(), beat + 1);
      stream.FinishAll();
      stream.Close();
    }
    EXPECT_TRUE(std::all_of(runs.begin(), runs.end(), [](const std::atomic<int>& run) {
      return run.load() == 5;
    }));
  }

  /**
   * What a parallel phase does: every piece writes its own places only, and the caller then takes them in order.
   * Rounding makes the sum depend on where the pieces begin and end, and on the order they are taken in.
   */
  [[nodiscard]] std::uint32_t PhaseResult(
    moho::CSimWorkerPool& pool,
    const std::size_t count,
    const std::size_t grain
  )
  {
    std::vector<float> sums(count / grain + 1u, 0.0f);
    pool.ParallelFor(count, grain, [&](const std::size_t begin, const std::size_t end) {
      float sum = 0.0f;
      for (std::size_t index = begin; index < end; ++index) {
        sum += 1.0f / (static_cast<float>(index) * 1.7f + 0.3f);
      }
      sums[begin / grain] = sum;
    });
    float all = 0.0f;
    for (const float sum : sums) {
      all = all * 1.0001f + sum;
    }
    return std::bit_cast<std::uint32_t>(all);
  }

  struct SHelpers
  {
    int sim; // what each pool asks for
    int collectors;
    int simGiven; // the threads the system gives it at most
    int collectorsGiven;
  };

  class WorkerPoolCounts : public WorkerPoolStart
  {
  protected:
    /**
     * Both pools get their threads, each with its own limit.
     */
    void Begin(
      const SHelpers& helpers
    )
    {
      Retire();
      moho::sim_Workers = helpers.sim;
      moho::lua_GcWorkers = helpers.collectors;
      moho::sim_WorkerStartLimit = helpers.simGiven;
      ASSERT_TRUE(EachOnce(moho::CSimWorkerPool::Get(), 64u));
      moho::sim_WorkerStartLimit = helpers.collectorsGiven;
      ASSERT_TRUE(EachOnce(moho::CSimWorkerPool::GetCollector(), 64u));
      EXPECT_EQ(
        moho::CSimWorkerPool::Get().WorkerCount(), static_cast<unsigned int>(std::min(helpers.sim, helpers.simGiven))
      );
      EXPECT_EQ(
        moho::CSimWorkerPool::GetCollector().WorkerCount(),
        static_cast<unsigned int>(std::min(helpers.collectors, helpers.collectorsGiven))
      );
    }

    void TearDown() override
    {
      moho::sim_WorkerJobDelayUs = 0;
      WorkerPoolStart::TearDown();
    }
  };

  /**
   * Asked for in full, or given only in part, in one pool or both; the two counts need not be the same.
   */
  TEST_P(
    WorkerPoolCounts,
    AnyNumberOfHelpersInEitherPoolGivesTheSerialResult
  )
  {
    constexpr std::size_t kCounts[] = {1u, 63u, 64u, 65u, 1000u, 4099u};
    Begin({0, 0, 0, 0});
    std::vector<std::uint32_t> serial;
    for (const std::size_t count : kCounts) {
      serial.push_back(PhaseResult(moho::CSimWorkerPool::Get(), count, 16u));
    }
    moho::sim_WorkerJobDelayUs = GetParam(); // the helpers come late, so other pieces fall to the caller
    for (const SHelpers& helpers :
         {SHelpers{2, 2, 9, 9},
          SHelpers{3, 3, 9, 9},
          SHelpers{1, 3, 9, 9},
          SHelpers{3, 1, 9, 9},
          SHelpers{0, 3, 9, 9},
          SHelpers{3, 0, 9, 9},
          SHelpers{3, 3, 2, 1},
          SHelpers{3, 3, 1, 2},
          SHelpers{3, 3, 0, 2},
          SHelpers{2, 3, 2, 0},
          SHelpers{3, 3, 0, 0}}) {
      SCOPED_TRACE(
        "sim " + std::to_string(helpers.sim) + " given " + std::to_string(helpers.simGiven) + ", collectors " +
        std::to_string(helpers.collectors) + " given " + std::to_string(helpers.collectorsGiven)
      );
      Begin(helpers);
      for (int round = 0; round < 20; ++round) {
        for (std::size_t i = 0; i < serial.size(); ++i) {
          ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::Get(), kCounts[i], 16u), serial[i]) << kCounts[i];
          ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::GetCollector(), kCounts[i], 16u), serial[i]) << kCounts[i];
        }
      }
    }
  }

  /**
   * The pools end and start again within one program, as between two games, each time with other counts.
   */
  TEST_P(
    WorkerPoolCounts,
    ThePoolsStartAgainAsOftenAsTheirSettingsChange
  )
  {
    Begin({0, 0, 0, 0});
    const std::uint32_t serial = PhaseResult(moho::CSimWorkerPool::Get(), 1000u, 16u);
    for (int round = 0; round < 40; ++round) {
      const SHelpers helpers{round % 4, (round / 2) % 4, (round * 7) % 5, (round * 3) % 5};
      SCOPED_TRACE("round " + std::to_string(round));
      Begin(helpers);
      ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::Get(), 1000u, 16u), serial);
      ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::GetCollector(), 1000u, 16u), serial);
      if (round % 3 == 0) {
        (void)moho::CSimWorkerPool::GiveUpThreads();
        ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::Get(), 1000u, 16u), serial);
        ASSERT_EQ(PhaseResult(moho::CSimWorkerPool::GetCollector(), 1000u, 16u), serial);
      }
    }
  }

  INSTANTIATE_TEST_SUITE_P(Limits, WorkerPoolStart, testing::Values(0, 1, 2, 3));
  INSTANTIATE_TEST_SUITE_P(Delays, WorkerPoolCounts, testing::Values(0, 20)); // us a helper waits for each piece
} // namespace
