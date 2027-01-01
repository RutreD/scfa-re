// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the answer of macOS to ProcessUsage.h and ThreadUsage.h.

#include "platform/ProcessUsage.h"
#include "platform/ThreadUsage.h"

#include <cstddef>
#include <mach/mach.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/sysctl.h>

namespace platform::process
{
  Usage ReadUsage() noexcept
  {
    Usage usage;
    rusage spent{};
    if (::getrusage(RUSAGE_SELF, &spent) == 0) {
      const auto seconds = [](const timeval& time) {
        return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_usec) / 1e6;
      };
      usage.cpuSeconds = seconds(spent.ru_utime) + seconds(spent.ru_stime);
    }
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (::task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
      usage.memory = info.phys_footprint;
    }
    return usage;
  }

  std::uint64_t MemoryOfTheComputer() noexcept
  {
    std::uint64_t bytes = 0;
    std::size_t size = sizeof(bytes);
    return ::sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes : 0U;
  }
} // namespace platform::process

namespace platform
{
  ThreadClock ThreadClock::OfThisThread() noexcept
  {
    ThreadClock clock;
    clock.mThread = ::pthread_mach_thread_np(::pthread_self());
    return clock;
  }

  double ThreadClock::Seconds() const noexcept
  {
    thread_basic_info_data_t info{};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (
      mThread != 0 &&
      ::thread_info(
        static_cast<thread_act_t>(mThread), THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count
      ) == KERN_SUCCESS
    ) {
      const auto seconds = [](const time_value_t& time) {
        return static_cast<double>(time.seconds) + static_cast<double>(time.microseconds) / 1e6;
      };
      mLast = seconds(info.user_time) + seconds(info.system_time);
    }
    return mLast;
  }
} // namespace platform
