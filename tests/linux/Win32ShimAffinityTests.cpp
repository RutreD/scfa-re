// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the POSIX GetProcessAffinityMask reports the system mask as
// Windows does: a superset of the process's set that doesn't follow it, and narrowing the process
// with SetProcessAffinityMask changes the process mask alone. On Linux both masks come from the
// online CPUs read at every call (#633), so a CPU that goes offline leaves them, and the process's set binds every
// thread, those started later too, where Linux keeps a set for each thread. And the main thread's pin stays
// off the threads it starts, as on Windows. What keeps the game on a phone's fast cores (moho/core/ThreadPlacement.h)
// is tested here too: setting the CPUs of threads that run already, and reading the kernel's rating of each CPU.

#include <gtest/gtest.h>

#include <Windows.h>

#include <thread>

#include "moho/core/Thread.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_LINUX // the online CPUs come from a sysfs file
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <latch>
#include <optional>
#include <sched.h>
#include <string>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#include "platform/posix/SystemPosix.h"
#include "platform/posix/ThreadList.h"
#endif

TEST(
  Win32ShimAffinity,
  TheSystemMaskHoldsTheProcessSet
)
{
  DWORD_PTR process = 0;
  DWORD_PTR system = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &process, &system));
  ASSERT_NE(process, 0u);
  EXPECT_EQ(system & process, process);

  DWORD_PTR processAgain = 0;
  DWORD_PTR systemAgain = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &processAgain, &systemAgain));
  EXPECT_EQ(processAgain, process);
  EXPECT_EQ(systemAgain, system);
}

TEST(
  Win32ShimAffinity,
  ANarrowedProcessSetKeepsTheSystemMask
)
{
  DWORD_PTR process = 0;
  DWORD_PTR system = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &process, &system));
  ASSERT_NE(process, 0u);

  // The lowest CPU of the process's set; restored at the end.
  const DWORD_PTR one = process & (~process + 1u);
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), one));

  DWORD_PTR narrowed = 0;
  DWORD_PTR systemNarrowed = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &narrowed, &systemNarrowed));
  EXPECT_EQ(narrowed, one);
  EXPECT_EQ(systemNarrowed, system);

  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), process));
  DWORD_PTR restored = 0;
  DWORD_PTR systemRestored = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &restored, &systemRestored));
  EXPECT_EQ(restored, process);
  EXPECT_EQ(systemRestored & restored, restored);
}

TEST(
  Win32ShimAffinity,
  ARefusedSetLeavesTheProcessItsOwn
)
{
  DWORD_PTR process = 0;
  DWORD_PTR system = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &process, &system));
  if (~system == 0) {
    GTEST_SKIP() << "every CPU a mask can name is online";
  }
  if (process == 0) {
    GTEST_SKIP() << "the process has only CPUs that no mask can name";
  }

  const DWORD_PTR one = process & (~process + 1u);
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), one));
  EXPECT_FALSE(SetProcessAffinityMask(GetCurrentProcess(), ~system));

  DWORD_PTR kept = 0;
  EXPECT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &kept, &system));
  EXPECT_EQ(kept, one);
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), process));
}

/**
 * A Linux thread starts with the CPUs of the thread that starts it, where Windows gives it the process's: once the main
 * thread was pinned as the Windows game pins it, every thread of the game ran on that one CPU.
 */
TEST(
  ThreadAffinity,
  TheMainThreadsPinStaysOffTheThreadsItStarts
)
{
  DWORD_PTR process = 0;
  DWORD_PTR system = 0;
  ASSERT_TRUE(GetProcessAffinityMask(GetCurrentProcess(), &process, &system));
  if ((process & (process - 1)) == 0) {
    GTEST_SKIP() << "the process has one CPU";
  }

  DWORD_PTR started = 0;
  // In a thread of its own, so that a pin ends with the test.
  std::thread([&] {
    moho::THREAD_SetAffinity(true);
    std::thread([&] {
      started = SetThreadAffinityMask(GetCurrentThread(), process);
    }).join();
  }).join();
  EXPECT_EQ(started, process);
}

