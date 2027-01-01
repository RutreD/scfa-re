// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Linux, macOS and Android half of platform/GiveWay.h.
#include "platform/GiveWay.h"

#if SCFA_PLATFORM_POSIX

#if SCFA_PLATFORM_MACOS // quality-of-service classes
#include <pthread.h>
#include <pthread/qos.h>
#else
#include <cerrno>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#if SCFA_PLATFORM_MACOS // quality-of-service classes

platform::GiveWay::GiveWay(
  [[maybe_unused]] const Thread thread
) noexcept
  : mBefore(static_cast<int>(::qos_class_self()))
{
  if (
    gGiveWay && mBefore > static_cast<int>(QOS_CLASS_DEFAULT) &&
    ::pthread_set_qos_class_self_np(QOS_CLASS_DEFAULT, 0) == 0
  ) {
    mLowered = Lowered::ByPriority;
  }
}

platform::GiveWay::~GiveWay()
{
  if (mLowered == Lowered::ByPriority) {
    (void)::pthread_set_qos_class_self_np(static_cast<qos_class_t>(mBefore), 0);
  }
}

#else

namespace
{
  constexpr int kNice = 10; // about a tenth of the share of a thread at 0

  /**
   * Whether this program may bring a thread back to <nice>: Android lets every app, a desktop hardly any.
   */
  [[nodiscard]] bool MayReturnTo(
    const int nice
  ) noexcept
  {
    rlimit limit{};
    return ::getrlimit(RLIMIT_NICE, &limit) == 0 && static_cast<rlim_t>(20 - nice) <= limit.rlim_cur;
  }
} // namespace

platform::GiveWay::GiveWay(
  const Thread thread
) noexcept
{
  if (!gGiveWay) {
    return;
  }
  const auto self = static_cast<id_t>(::gettid());
  errno = 0;
  const int nice = ::getpriority(PRIO_PROCESS, self); // of this thread alone: here a thread has its own
  if (nice >= kNice) {
    return;
  }
  if (
    errno == 0 && (thread == Thread::OfThisAsync || MayReturnTo(nice)) && ::setpriority(PRIO_PROCESS, self, kNice) == 0
  ) {
    mBefore = nice;
    mLowered = Lowered::ByNice;
    return;
  }
  const sched_param none{};
  mBefore = ::sched_getscheduler(0);
  if (mBefore == SCHED_OTHER && ::sched_setscheduler(0, SCHED_BATCH, &none) == 0) {
    mLowered = Lowered::ByPriority;
  }
}

platform::GiveWay::~GiveWay()
{
  if (mLowered == Lowered::ByNice) {
    (void)::setpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()), mBefore); // refused for a thread that ends now
  } else if (mLowered == Lowered::ByPriority) {
    const sched_param none{};
    (void)::sched_setscheduler(0, mBefore, &none);
  }
}

#endif

#endif
