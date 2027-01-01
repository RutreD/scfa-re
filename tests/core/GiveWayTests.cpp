// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A thread that gives way gets its priority back (https://github.com/Draiget/scfa-re/issues/1018).
#include "platform/GiveWay.h"

#include <future>
#include <stdexcept>
#include <thread>

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#elif SCFA_PLATFORM_MACOS // quality-of-service classes
#include <pthread.h>
#include <pthread/qos.h>
#else
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <gtest/gtest.h>

namespace
{
  /**
   * What the system says of the calling thread; more is sooner.
   */
  int Urgency()
  {
#if SCFA_PLATFORM_WINDOWS
    return ::GetThreadPriority(::GetCurrentThread());
#elif SCFA_PLATFORM_MACOS // quality-of-service classes
    return static_cast<int>(::qos_class_self());
#else
    const int nice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()));
    return (::sched_getscheduler(0) == SCHED_BATCH ? 0 : 100) - nice;
#endif
  }

  /**
   * Whether whoever started the tests lowered them already, as `nice` does.
   */
  bool StartedLower()
  {
#if SCFA_PLATFORM_WINDOWS
    return Urgency() < THREAD_PRIORITY_NORMAL;
#elif SCFA_PLATFORM_MACOS // quality-of-service classes
    return false; // each test asks for its class
#else
    return Urgency() < 100;
#endif
  }

  /**
   * Puts the calling thread where the frame's is.
   */
  void AsTheFrame()
  {
#if SCFA_PLATFORM_MACOS // quality-of-service classes
    ASSERT_EQ(::pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0), 0);
#endif
  }
} // namespace

TEST(
  GiveWay,
  TheThreadIsLowerMeanwhileAndGetsItsPriorityBack
)
{
  if (StartedLower()) {
    GTEST_SKIP() << "the tests themselves were started with a lower priority";
  }
  std::thread([] {
    AsTheFrame();
    const int before = Urgency();
    {
      const auto giveWay = platform::GiveWay();
      EXPECT_LT(Urgency(), before);
      const int lower = Urgency();
      {
        const auto again = platform::GiveWay();
        EXPECT_EQ(Urgency(), lower);
      }
      EXPECT_EQ(Urgency(), lower) << "the inner one had nothing to give back";
    }
    EXPECT_EQ(Urgency(), before);
    try {
      const auto giveWay = platform::GiveWay();
      throw std::runtime_error("the work failed");
    } catch (const std::runtime_error&) {
      EXPECT_EQ(Urgency(), before);
    }
  }).join();
}

/**
 * On Windows these come from one pool, and the device's pipelines, which a frame may wait for, are built on it.
 */
TEST(
  GiveWay,
  ALaterJobOfTheSamePoolHasItsFullPriority
)
{
  if (StartedLower()) {
    GTEST_SKIP() << "the tests themselves were started with a lower priority";
  }
  const int full = std::async(std::launch::async, &Urgency).get();
  for (int job = 0; job < 20; ++job) {
    std::async(std::launch::async, [] {
      [[maybe_unused]] const int before = Urgency();
      const auto giveWay = platform::GiveWay(platform::GiveWay::Thread::OfThisAsync);
#if SCFA_PLATFORM_WINDOWS
      EXPECT_LT(Urgency(), before);
#elif !SCFA_PLATFORM_MACOS // a thread of its own is not above the class that gives way
      EXPECT_EQ(Urgency(), before - 10) << "SCHED_BATCH would leave a job without a pause its full share";
#endif
    }).get();
    EXPECT_EQ(std::async(std::launch::async, &Urgency).get(), full);
  }
}

TEST(
  GiveWay,
  TheSwitchLeavesTheThreadAsItIs
)
{
  std::thread([] {
    AsTheFrame();
    const int before = Urgency();
    platform::gGiveWay = false;
    {
      const platform::GiveWay giveWay;
      EXPECT_EQ(Urgency(), before);
    }
    platform::gGiveWay = true;
    EXPECT_EQ(Urgency(), before);
  }).join();
}