#if SCFA_PLATFORM_LINUX // the online CPUs come from a sysfs file
TEST(
  Win32ShimAffinity,
  TheMasksFollowEachOnlineList
)
{
  using platform::posix::CpuMasks;
  using platform::posix::ReportedCpuMasks;
  // The process was given CPUs 0 and 1 of 0-3; the online lists come one after another.
  constexpr std::uint64_t kRecorded = 0b0011;
  struct Step
  {
    std::optional<std::uint64_t> online;
    CpuMasks reported;
  };
  const Step steps[] = {
    {0b1111, {0b0011, 0b1111}},       // all online
    {0b1101, {0b0001, 0b1101}},       // CPU 1 goes offline: it leaves both masks
    {0b1100, {0, 0b1100}},            // none of the set online
    {0b0111, {0b0011, 0b0111}},       // CPUs 0 and 1 come back, CPU 3 goes
    {0, {0, 0}},                      // only CPUs above 63 online
    {std::nullopt, {0b0011, 0b0011}}, // the list can't be read: the set is all the process can tell
  };
  for (const Step& step : steps) {
    EXPECT_EQ(ReportedCpuMasks(kRecorded, step.online), step.reported) << "online " << step.online.value_or(~0ull);
  }
  // A set above CPU 63 records nothing, and stays empty rather than becoming every CPU.
  EXPECT_EQ(ReportedCpuMasks(0, 0b1111), (CpuMasks{0, 0b1111}));
}

TEST(
  Win32ShimAffinity,
  EachCallReadsTheOnlineListAgain
)
{
  using platform::posix::CpuMasks;
  using platform::posix::CpuMasksFromOnlineList;
  std::string folder = testing::TempDir() + "scfa_online_cpus_XXXXXX";
  ASSERT_NE(::mkdtemp(folder.data()), nullptr);
  const std::string list = folder + "/online";
  const auto write = [&list](const std::string& text) {
    std::ofstream(list, std::ios::trunc) << text << '\n';
  };

  // Unread, the process's set is all it can tell.
  const CpuMasks unread = CpuMasksFromOnlineList(list.c_str());
  const std::uint64_t recorded = unread.process;
  ASSERT_NE(recorded, 0u);
  EXPECT_EQ(unread, (CpuMasks{recorded, recorded}));

  write("0-63");
  EXPECT_EQ(CpuMasksFromOnlineList(list.c_str()), (CpuMasks{recorded, ~std::uint64_t{0}}));

  const std::uint64_t lowest = recorded & (~recorded + 1u);
  write(std::to_string(std::countr_zero(lowest)));
  EXPECT_EQ(CpuMasksFromOnlineList(list.c_str()), (CpuMasks{lowest, lowest}));

  if (~recorded != 0) {
    // None of the set online.
    const std::uint64_t outside = ~recorded & (recorded + 1u);
    write(std::to_string(std::countr_zero(outside)));
    EXPECT_EQ(CpuMasksFromOnlineList(list.c_str()), (CpuMasks{0, outside}));
  }

  write("64-71");
  EXPECT_EQ(CpuMasksFromOnlineList(list.c_str()), (CpuMasks{0, 0}));

  (void)std::remove(list.c_str());
  EXPECT_EQ(CpuMasksFromOnlineList(list.c_str()), (CpuMasks{recorded, recorded}));
  (void)::rmdir(folder.c_str());
}

TEST(
  Win32ShimAffinity,
  TheProcessSetReachesEveryThread
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }

  std::latch running{2};
  std::latch narrowed{1};
  std::latch read{1};
  std::latch restored{1};
  std::uint64_t given = 0;
  std::uint64_t givenBack = 0;
  std::thread other([&] {
    running.count_down();
    narrowed.wait();
    given = platform::posix::ThreadCpuMask();
    read.count_down();
    restored.wait();
    givenBack = platform::posix::ThreadCpuMask();
  });
  std::uint64_t pinnedGiven = 0;
  std::thread pinned([&] {
    (void)platform::posix::SetThreadCpuMask(all & ~lowest);
    running.count_down();
    narrowed.wait();
    pinnedGiven = platform::posix::ThreadCpuMask();
  });
  running.wait();
  EXPECT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), lowest));
  std::uint64_t later = 0;
  std::thread([&] {
    later = platform::posix::ThreadCpuMask();
  }).join();
  narrowed.count_down();
  read.wait();
  pinned.join();
  EXPECT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
  restored.count_down();
  other.join();

  EXPECT_EQ(given, lowest);
  EXPECT_EQ(pinnedGiven, lowest) << "a thread's own CPUs end with the process's next set, as on Windows";
  EXPECT_EQ(later, lowest);
  EXPECT_EQ(givenBack, all);
}

