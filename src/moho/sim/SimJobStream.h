// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace moho
{
  /**
   * Added in our engine implementation: an ordered stream of small sim jobs.
   *
   * CSimWorkerPool runs one batch whose items are all known up front. Some sim work only becomes
   * known one item at a time while the sim thread keeps going (a unit's pose update, queued when
   * its MotionTick reaches it). The stream takes those items one by one: `Enqueue` hands an item
   * to the sim workers and returns at once, the workers take items in queue order, and the sim
   * thread waits for an item only where its serial code would read what the item writes
   * (`Finish`, `FinishAll`).
   *
   * Contract, the same as CSimWorkerPool's: an item writes only state its own owner holds and reads
   * nothing another sim step changes before the item is finished; whatever it would read that can
   * change is copied into the item when it is queued. It must not call Lua, draw from the sim RNG,
   * create or destroy entities, or copy `WeakPtr`s / `LuaObject`s. Under that contract the result
   * is the serial result for any worker count and any timing.
   *
   * The stream holds the pool's async dispatch while it is open, so a CSimWorkerPool::Run on the
   * sim thread in the meantime runs serially. `Close` releases it; the next `Enqueue` opens the
   * stream again.
   *
   * Thread use: Enqueue, Finish, FinishAll and Close only on the sim thread.
   */
  class CSimJobStream
  {
  public:
    using JobFunction = void (*)(void* context);

    /**
     * Returned by Enqueue when the job already ran on the calling thread.
     */
    static constexpr std::int32_t kRanInline = -1;

    [[nodiscard]] static CSimJobStream& Get();

    CSimJobStream(const CSimJobStream&) = delete;
    CSimJobStream& operator=(const CSimJobStream&) = delete;
    ~CSimJobStream();

    /**
     * Queues `fn(context)` for the workers and returns its ticket.
     */
    std::int32_t Enqueue(JobFunction fn, void* context);

    /**
     * Returns once job `ticket` has run: runs it here if no worker has taken it yet, else waits.
     * A ticket from before the last Close returns at once (Close finished it).
     */
    void Finish(std::int32_t ticket);

    /**
     * Finishes every queued job; the stream stays open. The jobs no worker has taken yet run here, the newest first.
     */
    void FinishAll();

    /**
     * Finishes every queued job and releases the pool's async dispatch. The workers leave when they notice; nothing
     * waits for one that sleeps or has lost its core.
     */
    void Close();

    /**
     * Shows the workers every queued job now, whatever `sim_JobStreamPublishBatch` holds back (sim thread).
     */
    void Publish();

    /**
     * Drops job `ticket` if no thread has started it (it never runs) and returns true; returns false when it is
     * running or done. A ticket from before the last Close counts as done (sim thread).
     */
    bool TryDrop(std::int32_t ticket);

    /**
     * True when job `ticket` has finished (or was dropped, or is from before the last Close); never waits.
     */
    [[nodiscard]] bool IsDone(std::int32_t ticket) const;

    /**
     * Opens the stream now (the workers wake and wait for jobs), so the first job queued later is taken at once.
     * Nothing when it is open already or cannot use workers (sim thread).
     */
    void Warm();

    /**
     * True while jobs may be pending (between the first Enqueue that used the workers and Close).
     */
    [[nodiscard]] bool IsOpen() const noexcept;

    /**
     * Totals since start, counted on the sim thread; jobs the workers ran = queued - stolen.
     */
    struct SStats
    {
      std::uint64_t mQueued = 0;           // jobs handed to the stream
      std::uint64_t mStolen = 0;           // jobs the sim thread ran itself in Finish / FinishAll
      std::uint64_t mWaited = 0;           // jobs the sim thread waited for while a worker ran them
      std::uint64_t mWaitMicroseconds = 0; // time spent in those waits
      std::uint64_t mWakeCalls = 0;        // Enqueues that woke a sleeping worker (a system call)
      std::uint64_t mOpens = 0;            // Open calls (one pool StartHelpers / FinishAsync pair each)
    };
    [[nodiscard]] const SStats& Stats() const noexcept;

  private:
    CSimJobStream();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
  };
} // namespace moho
