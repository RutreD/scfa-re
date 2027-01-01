// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace moho
{
  /**
   * Added in our engine implementation: hands out the chunks of a worker pool's current job and counts the finished
   * ones.
   *
   * A chunk is claimed together with the number of the job it belongs to. A thread that wakes late for a job, or loses
   * its core before it claims anything, finds the number changed and gets nothing. So the dispatching thread waits for
   * the claimed chunks only, never for a thread that does no work.
   */
  class CWorkerJobChunks
  {
  public:
    /**
     * Opens job `number` with `chunks` chunks (below 2^32). Only after the job before it is `Done`.
     */
    void Begin(
      const std::uint32_t number,
      const std::size_t chunks
    ) noexcept
    {
      mLeft.store(chunks, std::memory_order_relaxed);
      mNext.store(static_cast<std::uint64_t>(number) << 32u, std::memory_order_release);
    }

    /**
     * The next chunk of job `number`, which has `chunks`; nothing once all are claimed or another job is open.
     */
    [[nodiscard]] std::optional<std::size_t> Claim(
      const std::uint32_t number,
      const std::size_t chunks
    ) noexcept
    {
      std::uint64_t next = mNext.load(std::memory_order_relaxed);
      while (static_cast<std::uint32_t>(next >> 32u) == number) {
        const std::size_t chunk = static_cast<std::uint32_t>(next);
        if (chunk >= chunks) {
          break;
        }
        if (mNext.compare_exchange_weak(next, next + 1u, std::memory_order_acquire, std::memory_order_relaxed)) {
          return chunk;
        }
      }
      return std::nullopt;
    }

    /**
     * Reports a claimed chunk as finished; true for the job's last one.
     */
    [[nodiscard]] bool Finish() noexcept
    {
      return mLeft.fetch_sub(1u, std::memory_order_acq_rel) == 1u;
    }

    /**
     * Whether every chunk has finished; their writes are visible to the caller then.
     */
    [[nodiscard]] bool Done() const noexcept
    {
      return mLeft.load(std::memory_order_acquire) == 0u;
    }

  private:
    std::atomic<std::uint64_t> mNext{0}; // job number, then the next chunk
    std::atomic<std::size_t> mLeft{0};
  };
} // namespace moho