TEST(
  Win32ShimAffinity,
  TheProcessSetReachesThreadsThatStartMeanwhile
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }

  // Each thread starts the next one and ends, so the set is given while the only thread that has the old one changes.
  constexpr int kThreadsAfter = 32;
  std::latch started{1};
  std::atomic<bool> narrowed{false};
  std::atomic<int> wrong{0};
  std::latch ended{1};
  std::function<void(int)> next = [&](const int after) {
    started.count_down(after < 0 ? 1 : 0);
    const bool set = narrowed.load(std::memory_order_acquire);
    if (set && platform::posix::ThreadCpuMask() != lowest) {
      wrong.fetch_add(1);
    }
    if (after == kThreadsAfter) {
      ended.count_down();
      return;
    }
    std::thread(next, set ? std::max(after, 0) + 1 : 0).detach();
  };
  std::thread(next, -1).detach();
  started.wait();
  EXPECT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), lowest));
  narrowed.store(true, std::memory_order_release);
  ended.wait();
  EXPECT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
  EXPECT_EQ(wrong.load(), 0);
}

TEST(
  Win32ShimAffinity,
  ASetChangedFromOutsideIsReported
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
  EXPECT_EQ(platform::posix::ProcessCpuCount(), static_cast<unsigned>(std::popcount(all)));

  // As `taskset -p` does it, past the engine.
  cpu_set_t one;
  CPU_ZERO(&one);
  CPU_SET(std::countr_zero(lowest), &one);
  ASSERT_EQ(::sched_setaffinity(::getpid(), sizeof(one), &one), 0);
  const std::uint64_t reported = platform::posix::CurrentCpuMasks().process;
  const unsigned count = platform::posix::ProcessCpuCount();
  std::uint64_t started = 0;
  std::thread([&] {
    started = platform::posix::ThreadCpuMask();
  }).join();
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));

  EXPECT_EQ(reported, lowest);
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(started, lowest) << "a thread that starts later widened the set again";
}

TEST(
  Win32ShimAffinity,
  AThreadCreatedBeforeTheProcessSetAndStartedAfterItTakesIt
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));

  // What the pthread_create wrapper does in the creator and in the new thread, with the process's set given between.
  const std::uint32_t atCreation = platform::posix::CpusForNewThread();
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), lowest));
  std::uint64_t late = 0;
  std::thread([&] {
    cpu_set_t old; // what it copied from its creator
    CPU_ZERO(&old);
    for (std::uint64_t left = all; left != 0; left &= left - 1) {
      CPU_SET(std::countr_zero(left), &old);
    }
    ASSERT_EQ(::sched_setaffinity(0, sizeof(old), &old), 0);
    platform::posix::TakeProcessCpus(atCreation);
    late = platform::posix::ThreadCpuMask();
  }).join();
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));

  EXPECT_EQ(late, lowest);
}

/**
 * A count, a list or a set that could not be read ends the loop with its own error, before more is given.
 */
