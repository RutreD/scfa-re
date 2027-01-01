// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// sim_WorkerOrderCheck (moho/sim/SimWorkerOrder.h): the pieces of a parallel phase and the jobs of the stream run once
// each, on the dispatching thread, in an order that is changed and repeatable; a body that depends on the order is
// caught, one that does not gives the serial result, and an error still reaches the caller.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimWorkerOrder.h"
#include "moho/sim/SimWorkerPool.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  extern int sim_JobStreamPublishBatch; // SimJobStream.cpp's console variable
} // namespace moho

namespace
{
  constexpr std::size_t kItems = 103u; // no multiple of the grain: the last piece is short
  constexpr std::size_t kGrain = 4u;
  constexpr std::size_t kPieces = (kItems + kGrain - 1u) / kGrain;

  class WorkerOrder : public testing::Test
  {
  protected:
    /**
     * The first line makes the log. Made on a worker, ThreadSanitizer reports it: it cannot see std::call_once, which
     * is in the C++ library.
     */
    static void SetUpTestSuite()
    {
      scfa::Logf("worker order tests\n");
    }

    void SetUp() override
    {
      moho::sim_WorkerOrderCheck = 0;
      moho::sim_JobStreamPublishBatch = 4;
      moho::sim_Workers = 2;
      ASSERT_TRUE(moho::CSimWorkerPool::ParallelEnabled());
      // A dispatch takes the count; without a worker every phase would take its serial path.
      moho::CSimWorkerPool::Get().ParallelFor(4u, 1u, [](std::size_t, std::size_t) {});
      if (moho::CSimWorkerPool::Get().WorkerCount() == 0u) {
        GTEST_SKIP() << "no CPU for a worker";
      }
    }

    void TearDown() override
    {
      moho::sim_WorkerOrderCheck = 0;
    }
  };

  /**
   * What one dispatch did: the pieces in the order they ran, how often each item ran, and on how many other threads.
   */
  struct SSeen
  {
    std::vector<std::size_t> pieces;
    std::vector<int> runs = std::vector<int>(kItems);
    int elsewhere = 0;
    std::thread::id caller = std::this_thread::get_id();

    static void Body(
      void* const context,
      const std::size_t begin,
      const std::size_t end
    )
    {
      SSeen& seen = *static_cast<SSeen*>(context);
      seen.pieces.push_back(begin / kGrain);
      seen.elsewhere += std::this_thread::get_id() != seen.caller ? 1 : 0;
      for (std::size_t item = begin; item < end; ++item) {
        ++seen.runs[item];
      }
    }

    void ExpectEachOnce() const
    {
      EXPECT_EQ(pieces.size(), kPieces);
      EXPECT_EQ(elsewhere, 0);
      EXPECT_TRUE(std::ranges::all_of(runs, [](const int count) {
        return count == 1;
      }));
    }
  };

  [[nodiscard]] std::vector<std::size_t> OrderOfRun(
    const int value
  )
  {
    moho::sim_WorkerOrderCheck = value;
    SSeen seen;
    moho::CSimWorkerPool::Get().Run(kItems, kGrain, &SSeen::Body, &seen);
    seen.ExpectEachOnce();
    return seen.pieces;
  }

  /**
   * A phase that breaks the contract: each item mixes into one value they all share.
   */
  [[nodiscard]] std::uint64_t OrderDependent()
  {
    std::uint64_t mixed = 1u;
    moho::CSimWorkerPool::Get().ParallelFor(kItems, kGrain, [&mixed](const std::size_t begin, const std::size_t end) {
      for (std::size_t item = begin; item < end; ++item) {
        mixed = mixed * 1099511628211ull + item;
      }
    });
    return mixed;
  }

  /**
   * The same work by the contract: each item writes its own slot, the caller mixes them in item order.
   */
  [[nodiscard]] std::uint64_t OrderFree()
  {
    std::vector<std::uint64_t> own(kItems);
    moho::CSimWorkerPool::Get().ParallelFor(kItems, kGrain, [&own](const std::size_t begin, const std::size_t end) {
      for (std::size_t item = begin; item < end; ++item) {
        own[item] = item * item;
      }
    });
    std::uint64_t mixed = 1u;
    for (const std::uint64_t value : own) {
      mixed = mixed * 1099511628211ull + value;
    }
    return mixed;
  }

  struct SStreamJob
  {
    std::vector<int>* order = nullptr;
    int number = 0;
    bool fails = false;

    static void Body(
      void* const context
    )
    {
      const SStreamJob& job = *static_cast<SStreamJob*>(context);
      job.order->push_back(job.number);
      if (job.fails) {
        throw std::runtime_error("job " + std::to_string(job.number));
      }
    }
  };

  struct SStreamRun
  {
    std::vector<int> order;
    std::vector<SStreamJob> jobs;
    std::vector<std::int32_t> tickets;

