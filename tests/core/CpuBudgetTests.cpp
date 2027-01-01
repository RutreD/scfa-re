// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #633): the worker pools' CPU count asks the OS only at
// its first use, after the changes made in our engine implementation the process's CPUs, and once a
// refresh period has passed.

#include <gtest/gtest.h>

#include <Windows.h>

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "moho/core/CpuBudget.h"
#include "moho/core/ThreadPlacement.h"

#if SCFA_PLATFORM_LINUX // /proc/self/task, the limit on open files
#include <sys/resource.h>
#endif

namespace
{
  int gReads = 0;
  unsigned int gCpus = 0;
  std::int64_t gNow = 0;
  /**
   * Runs once, inside the next clock read: what another thread does at that moment.
   */
  void (*gAtNextClockRead)() = nullptr;
  moho::CCpuBudget* gBudget = nullptr;

  [[nodiscard]] unsigned int CountingRead() noexcept
  {
    ++gReads;
    return gCpus;
  }

  [[nodiscard]] std::int64_t FixedClock() noexcept
  {
    if (const auto other = std::exchange(gAtNextClockRead, nullptr)) {
      other();
    }
    return gNow;
  }

  /**
   * A clock without the hook, for tests that read it from two threads.
   */
  [[nodiscard]] std::int64_t PlainClock() noexcept
  {
    return gNow;
  }

  /**
   * A read of the OS that, once asked to, waits inside until the test lets it finish. A correct run lets
   * it go at once; the bound only turns a caller that waits for it into a failure rather than a hang.
   */
  constexpr std::chrono::seconds kRendezvousBound{30};
  std::atomic<bool> gHoldNextRead{false};
  std::atomic<bool> gReadHeld{false};
  std::atomic<bool> gReadMayFinish{false};
  std::atomic<unsigned int> gHeldCpus{0};
  std::atomic<int> gHeldReads{0};

  [[nodiscard]] unsigned int HeldRead() noexcept
  {
    ++gHeldReads;
    if (gHoldNextRead.exchange(false)) {
      gReadHeld = true;
      const auto deadline = std::chrono::steady_clock::now() + kRendezvousBound;
      while (!gReadMayFinish && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
      }
    }
    return gHeldCpus;
  }

  class CpuBudgetTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      gReads = 0;
      gCpus = 4;
      gNow = 1'000;
      gAtNextClockRead = nullptr;
      gBudget = &mBudget;
    }

    moho::CCpuBudget mBudget{&CountingRead, &FixedClock};
  };
} // namespace

TEST_F(
  CpuBudgetTest,
  AsksTheOsOnceWithinARefreshPeriod
)
{
  for (int i = 0; i < 1000; ++i) {
    ASSERT_EQ(mBudget.UsableCpus(), 4u);
  }
  gNow += moho::CCpuBudget::kRefreshPeriodNs / 2;
  EXPECT_EQ(mBudget.UsableCpus(), 4u);
  EXPECT_EQ(gReads, 1);
}

TEST_F(
  CpuBudgetTest,
  SeesAChangeFromOutsideOnceTheRefreshPeriodHasPassed
)
{
  EXPECT_EQ(mBudget.UsableCpus(), 4u);
  gCpus = 8;
  gNow += moho::CCpuBudget::kRefreshPeriodNs;
  EXPECT_EQ(mBudget.UsableCpus(), 8u);
  EXPECT_EQ(gReads, 2);
}

TEST_F(
  CpuBudgetTest,
  RefreshAsksTheOsAtOnce
)
{
  EXPECT_EQ(mBudget.UsableCpus(), 4u);
  gCpus = 2;
  mBudget.Refresh();
  EXPECT_EQ(mBudget.UsableCpus(), 2u);
  EXPECT_EQ(gReads, 2);
}

TEST_F(
  CpuBudgetTest,
  AnAnswerAnotherThreadReadMeanwhileServesWhileItIsFresh
)
{
  EXPECT_EQ(mBudget.UsableCpus(), 4u);
  gNow += moho::CCpuBudget::kRefreshPeriodNs;
  // After this call finds its answer old, another thread reads the OS before it takes the lock.
  gAtNextClockRead = [] {
    gCpus = 8;
    (void)gBudget->Refresh();
  };
  EXPECT_EQ(mBudget.UsableCpus(), 8u);
  EXPECT_EQ(gReads, 2);
}