TEST(
  ThreadList,
  EachUnreadableReadingEndsTheLoopWithItsOwnError
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  const auto equal = [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  };
  const auto within = [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  };
  { // the count could not be read: the list is never read
    std::size_t readings = 0;
    std::size_t givings = 0;
    const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
      return std::expected<std::size_t, int>{std::unexpected(EIO)};
    }, [&] {
      ++readings;
      return std::expected<std::vector<int>, int>{std::vector<int>{1}};
    }, [](const int) {
      return std::expected<std::uint64_t, int>{0};
    }, [&](const int, const std::uint64_t) {
      ++givings;
      return std::expected<void, int>{};
    }, equal, within, kTarget, 100);
    ASSERT_FALSE(outcome.has_value());
    EXPECT_EQ(outcome.error().error, EIO);
    EXPECT_FALSE(outcome.error().threadRefused);
    EXPECT_EQ(readings, 0U);
    EXPECT_EQ(givings, 0U);
  }
  { // the list ended at an error: no set is read
    std::size_t setReads = 0;
    std::size_t givings = 0;
    const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
      return std::expected<std::size_t, int>{3};
    }, [] {
      return std::expected<std::vector<int>, int>{std::unexpected(EACCES)};
    }, [&](const int) {
      ++setReads;
      return std::expected<std::uint64_t, int>{kOld};
    }, [&](const int, const std::uint64_t) {
      ++givings;
      return std::expected<void, int>{};
    }, equal, within, kTarget, 100);
    ASSERT_FALSE(outcome.has_value());
    EXPECT_EQ(outcome.error().error, EACCES);
    EXPECT_FALSE(outcome.error().threadRefused);
    EXPECT_EQ(setReads, 0U);
    EXPECT_EQ(givings, 0U);
  }
  { // a set could not be read: it is not given, and no unread set compares equal to the target
    std::size_t givings = 0;
    const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
      return std::expected<std::size_t, int>{1};
    }, [] {
      return std::expected<std::vector<int>, int>{std::vector<int>{1}};
    }, [](const int) {
      return std::expected<std::uint64_t, int>{std::unexpected(EINVAL)};
    }, [&](const int, const std::uint64_t) {
      ++givings;
      return std::expected<void, int>{};
    }, equal, within, kTarget, 100);
    ASSERT_FALSE(outcome.has_value());
    EXPECT_EQ(outcome.error().error, EINVAL);
    EXPECT_FALSE(outcome.error().threadRefused);
    EXPECT_EQ(givings, 0U);
  }
  { // a set could not be read back after the giving
    std::size_t calls = 0;
    std::vector<std::pair<int, std::uint64_t>> givings;
    const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
      return std::expected<std::size_t, int>{1};
    }, [] {
      return std::expected<std::vector<int>, int>{std::vector<int>{1}};
    }, [&](const int) {
      return calls++ == 0 ? std::expected<std::uint64_t, int>{kOld}
                          : std::expected<std::uint64_t, int>{std::unexpected(EINVAL)};
    }, [&](const int thread, const std::uint64_t target) {
      givings.emplace_back(thread, target);
      return std::expected<void, int>{};
    }, equal, within, kTarget, 100);
    ASSERT_FALSE(outcome.has_value());
    EXPECT_EQ(outcome.error().error, EINVAL);
    EXPECT_FALSE(outcome.error().threadRefused);
    EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}}));
  }
}

/**
 * Giving the process's set, through the same loop the setter runs: a short list first, then whole ones.
 */
TEST(
  ThreadList,
  AShortListThenAWholeOneGivesEachThreadTheSet
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  const std::vector<std::vector<int>> lists{{1}, {1, 2, 3}, {1, 2, 3}};
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, kOld, kOld, kOld};
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{3};
  }, [&] {
    return std::expected<std::vector<int>, int>{lists[std::min(rounds++, lists.size() - 1)]};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    have[thread] = target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 100);
  EXPECT_TRUE(outcome.has_value());
  EXPECT_EQ(rounds, 4U);
  EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}, {2, kTarget}, {3, kTarget}}));
}

/**
 * Thread 1 lives and refuses the set: the others are given it all the same, and the loop ends with that error.
 */
TEST(
  ThreadList,
  ALiveThreadThatRefusesTheSetEndsTheLoopAfterTheOthersHaveIt
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, kOld, kOld, kOld};
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{3};
  }, [&] {
    ++rounds;
    return std::expected<std::vector<int>, int>{std::vector<int>{1, 2, 3}};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    if (thread == 1) {
      return std::expected<void, int>{std::unexpected(EINVAL)};
    }
    have[thread] = target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 100);
  ASSERT_FALSE(outcome.has_value());
  EXPECT_EQ(outcome.error().error, EINVAL);
  EXPECT_TRUE(outcome.error().threadRefused);
  EXPECT_EQ(rounds, 1U);
  EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}, {2, kTarget}, {3, kTarget}}));
  EXPECT_EQ(have[1], kOld);
  EXPECT_EQ(have[2], kTarget);
  EXPECT_EQ(have[3], kTarget);
}

/**
 * Thread 3 is gone between the list and the giving: ESRCH needs nothing, and the whole next list completes it.
 */
TEST(
  ThreadList,
  AGoneThreadNeedsNothingAndTheAssignmentCompletes
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  const std::vector<std::vector<int>> lists{{1, 2, 3}, {1, 2}};
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, kOld, kOld, kOld};
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([&] {
    return std::expected<std::size_t, int>{rounds == 0 ? std::size_t{3} : std::size_t{2}};
  }, [&] {
    return std::expected<std::vector<int>, int>{lists[std::min(rounds++, lists.size() - 1)]};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    if (thread == 3) {
      return std::expected<void, int>{std::unexpected(ESRCH)};
    }
    have[thread] = target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 100);
  EXPECT_TRUE(outcome.has_value());
  EXPECT_EQ(rounds, 3U);
  EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}, {2, kTarget}, {3, kTarget}}));
}

