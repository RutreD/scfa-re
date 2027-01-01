// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// `scfa test races` reports two locks that are taken in one order here and in the other order there. Two threads that
// do that at the same moment wait for each other for ever, which an ordinary test meets only by chance. ThreadSanitizer
// keeps the orders it has seen, so it needs no such chance: https://clang.llvm.org/docs/ThreadSanitizer.html
//
// Each kind of lock is taken in both orders on purpose, in a process of its own, which must end with that report. Built
// only with ThreadSanitizer. The options of the runtime come from the test presets, as for every other test.

#include "legacy/thread/Mutex.h"

#include <cstdlib>
#include <mutex>
#include <thread>

#include <Windows.h>
#include <gtest/gtest.h>

namespace
{
  /**
   * The Windows locks of the engine, which are pthread ones on macOS and Linux (src/platform/posix).
   */
  class SlimLock
  {
  public:
    void lock()
    {
      ::AcquireSRWLockExclusive(&mLock);
    }

    void unlock()
    {
      ::ReleaseSRWLockExclusive(&mLock);
    }

  private:
    SRWLOCK mLock = SRWLOCK_INIT;
  };

  class Section
  {
  public:
    Section()
    {
      ::InitializeCriticalSection(&mSection);
    }

    void lock()
    {
      ::EnterCriticalSection(&mSection);
    }

    void unlock()
    {
      ::LeaveCriticalSection(&mSection);
    }

  private:
    CRITICAL_SECTION mSection{};
  };

  /**
   * Takes both locks in one order, then in the other. Never at the same time, so this ends in every build.
   */
  template <class Lock>
  [[noreturn]] void TakeInBothOrders()
  {
    static Lock first;
    static Lock second;
    std::thread([] {
      const std::lock_guard outer(first);
      const std::lock_guard inner(second);
    }).join();
    std::thread([] {
      const std::lock_guard outer(second);
      const std::lock_guard inner(first);
    }).join();
    std::exit(EXIT_SUCCESS); // the runtime makes a failure of it after a report
  }

  template <class Lock>
  class LockOrder : public testing::Test
  {};

  /**
   * Not std::shared_mutex: libc++ builds it from a mutex that is free again while the lock is held, so the runtime sees
   * no order. src/platform/posix gives SRWLOCK as a reader and writer lock that it does see.
   */
  using Locks = testing::Types<std::mutex, std::recursive_mutex, fa::mutex, fa::recursive_mutex, SlimLock, Section>;
  TYPED_TEST_SUITE(LockOrder, Locks);
} // namespace

TYPED_TEST(
  LockOrder,
  AReversedOneIsReported
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe"); // a program started anew: ThreadSanitizer does not follow a fork
  EXPECT_EXIT(TakeInBothOrders<TypeParam>(), [](const int status) {
    return status != 0;
  }, "lock-order-inversion");
}