TEST_F(
  CpuBudgetTest,
  AnAnswerAnotherThreadReadMeanwhileIsReadAgainOnceItIsOld
)
{
  EXPECT_EQ(mBudget.UsableCpus(), 4u);
  gNow += moho::CCpuBudget::kRefreshPeriodNs;
  // As above, but this call waits for the lock a whole period, so that answer is old too.
  gAtNextClockRead = [] {
    gCpus = 8;
    (void)gBudget->Refresh();
    gNow += moho::CCpuBudget::kRefreshPeriodNs;
    gCpus = 2;
  };
  EXPECT_EQ(mBudget.UsableCpus(), 2u);
  EXPECT_EQ(gReads, 3);
}

TEST_F(
  CpuBudgetTest,
  WhileAnotherThreadReadsTheOsTheLastAnswerServes
)
{
  gReadHeld = false;
  gReadMayFinish = false;
  moho::CCpuBudget budget{&HeldRead, &PlainClock};
  gHeldCpus = 4;
  EXPECT_EQ(budget.UsableCpus(), 4u);
  gNow += moho::CCpuBudget::kRefreshPeriodNs;

  gHeldCpus = 8;
  gHoldNextRead = true;
  std::thread other([&budget] {
    (void)budget.Refresh();
  });
  const auto deadline = std::chrono::steady_clock::now() + kRendezvousBound;
  while (!gReadHeld && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  if (!gReadHeld) {
    gHoldNextRead = false;
    gReadMayFinish = true;
    other.join();
    FAIL() << "the other thread's refresh never read the OS";
  }
  // The answer is old, but another thread is reading the OS: this call does not wait for it.
  EXPECT_EQ(budget.UsableCpus(), 4u);
  gReadMayFinish = true;
  other.join();
  EXPECT_EQ(budget.UsableCpus(), 8u);
}

TEST_F(
  CpuBudgetTest,
  BeforeTheFirstAnswerEveryCallerWaitsForTheOneRead
)
{
  gReadHeld = false;
  gReadMayFinish = false;
  gHeldReads = 0;
  gHeldCpus = 6;
  moho::CCpuBudget budget{&HeldRead, &PlainClock};
  gHoldNextRead = true;
  constexpr unsigned int kNotReturned = ~0u;
  std::atomic<unsigned int> first{kNotReturned};
  std::thread reader([&budget, &first] {
    first = budget.UsableCpus();
  });
  const auto deadline = std::chrono::steady_clock::now() + kRendezvousBound;
  while (!gReadHeld && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  if (!gReadHeld) {
    gHoldNextRead = false;
    gReadMayFinish = true;
    reader.join();
    FAIL() << "the first caller never read the OS";
  }

  std::atomic<unsigned int> second{kNotReturned};
  std::atomic<bool> waiterCalling{false};
  std::thread waiter([&budget, &second, &waiterCalling] {
    waiterCalling = true;
    second = budget.UsableCpus();
  });
  while (!waiterCalling && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  // There is no last answer to serve yet, so the second caller waits for the read under way: it neither
  // returns early nor asks the OS itself. Nothing marks the moment it blocks, so a pause gives a wrong
  // early return time to show; a caller that is late to the call can only make this run pass, not fail.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(second.load(), kNotReturned);
  gReadMayFinish = true;
  reader.join();
  waiter.join();
  EXPECT_EQ(first.load(), 6u);
  EXPECT_EQ(second.load(), 6u);
  EXPECT_EQ(gHeldReads.load(), 1);
}

TEST_F(
  CpuBudgetTest,
  NoCpusFromTheOsCountAsOne
)
{
  gCpus = 0;
  EXPECT_EQ(mBudget.UsableCpus(), 1u);
}

namespace
{
  /**
   * Narrows the process to one of its own CPUs, once the budget has read them all, and puts them back.
   */
  class ProcessCpusTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      const std::uintptr_t original = Current();
      if (std::popcount(original) < 2) {
        GTEST_SKIP() << "needs a process on two CPUs or more";
      }
      // The POSIX masks hold CPUs 0-63 only (#633): restoring one would narrow a larger process.
      if (std::thread::hardware_concurrency() > 64u) {
        GTEST_SKIP() << "needs a machine of 64 CPUs or fewer";
      }
      // A sandbox may refuse the change, and a Windows job may keep the process's CPUs although the call
      // succeeds. Asked of the OS itself, so the engine's entry points below fail rather than skip.
      const std::uintptr_t lowest = original & (~original + 1u);
      const bool applied =
        ::SetProcessAffinityMask(::GetCurrentProcess(), static_cast<DWORD_PTR>(lowest)) != FALSE && Current() == lowest;
      (void)::SetProcessAffinityMask(::GetCurrentProcess(), static_cast<DWORD_PTR>(original));
      ASSERT_EQ(Current(), original);
      if (!applied) {
        GTEST_SKIP() << "the host keeps the process's CPUs";
      }
      // Only now is there a mask to put back: TearDown runs after a skip too.
      mOriginal = original;
      // Read now, so within the refresh period only the entry point under test can make the budget see a change.
      mReadAt = std::chrono::steady_clock::now();
      ASSERT_EQ(moho::ProcessCpuBudget().Refresh(), static_cast<unsigned int>(std::popcount(mOriginal)));
    }

    void TearDown() override
    {
      if (mOriginal != 0u) {
        (void)moho::SetProcessCpus(mOriginal);
      }
    }

    [[nodiscard]] static std::uintptr_t Current()
    {
      DWORD_PTR process = 0;
      DWORD_PTR system = 0;
      return ::GetProcessAffinityMask(::GetCurrentProcess(), &process, &system) ? static_cast<std::uintptr_t>(process)
                                                                                : 0u;
    }

    [[nodiscard]] std::uintptr_t Lowest() const noexcept
    {
      return mOriginal & (~mOriginal + 1u);
    }

    /**
     * The budget's count, or nothing once the refresh period has passed: its own expiry could explain it then.
     */
    [[nodiscard]] std::optional<unsigned int> CountWithinRefreshPeriod() const
    {
      const unsigned int count = moho::ProcessCpuBudget().UsableCpus();
      if (std::chrono::steady_clock::now() - mReadAt >= std::chrono::nanoseconds(moho::CCpuBudget::kRefreshPeriodNs)) {
        return std::nullopt;
      }
      return count;
    }

    std::uintptr_t mOriginal = 0;
    std::chrono::steady_clock::time_point mReadAt;
  };
} // namespace

TEST_F(
  ProcessCpusTest,
  SettingThemRefreshesTheBudgetAtOnce
)
{
  ASSERT_TRUE(moho::SetProcessCpus(Lowest()));
  ASSERT_EQ(Current(), Lowest());
  const std::optional<unsigned int> count = CountWithinRefreshPeriod();
  if (!count) {
    GTEST_SKIP() << "slower than the refresh period, so expiry could explain the count";
  }
  EXPECT_EQ(*count, 1u);

  ASSERT_TRUE(moho::SetProcessCpus(mOriginal));
  EXPECT_EQ(moho::ProcessCpuBudget().UsableCpus(), static_cast<unsigned int>(std::popcount(mOriginal)));
}

#if SCFA_PLATFORM_LINUX // no file can be opened, so the list of threads cannot be read whole
TEST_F(
  ProcessCpusTest,
  CpusWithoutAReadableThreadListSaySo
)
{
  const std::string lowest = std::to_string(std::countr_zero(mOriginal));
  rlimit before{};
  ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &before), 0);
  const rlimit none{0, before.rlim_max};
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &none), 0);
  const auto assigned = moho::AssignProcessCpus(lowest.c_str());
  ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &before), 0);

  ASSERT_FALSE(assigned.has_value());
  EXPECT_NE(assigned.error().find("incomplete"), std::string::npos) << assigned.error();
}
#endif

TEST_F(
  ProcessCpusTest,
  CpusOnTheCommandLineRefreshTheBudgetAtOnce
)
{
  // `--cpus <list>`.
  ASSERT_TRUE(moho::AssignProcessCpus(std::to_string(std::countr_zero(mOriginal)).c_str()));
  const std::optional<unsigned int> count = CountWithinRefreshPeriod();
  if (!count) {
    GTEST_SKIP() << "slower than the refresh period, so expiry could explain the count";
  }
  EXPECT_EQ(*count, 1u);
}