/**
 * The system may keep less of the set for one thread than it was given, each time the same: that thread has all it
 * can have, and the assignment ends well instead of giving it the set until the bound is spent.
 */
TEST(
  ThreadList,
  AThreadThatKeepsLessOfTheSetDoesNotHoldTheAssignment
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kAllowed = 0b0111;
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, 0b0001, 0b0001};
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{2};
  }, [&] {
    ++rounds;
    return std::expected<std::vector<int>, int>{std::vector<int>{1, 2}};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    have[thread] = thread == 2 ? target & kAllowed : target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 100);
  EXPECT_TRUE(outcome.has_value());
  EXPECT_EQ(rounds, 3U);
  EXPECT_EQ(have[1], kTarget);
  EXPECT_EQ(have[2], kAllowed);
}

/**
 * Lists that alternate for ever are never whole, so the one bound of rounds over the whole assignment ends
 * it with EAGAIN, after exactly that many rounds.
 */
TEST(
  ThreadList,
  ListsThatAlternateForEverSpendTheBoundAsEagain
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, kOld, kOld};
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{3};
  }, [&] {
    const int thread = rounds % 2 == 0 ? 1 : 2;
    ++rounds;
    return std::expected<std::vector<int>, int>{std::vector<int>{thread}};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    have[thread] = target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 7);
  ASSERT_FALSE(outcome.has_value());
  EXPECT_EQ(outcome.error().error, EAGAIN);
  EXPECT_FALSE(outcome.error().threadRefused);
  EXPECT_EQ(rounds, 7U);
  EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}, {2, kTarget}}));
}

/**
 * Thread 3 ended and thread 4 started with the old set: every list has the counted 3 threads, but no two
 * lists in a row hold the same threads, so no round can vouch for the thread the other list hid.
 */
TEST(
  ThreadList,
  AStartAndAnEndThatMakeUpForEachOtherHoldTheAssignment
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  constexpr std::uint64_t kOld = 0b1110;
  const std::vector<std::vector<int>> lists{{1, 2, 3}, {1, 2, 4}};
  std::size_t rounds = 0;
  std::uint64_t have[] = {0, kTarget, kTarget, kTarget, kOld};
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{3};
  }, [&] {
    return std::expected<std::vector<int>, int>{lists[rounds++ % lists.size()]};
  }, [&](const int thread) {
    return std::expected<std::uint64_t, int>{have[thread]};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    have[thread] = target;
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 6);
  ASSERT_FALSE(outcome.has_value());
  EXPECT_EQ(outcome.error().error, EAGAIN);
  EXPECT_FALSE(outcome.error().threadRefused);
  EXPECT_EQ(rounds, 6U);
  EXPECT_EQ(givings, (std::vector<std::pair<int, std::uint64_t>>{{4, kTarget}}));
}

/**
 * Thread 3 is in every list and gone at every reading: the list fits the count, but a round that met an ended
 * thread cannot vouch for the living thread it left out.
 */
TEST(
  ThreadList,
  AnEndedThreadInAListThatFitsTheCountHoldsTheAssignment
)
{
  constexpr std::uint64_t kTarget = 0b1111;
  std::size_t rounds = 0;
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{3};
  }, [&] {
    ++rounds;
    return std::expected<std::vector<int>, int>{std::vector<int>{1, 2, 3}};
  }, [](const int thread) {
    return thread == 3 ? std::expected<std::uint64_t, int>{std::unexpected(ESRCH)}
                       : std::expected<std::uint64_t, int>{0b1111};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 5);
  ASSERT_FALSE(outcome.has_value());
  EXPECT_EQ(outcome.error().error, EAGAIN);
  EXPECT_FALSE(outcome.error().threadRefused);
  EXPECT_EQ(rounds, 5U);
  EXPECT_TRUE(givings.empty());
}

/**
 * After each giving an outside hand puts CPU 3 back before the reading: the set kept is the set the thread
 * had, but with a processor outside the target it is no proof the thread has the target.
 */
