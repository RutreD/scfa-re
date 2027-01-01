// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the first thread to need it fills in, for all of them: the diagnostics log's name, the file system's set of
// wait handles, and settings that the first thread to need them fills in from the launch arguments
// (sys_ThreadPlacement, res_EnumOrderFuzz): when several threads ask at once, one answer counts, every thread gets it,
// and its log line comes once. The tests of the log's and the crash report's names and of the wait handles have ctest
// entries of their own, each a fresh program: in one that ran other tests before, the first use is over.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "moho/core/ThreadPlacement.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CVFSImpl.h"
#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/diagnostics/FirstUseText.h"
#include "scfa/core/diagnostics/ReportNames.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  extern int res_EnumOrderFuzz;
}

namespace
{
  constexpr int kThreads = 8;

  /**
   * Registered on construction (LogTarget(true)); counts the messages that carry the text.
   */
  class CountingTarget final : public scfa::LogTarget
  {
  public:
    explicit CountingTarget(
      const char* const text
    )
      : scfa::LogTarget(true)
      , mText(text)
    {}

    void OnMessage(
      const scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      const int
    ) override
    {
      if (std::string_view(message.c_str()).find(mText) != std::string_view::npos) {
        std::lock_guard lock(mLock);
        ++mCount;
      }
    }

    int Count()
    {
      std::lock_guard lock(mLock);
      return mCount;
    }

  private:
    std::string_view mText;
    std::mutex mLock;
    int mCount = 0;
  };

