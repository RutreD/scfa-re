// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

namespace moho
{
  /**
   * Added in our engine implementation (issue #633): the number of CPUs the process may run on, which
   * sizes the worker pools. The pools look at it at every dispatch, so it is kept here rather than asked
   * of the OS each time: read at the first call, again at once when the changes made in our engine
   * implementation the process's CPUs (`SetProcessCpus`), and otherwise once it is `kRefreshPeriodNs` old,
   * so a change made from outside is still seen and two reads that age brings are at least that far apart.
   * Once there is an answer, no caller waits for another's read of the OS: it takes the last answer
   * meanwhile.
   * No result depends on it: a pool walks the same chunks whatever its worker count.
   */
  class CCpuBudget
  {
  public:
    /**
     * The OS's answer: the CPUs the process may run on.
     */
    using ReadFunction = unsigned int (*)() noexcept;
    /**
     * A monotonic clock, in nanoseconds.
     */
    using ClockFunction = std::int64_t (*)() noexcept;

    static constexpr std::int64_t kRefreshPeriodNs = 100'000'000;

    constexpr CCpuBudget(
      const ReadFunction read,
      const ClockFunction clock
    ) noexcept
      : mRead(read)
      , mClock(clock)
    {}

    /**
     * At least 1.
     */
    [[nodiscard]] unsigned int UsableCpus() noexcept;

    /**
     * Asks the OS now and returns its answer.
     */
    unsigned int Refresh() noexcept;

  private:
    /**
     * True when an answer read at `readNs` is younger than `kRefreshPeriodNs`, by the clock read now.
     */
    [[nodiscard]] bool IsFresh(std::int64_t readNs) const noexcept;

    /**
     * Reads the OS, then the clock, and publishes the answer; the caller holds `mRefreshMutex`.
     */
    unsigned int Publish() noexcept;

    ReadFunction mRead;
    ClockFunction mClock;
    /**
     * The answer and when it was read. `Publish` stores the count, then the time with release; a caller
     * loads the time with acquire, then the count, so it never pairs a time with an older count.
     */
    std::atomic<unsigned int> mCount{0}; // 0: not read yet
    std::atomic<std::int64_t> mReadNs{0};
    /**
     * One reader of the OS at a time, so an older answer never replaces a newer one.
     */
    std::mutex mRefreshMutex;
  };

  /**
   * The process's budget, read through `GetProcessAffinityMask`, on POSIX through `platform::posix::ProcessCpuCount`.
   */
  [[nodiscard]] CCpuBudget& ProcessCpuBudget() noexcept;

  /**
   * Added in our engine implementation (issue #633): the CPUs the worker pools may use now, at least 1.
   */
  [[nodiscard]] unsigned int UsableProcessCpus();

  /**
   * The OS's answer now, at least 1: for a count that is kept. Unless `/nocpucountcache`, it is also
   * `ProcessCpuBudget`'s answer from then on, so a count derived from it and the pools' agree.
   */
  [[nodiscard]] unsigned int ProcessCpusNow() noexcept;

  /**
   * Added in our engine implementation (issue #633): the engine's way to change the process's CPUs (`--cpus`,
   * `/singleproc`, Lua's `SetProcessAffinityMask`).
   */
  [[nodiscard]] bool SetProcessCpus(std::uintptr_t mask) noexcept;
} // namespace moho