    explicit SStreamRun(
      const int value,
      const int count
    )
      : jobs(static_cast<std::size_t>(count))
    {
      moho::sim_WorkerOrderCheck = value;
      for (int number = 0; number < count; ++number) {
        jobs[static_cast<std::size_t>(number)] = {&order, number};
      }
    }

    void Queue()
    {
      for (SStreamJob& job : jobs) {
        tickets.push_back(moho::CSimJobStream::Get().Enqueue(&SStreamJob::Body, &job));
        EXPECT_NE(tickets.back(), moho::CSimJobStream::kRanInline);
      }
    }
  };
} // namespace

TEST_F(
  WorkerOrder,
  EachPieceRunsOnceHereInAnotherOrder
)
{
  std::vector<std::size_t> reversed;
  for (std::size_t piece = kPieces; piece > 0u; --piece) {
    reversed.push_back(piece - 1u);
  }
  EXPECT_EQ(OrderOfRun(1), reversed);
  for (int value = 2; value < 12; ++value) {
    const std::vector<std::size_t> order = OrderOfRun(value);
    EXPECT_FALSE(std::ranges::is_sorted(order)) << value;
    EXPECT_NE(order, reversed) << value;
  }
}

TEST_F(
  WorkerOrder,
  TheSameValueGivesTheSameOrders
)
{
  const std::vector<std::vector<std::size_t>> first{OrderOfRun(7), OrderOfRun(7), OrderOfRun(7)};
  EXPECT_NE(first[0], first[1]); // dispatches differ from one another
  EXPECT_NE(OrderOfRun(8), first[0]);
  std::vector<std::vector<std::size_t>> second;
  for (int run = 0; run < 3; ++run) {
    second.push_back(OrderOfRun(7));
    (void)OrderFree(); // another phase in between shifts nothing
  }
  EXPECT_EQ(first, second);
}

TEST_F(
  WorkerOrder,
  ABodyThatDependsOnTheOrderIsCaught
)
{
  moho::sim_Workers = 0;
  const std::uint64_t serialDependent = OrderDependent();
  const std::uint64_t serialFree = OrderFree();
  moho::sim_Workers = 2;
  for (int value = 1; value < 12; ++value) {
    moho::sim_WorkerOrderCheck = value;
    EXPECT_NE(OrderDependent(), serialDependent) << value;
    EXPECT_EQ(OrderFree(), serialFree) << value;
  }
  moho::sim_WorkerOrderCheck = 0;
  EXPECT_EQ(OrderFree(), serialFree);
}

TEST_F(
  WorkerOrder,
  AnOpenDispatchRunsEarlyOrLate
)
{
  for (int value = 1; value < 8; ++value) {
    moho::sim_WorkerOrderCheck = value;
    SSeen seen;
    moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
    ASSERT_TRUE(pool.StartAsync(kItems, kGrain, &SSeen::Body, &seen));
    EXPECT_EQ(seen.pieces.size(), value % 2 != 0 ? kPieces : 0u) << value;

    // A phase inside the open dispatch keeps its serial path, as without the switch.
    SSeen nested;
    pool.Run(kItems, kGrain, &SSeen::Body, &nested);
    nested.ExpectEachOnce();
    EXPECT_TRUE(std::ranges::is_sorted(nested.pieces));

    pool.FinishAsync();
    seen.ExpectEachOnce();
    EXPECT_FALSE(std::ranges::is_sorted(seen.pieces)) << value;
    pool.FinishAsync(); // nothing pending
    EXPECT_EQ(seen.pieces.size(), kPieces);
  }
}

TEST_F(
  WorkerOrder,
  AnErrorArrivesAfterEveryPieceRan
)
{
  moho::CSimWorkerPool& pool = moho::CSimWorkerPool::Get();
  for (const int value : {1, 2, 3}) {
    moho::sim_WorkerOrderCheck = value;
    std::size_t ran = 0;
    auto body = [&ran](const std::size_t begin, std::size_t) {
      ++ran;
      if (begin == 5u) {
        throw std::runtime_error("piece 5");
      }
    };
    EXPECT_THROW(pool.ParallelFor(9u, 1u, body), std::runtime_error);
    EXPECT_EQ(ran, 9u);

    ran = 0;
    const auto open = [](void* const context, const std::size_t begin, const std::size_t end) {
      (*static_cast<decltype(body)*>(context))(begin, end);
    };
    ASSERT_TRUE(pool.StartAsync(9u, 1u, open, &body)); // an early error waits for FinishAsync, as a worker's does
    EXPECT_THROW(pool.FinishAsync(), std::runtime_error);
    EXPECT_EQ(ran, 9u);
    (void)OrderOfRun(value); // the pool still works, and forgot the error
  }
}