  /**
   * Starts `kThreads` threads that wait for each other, then each runs `body(index)`.
   */
  template <class Body>
  void RunTogether(
    Body body
  )
  {
    std::atomic<int> waiting{kThreads};
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([&, i] {
        waiting.fetch_sub(1);
        while (waiting.load() > 0) {
          std::this_thread::yield();
        }
        body(i);
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
  }

  struct FirstUseSettings : testing::Test
  {
    void TearDown() override
    {
      moho::CFG_ClearLaunchArgs();
      moho::res_EnumOrderFuzz = -1;
      moho::sys_ThreadPlacement = -1;
    }
  };
} // namespace

TEST_F(
  FirstUseSettings,
  EveryThreadGetsTheShuffleSeedAndItIsLoggedOnce
)
{
  moho::CFG_SetLaunchArgs({"/enumorderfuzz", "7"});
  moho::res_EnumOrderFuzz = -1;
  CountingTarget log("directory listings shuffled with seed 7");

  std::uint32_t seeds[kThreads] = {};
  RunTogether([&](const int i) {
    seeds[i] = moho::DISK_EnumerationOrderFuzzSeed();
  });

  for (const std::uint32_t seed : seeds) {
    EXPECT_EQ(seed, 7u);
  }
  EXPECT_EQ(moho::res_EnumOrderFuzz, 7);
  EXPECT_EQ(log.Count(), 1);
}

TEST_F(
  FirstUseSettings,
  ASeedAlreadyFilledInIsKept
)
{
  moho::CFG_SetLaunchArgs({"/enumorderfuzz", "7"});
  moho::res_EnumOrderFuzz = 3; // set from the console before the first listing
  EXPECT_EQ(moho::DISK_EnumerationOrderFuzzSeed(), 3u);
  EXPECT_EQ(moho::res_EnumOrderFuzz, 3);
}

/**
 * Placement 0 lets the OS decide, so no thread of the test program is pinned.
 */
TEST_F(
  FirstUseSettings,
  WorkersStartingTogetherFillInOnePlacement
)
{
  moho::CFG_SetLaunchArgs({"/threadplacement", "0"});
  moho::sys_ThreadPlacement = -1;

  RunTogether([](const int i) {
    moho::PlaceCurrentThread(moho::EThreadRole::SimWorker, static_cast<unsigned int>(i));
  });

  EXPECT_EQ(moho::sys_ThreadPlacement, 0);
}

/**
 * Without the thread checker a fault shows in some runs only: a name that is empty or cut short.
 */
TEST_F(
  FirstUseSettings,
  EveryThreadGetsTheWholeDiagnosticsLogName
)
{
  std::string names[kThreads];
  RunTogether([&](const int i) {
    names[i] = scfa::diag::DiagLogPath();
  });
  for (const std::string& name : names) {
    EXPECT_TRUE(name.ends_with("scfa_diag.log")) << name;
    EXPECT_EQ(name, names[0]);
  }
}

/**
 * As above: a fault shows in some runs only.
 */
TEST_F(
  FirstUseSettings,
  EveryThreadGetsTheWholeNewestReportName
)
{
  std::string names[kThreads];
  RunTogether([&](const int i) {
    names[i] = scfa::diag::CrashLatestReportPath();
  });
  for (const std::string& name : names) {
    EXPECT_TRUE(name.ends_with("scfa_crash_latest.txt")) << name;
    EXPECT_EQ(name, names[0]);
  }
}

/**
 * Who asks while the next report is being named gets the last one's names, both of them whole.
 */
TEST(
  ReportNames,
  TheLastReportsNamesStayUntilTheNextOnesAreWhole
)
{
  using Names = scfa::diag::ReportNames<16>;
  const auto writes = [](const char* const stem) {
    return [stem](Names::Names& names) {
      std::snprintf(names.report, sizeof(names.report), "%s.txt", stem);
      std::snprintf(names.dump, sizeof(names.dump), "%s.dmp", stem);
    };
  };
  Names names;
  EXPECT_STREQ(names.Newest(writes("early")).report, "early.txt");
  EXPECT_STREQ(names.Newest(writes("later")).dump, "early.dmp"); // named once
  const Names::Names& first = names.Name(writes("first"));
  EXPECT_STREQ(names.Newest(writes("later")).report, "first.txt");

  (void)names.Name([&](Names::Names& second) {
    std::snprintf(second.report, sizeof(second.report), "sec");
    EXPECT_STREQ(names.Newest(writes("later")).report, "first.txt");
    EXPECT_STREQ(names.Newest(writes("later")).dump, "first.dmp");
    writes("second")(second);
  });
  EXPECT_STREQ(names.Newest(writes("later")).report, "second.txt");
  EXPECT_STREQ(names.Newest(writes("later")).dump, "second.dmp");
  EXPECT_STREQ(first.report, "first.txt"); // for who still reads it
}

/**
 * A crash in the middle of making the text asks for it again on the same thread.
 */
TEST(
  FirstUseText,
  AskedForWhileItIsMadeItIsMadeOnceMoreBesideIt
)
{
  scfa::diag::FirstUseText<32> text;
  int made = 0;
  std::string inside;
  const auto write = [&](char* const out, const std::size_t bytes) {
    if (++made == 1) {
      inside = text.Get([&](char* const spare, const std::size_t spareBytes) {
        ++made;
        std::snprintf(spare, spareBytes, "the text");
      });
      EXPECT_STREQ(out, ""); // the one being made was left alone
    }
    std::snprintf(out, bytes, "the text");
  };
  const char* const first = text.Get(write);
  EXPECT_EQ(inside, "the text");
  EXPECT_STREQ(first, "the text");
  EXPECT_EQ(made, 2);
  EXPECT_EQ(text.Get(write), first); // ready: read, not made again
  EXPECT_EQ(made, 2);
}

/**
 * The maker is held until every other thread has its answer: were they to wait for it, nobody would go on.
 */
TEST(
  FirstUseText,
  NoThreadWaitsForTheOneThatMakesIt
)
{
  scfa::diag::FirstUseText<32> text;
  std::atomic<bool> making{false};
  std::atomic<int> answered{0};
  const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  const auto waitFor = [&](const auto& done) {
    while (!done() && std::chrono::steady_clock::now() < giveUp) {
      std::this_thread::yield();
    }
  };
  std::string names[kThreads];
  RunTogether([&](const int i) {
    if (i != 0) {
      waitFor([&] {
        return making.load();
      });
    }
    names[i] = text.Get([&, i](char* const out, const std::size_t bytes) {
      if (i == 0) {
        making.store(true);
        waitFor([&] {
          return answered.load() == kThreads - 1;
        });
      }
      std::snprintf(out, bytes, "the text");
    });
    if (i != 0) {
      answered.fetch_add(1);
    }
  });
  EXPECT_LT(std::chrono::steady_clock::now(), giveUp);
  for (const std::string& name : names) {
    EXPECT_EQ(name, "the text");
  }
}

/**
 * Shows a fault only under the thread checker.
 */
TEST_F(
  FirstUseSettings,
  EveryThreadGetsTheSameWaitHandleSet
)
{
  moho::FWaitHandleSet* sets[kThreads] = {};
  RunTogether([&](const int i) {
    for (int round = 0; round < 100; ++round) {
      sets[i] = moho::FILE_GetWaitHandleSet();
    }
  });
  for (moho::FWaitHandleSet* const set : sets) {
    EXPECT_NE(set, nullptr);
    EXPECT_EQ(set, sets[0]);
  }
}