TEST(
  ThreadList,
  ASetChangedFromOutsideAfterTheGivingHoldsTheAssignment
)
{
  constexpr std::uint64_t kTarget = 0b0111;
  constexpr std::uint64_t kOutside = 0b1111; // CPU 3 is outside the target
  std::size_t rounds = 0;
  std::vector<std::pair<int, std::uint64_t>> givings;
  const auto outcome = platform::posix::GiveSetToAllThreads<int, std::uint64_t>([] {
    return std::expected<std::size_t, int>{1};
  }, [&] {
    ++rounds;
    return std::expected<std::vector<int>, int>{std::vector<int>{1}};
  }, [&](const int) {
    return std::expected<std::uint64_t, int>{kOutside};
  }, [&](const int thread, const std::uint64_t target) {
    givings.emplace_back(thread, target);
    return std::expected<void, int>{};
  }, [](const std::uint64_t first, const std::uint64_t second) {
    return first == second;
  }, [](const std::uint64_t set, const std::uint64_t target) {
    return (set & ~target) == 0;
  }, kTarget, 4);
  ASSERT_FALSE(outcome.has_value());
  EXPECT_EQ(outcome.error().error, EAGAIN);
  EXPECT_FALSE(outcome.error().threadRefused);
  EXPECT_EQ(rounds, 4U);
  EXPECT_EQ(
    givings, (std::vector<std::pair<int, std::uint64_t>>{{1, kTarget}, {1, kTarget}, {1, kTarget}, {1, kTarget}})
  );
}

/**
 * The owner's count and one reading of this process: the count can be read, and the reading sees this thread.
 */
TEST(
  ThreadList,
  TheProcessThreadListsSeeThisThread
)
{
  const pid_t self = static_cast<pid_t>(::syscall(SYS_gettid));
  const auto threads = platform::posix::ProcessThreadCount();
  ASSERT_TRUE(threads.has_value()) << threads.error();
  EXPECT_GT(*threads, 0u); // without a count a list that ends too early can pass as whole
  const auto listed = platform::posix::ReadProcessThreadIds();
  ASSERT_TRUE(listed.has_value()) << listed.error();
  EXPECT_NE(std::ranges::find(*listed, self), listed->end());
}

/**
 * A reading that fails after its first entry gives the error, not the short list it had read by then.
 */
TEST(
  ThreadList,
  AFailureAfterTheFirstEntryGivesTheErrorAndNoShortList
)
{
  dirent entry{};
  entry.d_name[0] = '1';
  entry.d_name[1] = '2';
  entry.d_name[2] = '3';
  entry.d_name[3] = '\0';
  std::size_t calls = 0;
  const auto listed = platform::posix::ReadProcessThreadIds([&](DIR*) {
    if (++calls == 1) {
      return static_cast<const dirent*>(&entry);
    }
    errno = EIO;
    return static_cast<const dirent*>(nullptr);
  });
  ASSERT_FALSE(listed.has_value());
  EXPECT_EQ(listed.error(), EIO);
  EXPECT_EQ(calls, 2U);
}

/**
 * Windows says TRUE when each thread has the set. Who gets TRUE for a list that nobody could read does not ask again.
 */
TEST(
  ThreadAffinity,
  AProcessSetWithoutAListOfTheThreadsIsNoSuccess
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  rlimit before{};
  ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
  const rlimit none{0, before.rlim_max}; // no file can be opened, /proc/self/task neither
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &none), 0);
  const BOOL set = SetProcessAffinityMask(GetCurrentProcess(), all);
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);

  EXPECT_FALSE(set);
  EXPECT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
}

/**
 * The kernel's list of threads ends early when the one at which it stands ends in that moment. A thread behind it must
 * be given the process's CPUs all the same.
 */
TEST(
  ThreadAffinity,
  AProcessSetReachesEachThreadWhileOthersEnd
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }
  const std::uint64_t rest = all & ~lowest;

  int missed = 0;
  for (int round = 0; round < 200; ++round) {
    ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
    std::latch end{1};
    std::vector<std::thread> ending; // started first, so they stand before the other one in the list
    for (int count = 0; count < 8; ++count) {
      ending.emplace_back([&end] {
        end.wait();
      });
    }
    std::latch started{1};
    std::latch given{1};
    std::uint64_t has = 0;
    std::thread stays([&] {
      started.count_down();
      given.wait();
      has = platform::posix::ThreadCpuMask();
    });
    started.wait();
    end.count_down();
    const bool set = SetProcessAffinityMask(GetCurrentProcess(), rest);
    given.count_down();
    stays.join();
    for (std::thread& thread : ending) {
      thread.join();
    }
    missed += !set || has != rest ? 1 : 0;
  }
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
  EXPECT_EQ(missed, 0);
}