TEST_F(
  WorkerOrder,
  StreamJobsRunAsTheyArePublishedOrAtTheEnd
)
{
  moho::CSimJobStream& stream = moho::CSimJobStream::Get();
  SStreamRun early(1, 10);
  early.Queue();
  EXPECT_EQ(early.order, (std::vector<int>{3, 2, 1, 0, 7, 6, 5, 4}));
  EXPECT_TRUE(stream.IsDone(early.tickets[7]));
  EXPECT_FALSE(stream.IsDone(early.tickets[8])); // not published yet
  stream.FinishAll();
  EXPECT_EQ(early.order, (std::vector<int>{3, 2, 1, 0, 7, 6, 5, 4, 9, 8}));
  stream.Close();
  EXPECT_EQ(early.order.size(), 10u);

  SStreamRun late(2, 40);
  late.Queue();
  EXPECT_TRUE(late.order.empty());
  stream.Finish(late.tickets[30]); // a reader's wait runs that job alone
  EXPECT_EQ(late.order, std::vector<int>{30});
  EXPECT_TRUE(stream.TryDrop(late.tickets[5]));
  stream.FinishAll();
  EXPECT_FALSE(std::ranges::is_sorted(late.order.begin() + 1, late.order.end()));
  stream.Close();
  std::ranges::sort(late.order);
  std::vector<int> expected;
  for (int number = 0; number < 40; ++number) {
    if (number != 5) {
      expected.push_back(number);
    }
  }
  EXPECT_EQ(late.order, expected); // each once, the dropped one never
}

TEST_F(
  WorkerOrder,
  AJobInAnotherPhasesGroupCountsForItsOwnPhase
)
{
  moho::CSimJobStream& stream = moho::CSimJobStream::Get();
  SStreamRun first(2, 40);
  first.Queue();
  int ran = 0;
  for (int job = 0; job < 20; ++job) {
    (void)stream.Enqueue([](void* const context) {
      ++*static_cast<int*>(context);
    }, &ran);
  }
  stream.FinishAll();
  stream.Close();
  EXPECT_EQ(ran, 20);
  const std::string report = moho::worker_order::Report();
  const std::string line = report.substr(report.find_last_of('\n') + 1u);
  EXPECT_NE(line.find("several=0 reordered=0 (in a run 0, early 0, late 0) single=0 pieces=0 moved="), line.npos)
    << report;
  EXPECT_EQ(line.find("NOT COVERED"), line.npos) << report;
}

TEST_F(
  WorkerOrder,
  AStreamJobsErrorArrivesAtClose
)
{
  moho::CSimJobStream& stream = moho::CSimJobStream::Get();
  for (const int value : {1, 2, 3}) {
    SStreamRun run(value, 9);
    run.jobs[6].fails = true;
    run.Queue();
    EXPECT_NO_THROW(stream.FinishAll());
    EXPECT_THROW(stream.Close(), std::runtime_error);
    EXPECT_EQ(run.order.size(), 9u);
    EXPECT_FALSE(stream.IsOpen());
    EXPECT_NO_THROW(stream.Close());
  }
}

TEST_F(
  WorkerOrder,
  TheReportNamesAPhaseThatNeverHadTwoPieces
)
{
  const int phase = 0;
  EXPECT_EQ(
    moho::worker_order::NextOrder(1, &phase, 1u, moho::worker_order::EPlace::Run), std::vector<std::size_t>{0u}
  );
  EXPECT_TRUE(
    moho::worker_order::Report().ends_with(
      "several=0 reordered=0 (in a run 0, early 0, late 0) single=1 pieces=1 NOT COVERED"
    )
  );
  (void)moho::worker_order::NextOrder(1, &phase, 3u, moho::worker_order::EPlace::Late);
  EXPECT_TRUE(
    moho::worker_order::Report().ends_with("several=1 reordered=1 (in a run 0, early 0, late 1) single=1 pieces=4")
  );
}

TEST_F(
  WorkerOrder,
  ADispatchWhosePiecesWereCancelledIsNotReordered
)
{
  static const int phase = 0; // not on the stack, where another test's phase was
  const auto dispatch = [](const std::size_t pieces, const std::size_t cancelled) {
    (void)moho::worker_order::NextOrder(1, &phase, pieces, moho::worker_order::EPlace::Late);
    for (std::size_t piece = 0; piece < cancelled; ++piece) {
      moho::worker_order::NoteCancelled(&phase);
    }
    moho::worker_order::EndDispatch(&phase);
  };
  dispatch(1u, 1u);
  dispatch(4u, 3u); // one searched: nothing it could change places with
  dispatch(3u, 3u);
  EXPECT_TRUE(
    moho::worker_order::Report().ends_with(
      "several=2 reordered=0 (in a run 0, early 0, late 0) single=1 pieces=8 cancelled=6 NOT COVERED"
    )
  ) << moho::worker_order::Report();
  dispatch(4u, 2u);
  moho::worker_order::NoteCancelled(&phase); // ran by itself, after the dispatch
  EXPECT_TRUE(
    moho::worker_order::Report().ends_with(
      "several=3 reordered=1 (in a run 0, early 0, late 1) single=1 pieces=12 cancelled=8"
    )
  ) << moho::worker_order::Report();
}
