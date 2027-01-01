// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/core/CpuBudget.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <chrono>
#include <thread>

#include <Windows.h>

#include "moho/misc/StartupHelpers.h"
#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_POSIX // system/threads-and-programs#urgency-of-a-thread
#include "platform/posix/SystemPosix.h"
#endif

namespace moho
{
  namespace
  {
    [[nodiscard]] unsigned int ReadProcessCpus() noexcept
    {
#if SCFA_PLATFORM_POSIX // system/threads-and-programs#urgency-of-a-thread
      // The affinity mask holds CPUs 0-63 only, a Linux process can have more.
      if (const unsigned int count = platform::posix::ProcessCpuCount(); count != 0) {
        return count;
      }
#else
      DWORD_PTR processMask = 0;
      DWORD_PTR systemMask = 0;
      if (::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask) && processMask != 0) {
        return static_cast<unsigned int>(std::popcount(static_cast<std::uintptr_t>(processMask)));
      }
#endif
      return std::thread::hardware_concurrency();
    }

    [[nodiscard]] std::int64_t SteadyClockNs() noexcept
    {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
    }

    constinit CCpuBudget sProcessCpuBudget{&ReadProcessCpus, &SteadyClockNs};

    [[nodiscard]] unsigned int ReadAtLeastOne() noexcept
    {
      return std::max(ReadProcessCpus(), 1u);
    }

    /**
     * False when the process was started with `/nocpucountcache`; read once, as its arguments do not change.
     */
    [[nodiscard]] bool CacheEnabled() noexcept
    {
      static const bool sEnabled = !CFG_HasProcessArg("/nocpucountcache");
      return sEnabled;
    }
  } // namespace

  bool CCpuBudget::IsFresh(
    const std::int64_t readNs
  ) const noexcept
  {
    return mClock() - readNs < kRefreshPeriodNs;
  }

  unsigned int CCpuBudget::UsableCpus() noexcept
  {
    const std::int64_t readNs = mReadNs.load(std::memory_order_acquire);
    const unsigned int count = mCount.load(std::memory_order_relaxed);
    if (count != 0u && IsFresh(readNs)) [[likely]] {
      return count;
    }
    std::unique_lock<std::mutex> lock(mRefreshMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
      if (count != 0u) {
        // Another thread is asking the OS; the last answer serves until its answer is in.
        return count;
      }
      lock.lock();
    }
    // Another thread may have read the OS since this one looked; its answer serves while it is fresh.
    const unsigned int current = mCount.load(std::memory_order_relaxed);
    if (current != 0u && IsFresh(mReadNs.load(std::memory_order_relaxed))) {
      return current;
    }
    return Publish();
  }

  unsigned int CCpuBudget::Refresh() noexcept
  {
    const std::lock_guard<std::mutex> lock(mRefreshMutex);
    return Publish();
  }

  unsigned int CCpuBudget::Publish() noexcept
  {
    const unsigned int count = std::max(mRead(), 1u);
    // After the read, so the next read by age starts at least a period after this one ended.
    const std::int64_t now = mClock();
    mCount.store(count, std::memory_order_relaxed);
    mReadNs.store(now, std::memory_order_release);
    return count;
  }

  CCpuBudget& ProcessCpuBudget() noexcept
  {
    return sProcessCpuBudget;
  }

  unsigned int UsableProcessCpus()
  {
    return CacheEnabled() ? sProcessCpuBudget.UsableCpus() : ReadAtLeastOne();
  }

  unsigned int ProcessCpusNow() noexcept
  {
    return CacheEnabled() ? sProcessCpuBudget.Refresh() : ReadAtLeastOne();
  }

  bool SetProcessCpus(
    const std::uintptr_t mask
  ) noexcept
  {
    const bool set = ::SetProcessAffinityMask(::GetCurrentProcess(), static_cast<DWORD_PTR>(mask)) != FALSE;
    const int error = errno; // the caller reads it after a refusal (EAGAIN: a list of threads stayed incomplete)
    if (CacheEnabled()) {
      (void)sProcessCpuBudget.Refresh();
    }
    if (!set) {
      errno = error; // Refresh set it to the result of its own reading
    }
    return set;
  }
} // namespace moho