/**
 * A thread takes CPUs of its own while the process is given others: whichever comes last, the thread knows afterwards
 * whether its CPUs are its own.
 */
TEST(
  ThreadAffinity,
  APinDuringAProcessSetIsNotTakenForTheProcessSet
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }
  const std::uint64_t rest = all & ~lowest;

  int wrong = 0;
  for (int round = 0; round < 200; ++round) {
    ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
    std::latch both{2};
    std::latch given{1};
    std::uint64_t process = 0;
    std::thread pins([&] {
      both.arrive_and_wait();
      (void)SetThreadAffinityMask(GetCurrentThread(), lowest);
      given.wait();
      process = platform::posix::CurrentCpuMasks().process;
    });
    both.arrive_and_wait();
    const bool set = SetProcessAffinityMask(GetCurrentProcess(), rest);
    given.count_down();
    pins.join();
    wrong += !set || process != rest ? 1 : 0;
  }
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));
  EXPECT_EQ(wrong, 0);
}

TEST(
  ThreadAffinity,
  AThreadsOwnCpusStayItsOwn
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }
  ASSERT_TRUE(SetProcessAffinityMask(GetCurrentProcess(), all));

  std::uint64_t own = 0;
  std::uint64_t process = 0;
  std::uint64_t started = 0;
  std::thread([&] {
    ASSERT_NE(SetThreadAffinityMask(GetCurrentThread(), lowest), 0u);
    own = platform::posix::ThreadCpuMask();
    process = platform::posix::CurrentCpuMasks().process;
    std::thread([&] {
      started = platform::posix::ThreadCpuMask();
    }).join();
  }).join();

  EXPECT_EQ(own, lowest);
  EXPECT_EQ(process, all) << "one thread's CPUs are not the process's";
  EXPECT_EQ(started, all) << "a thread starts with the process's CPUs, as on Windows";
}

TEST(
  ThreadAffinity,
  RunningThreadsCanReceiveDifferentCpuMasks
)
{
  const std::uint64_t all = platform::posix::ThreadCpuMask();
  const std::uint64_t lowest = all & (~all + 1u);
  if (all == lowest) {
    GTEST_SKIP() << "the process has one CPU";
  }

  std::latch running{1};
  std::latch set{1};
  std::uint64_t given = 0;
  std::thread other([&] {
    running.count_down();
    set.wait();
    given = platform::posix::ThreadCpuMask();
  });
  running.wait();
  const std::uint32_t mainThread = platform::posix::CurrentThreadId();
  platform::posix::SetThreadsCpuMasks([=](const std::uint32_t thread) {
    return thread == mainThread ? all : lowest;
  });
  const std::uint64_t own = platform::posix::ThreadCpuMask();
  set.count_down();
  other.join();
  platform::posix::SetThreadsCpuMasks([all](std::uint32_t) {
    return all;
  });

  EXPECT_EQ(given, lowest);
  EXPECT_EQ(own, all);
  EXPECT_EQ(platform::posix::ThreadCpuMask(), all);
}

TEST(
  CpuSpeeds,
  AreReadInTheirOrderUpToTheLastCpu
)
{
  std::string cpus = testing::TempDir() + "scfa_cpus_XXXXXX";
  ASSERT_NE(::mkdtemp(cpus.data()), nullptr);
  EXPECT_TRUE(platform::posix::CpuSpeeds(cpus).empty()); // as on a PC, whose kernel rates none

  const std::vector<unsigned> speeds{355, 355, 715, 1024};
  for (std::size_t cpu = 0; cpu < speeds.size(); ++cpu) {
    const std::filesystem::path folder = cpus + "/cpu" + std::to_string(cpu);
    ASSERT_TRUE(std::filesystem::create_directory(folder));
    std::ofstream(folder / "cpu_capacity") << speeds[cpu] << '\n';
  }
  ASSERT_TRUE(std::filesystem::create_directory(cpus + "/cpufreq")); // the kernel's own folder beside them
  EXPECT_EQ(platform::posix::CpuSpeeds(cpus), speeds);
  std::filesystem::remove_all(cpus);
}
#endif
