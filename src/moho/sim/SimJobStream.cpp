// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimJobStream.h"

#include <atomic>
#include <exception>
#include <mutex>
#include <utility>
#include <vector>

#include <Windows.h>
#include "platform/SpinPause.h"

#include "scfa/core/profiling/Profiler.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimWorkerOrder.h"
#include "moho/sim/SimWorkerPool.h"

namespace moho
{
  bool sim_JobStreamPrefetch = true;
  TConVar<bool> gTConVar_sim_JobStreamPrefetch(
    "sim_JobStreamPrefetch",
    "Queueing a sim stream job loads the next slots for writing ahead of time; same jobs, same "
    "results. Read when the stream opens.",
    &sim_JobStreamPrefetch
  );

  int sim_JobStreamPublishBatch = 4;
  TConVar<int> gTConVar_sim_JobStreamPublishBatch(
    "sim_JobStreamPublishBatch",
    "Sim stream jobs are shown to the workers this many at a time (1 = each one at once); a wait "
    "or a close shows the rest first. Same jobs, same results. Read when the stream opens.",
    &sim_JobStreamPublishBatch
  );

  bool sim_JobStreamFinishAllSteal = true;
  TConVar<bool> gTConVar_sim_JobStreamFinishAllSteal(
    "sim_JobStreamFinishAllSteal",
    "Finishing all sim stream jobs runs the ones no worker has taken yet on the sim thread first, "
    "the newest first, and then waits for the workers' (0 = finishes them oldest first, waiting "
    "while a worker runs one). Same jobs, same results. Read when the stream opens.",
    &sim_JobStreamFinishAllSteal
  );

  int sim_WorkerSpinBackoff = 32;
  TConVar<int> gTConVar_sim_WorkerSpinBackoff(
    "sim_WorkerSpinBackoff",
    "An idle sim stream worker waits up to this many pause instructions between two looks at the job counters, "
    "doubling from one while it finds nothing (1 = look after every pause). Fewer looks leave the counters to the sim "
    "thread that publishes jobs. Same jobs, same results. Read when the stream opens.",
    &sim_WorkerSpinBackoff
  );

  namespace
  {
    /**
     * Jobs the stream holds before it closes and opens again (a beat queues one per moving unit).
     */
    constexpr std::uint32_t kCapacity = 1u << 16;

    /**
     * Rounds an idle worker spins before it sleeps; a beat queues a job every few microseconds, and
     * waking a sleeper is a system call on the sim thread.
     */
    constexpr unsigned int kSpinRounds = 16384u;

    constexpr std::size_t kCacheLine = 64u;

    enum : std::uint64_t
    {
      kQueued = 0,
      kRunning = 1,
      kDone = 2,
      kStateMask = 3,
    };

    /**
     * A slot's state together with the round (one Open to its Close) it belongs to: a worker that comes late from an
     * earlier round can't take the job that stands there now.
     */
    [[nodiscard]] constexpr std::uint64_t StateIn(
      const std::uint32_t round,
      const std::uint64_t state
    ) noexcept
    {
      return static_cast<std::uint64_t>(round) << 2u | state;
    }

    [[nodiscard]] constexpr bool IsDoneState(
      const std::uint64_t state
    ) noexcept
    {
      return (state & kStateMask) == kDone;
    }

    [[nodiscard]] constexpr std::uint32_t RoundOf(
      const std::uint64_t next
    ) noexcept
    {
      return static_cast<std::uint32_t>(next >> 32u);
    }

    /**
     * One cache line per slot: the sim thread writes the next slot while a worker runs this one.
     */
    struct alignas(
      kCacheLine
    ) Slot
    {
      CSimJobStream::JobFunction fn = nullptr;
      void* context = nullptr;
      std::atomic<std::uint64_t> state{kDone}; // StateIn
    };

    void SpinFor(
      const std::int64_t ticks
    )
    {
      LARGE_INTEGER start{};
      LARGE_INTEGER now{};
      ::QueryPerformanceCounter(&start);
      do {
        platform::SpinPause();
        ::QueryPerformanceCounter(&now);
      } while (now.QuadPart - start.QuadPart < ticks);
    }
  } // namespace

  struct CSimJobStream::Impl
  {
    std::vector<Slot> slots = std::vector<Slot>(kCapacity);

    /**
     * Written by the sim thread only.
     */
    bool open = false;
    std::uint32_t epoch = 0;           // bumped by every Open; a ticket is (epoch << 16) | index
    std::uint32_t finishedPrefix = 0;  // every job below this index is done
    std::uint32_t round = 1;           // the open round, or the next one; every Close raises it
    std::uint32_t written = 0;         // slots filled; `published` trails it by less than `publishBatch`
    std::uint32_t publishBatch = 1;    // sim_JobStreamPublishBatch, read when the stream opens
    bool prefetchSlots = false;        // sim_JobStreamPrefetch, read when the stream opens
    bool finishAllSteals = false;      // sim_JobStreamFinishAllSteal, read when the stream opens

    // Read when the stream opens; atomic because a worker of the round before may still read them.
    std::atomic<std::int64_t> workerDelayTicks{0}; // sim_WorkerJobDelayUs
    std::atomic<unsigned int> spinBackoffMax{1u};  // sim_WorkerSpinBackoff

#if defined(SCFA_WORKER_ORDER_CHECK)
    int orderCheck = 0;         // sim_WorkerOrderCheck, read when the stream opens; above 0 no worker takes a job
    std::uint32_t earlyEnd = 0; // sim_WorkerOrderCheck, odd: the published jobs below this index have run
#endif

    /**
     * Separate lines: the sim thread writes `published`, the workers fight over `next`.
     */
    alignas(kCacheLine) std::atomic<std::uint32_t> published{0}; // jobs the workers may take
    // The round, then the next job a worker claims. A claim compares both, so a worker of an earlier round gets nothing
    // and leaves: Close waits for the jobs only, never for a worker to wake up and go.
    alignas(kCacheLine) std::atomic<std::uint64_t> next{std::uint64_t{1} << 32u};
    /**
     * A worker about to sleep counts itself in `sleepers`, then looks at `published` once more; the
     * sim thread stores `published`, then looks at `sleepers` (all seq_cst). One of the two sees
     * the other, so a job is never left with every worker asleep. `signal` is what they sleep on,
     * bumped only when someone sleeps.
     */
    alignas(kCacheLine) std::atomic<std::uint32_t> signal{0};
    std::atomic<unsigned int> sleepers{0};

    std::mutex errorMutex;
    std::exception_ptr firstError;

    SStats stats; // sim thread only
    std::int64_t qpcFrequency = [] {
      LARGE_INTEGER frequency{};
      ::QueryPerformanceFrequency(&frequency);
      return frequency.QuadPart;
    }();

    /**
     * Runs job `index` of round `ofRound` unless another thread took it first; true when this call ran it.
     */
    bool RunSlot(
      const std::uint32_t index,
      const std::uint32_t ofRound
    )
    {
      Slot& slot = slots[index];
      std::uint64_t expected = StateIn(ofRound, kQueued);
      if (!slot.state.compare_exchange_strong(expected, StateIn(ofRound, kRunning), std::memory_order_acq_rel)) {
        return false;
      }
      try {
        slot.fn(slot.context);
      } catch (...) {
        const std::lock_guard<std::mutex> lock(errorMutex);
        if (!firstError) {
          firstError = std::current_exception();
        }
      }
      slot.state.store(StateIn(ofRound, kDone), std::memory_order_release);
      return true;
    }

    /**
     * A worker's part in round `ofRound`: runs jobs until the round is closed.
     */
    void WorkerLoop(
      const std::uint32_t ofRound
    )
    {
      const std::int64_t delayTicks = workerDelayTicks.load(std::memory_order_relaxed);
      const unsigned int maxPauses = spinBackoffMax.load(std::memory_order_relaxed);
      unsigned int idleRounds = 0;
      unsigned int pauses = 1u; // sim_WorkerSpinBackoff: pauses before the next look, doubling while idle
      for (;;) {
        std::uint64_t claim = next.load(std::memory_order_acquire);
        if (RoundOf(claim) != ofRound) {
          return;
        }
        const std::uint32_t index = static_cast<std::uint32_t>(claim);
        if (index < published.load(std::memory_order_acquire)) {
          idleRounds = 0;
          pauses = 1u;
          if (delayTicks > 0) {
            SpinFor(delayTicks);
          }
          if (next.compare_exchange_weak(claim, claim + 1u, std::memory_order_acq_rel)) {
            SCFA_PROFILE_ZONE_NAMED("SimStream Job");
            (void)RunSlot(index, ofRound);
          }
          continue;
        }
        if (idleRounds < kSpinRounds) {
          // The rounds before sleeping count pauses, as before; only the looks between them thin out.
          for (unsigned int i = 0; i < pauses; ++i) {
            platform::SpinPause();
          }
          idleRounds += pauses;
          if (pauses < maxPauses) {
            pauses *= 2u;
          }
          continue;
        }
        idleRounds = 0;
        const std::uint32_t seenSignal = signal.load(std::memory_order_seq_cst);
        sleepers.fetch_add(1u, std::memory_order_seq_cst);
        claim = next.load(std::memory_order_seq_cst);
        if (
          RoundOf(claim) != ofRound || static_cast<std::uint32_t>(claim) < published.load(std::memory_order_seq_cst)
        ) {
          sleepers.fetch_sub(1u, std::memory_order_seq_cst);
          continue;
        }
        signal.wait(seenSignal, std::memory_order_seq_cst);
        sleepers.fetch_sub(1u, std::memory_order_seq_cst);
      }
    }

    static void DrainEntry(
      void* const context,
      const std::size_t ofRound,
      std::size_t
    )
    {
      static_cast<Impl*>(context)->WorkerLoop(static_cast<std::uint32_t>(ofRound));
    }

#if defined(SCFA_WORKER_ORDER_CHECK)
    /**
     * sim_WorkerOrderCheck: runs the jobs of [begin, end) nobody has run or dropped, here and in the switch's order.
     */
    void RunInOrder(
      const std::uint32_t begin,
      const std::uint32_t end,
      const worker_order::EPlace place
    )
    {
      std::vector<std::uint32_t> waiting;
      for (std::uint32_t index = begin; index < end; ++index) {
        if (slots[index].state.load(std::memory_order_relaxed) == StateIn(round, kQueued)) {
          waiting.push_back(index);
        }
      }
      if (waiting.empty()) {
        return;
      }
      const void* const phase = reinterpret_cast<const void*>(slots[waiting.front()].fn);
      std::size_t turn = 0;
      for (const std::size_t at : worker_order::NextOrder(orderCheck, phase, waiting.size(), place)) {
        worker_order::NoteJob(reinterpret_cast<const void*>(slots[waiting[at]].fn), at != turn++);
        if (RunSlot(waiting[at], round) && place == worker_order::EPlace::Late) {
          ++stats.mStolen;
        }
      }
      worker_order::EndDispatch(phase);
    }

    /**
     * sim_WorkerOrderCheck, odd values: the jobs published since the last call run now, as idle workers would run
     * them.
     */
    void RunPublishedEarly()
    {
      if (orderCheck > 0 && worker_order::RunsEarly(orderCheck)) [[unlikely]] {
        const std::uint32_t end = published.load(std::memory_order_relaxed);
        RunInOrder(std::exchange(earlyEnd, end), end, worker_order::EPlace::Early);
      }
    }
#endif

    /**
     * Shows the workers every filled slot.
     */
    void PublishWritten()
    {
      if (published.load(std::memory_order_relaxed) == written) {
        return;
      }
      published.store(written, std::memory_order_seq_cst);
      WakeSleepers(false);
#if defined(SCFA_WORKER_ORDER_CHECK)
      RunPublishedEarly();
#endif
    }

    /**
     * After a store to `published` or `next`: wakes sleeping workers, if there are any.
     */
    void WakeSleepers(
      const bool all
    )
    {
      if (sleepers.load(std::memory_order_seq_cst) == 0u) {
        return;
      }
      ++stats.mWakeCalls;
      signal.fetch_add(1u, std::memory_order_seq_cst);
      if (all) {
        signal.notify_all();
      } else {
        signal.notify_one();
      }
    }

    bool Open()
    {
      CSimWorkerPool& pool = CSimWorkerPool::Get();
      std::int64_t delayTicks = 0;
      if (sim_WorkerJobDelayUs > 0) {
        LARGE_INTEGER frequency{};
        ::QueryPerformanceFrequency(&frequency);
        delayTicks = frequency.QuadPart * sim_WorkerJobDelayUs / 1000000;
      }
      workerDelayTicks.store(delayTicks, std::memory_order_relaxed);
      publishBatch = sim_JobStreamPublishBatch > 1 ? static_cast<std::uint32_t>(sim_JobStreamPublishBatch) : 1u;
      prefetchSlots = sim_JobStreamPrefetch;
      finishAllSteals = sim_JobStreamFinishAllSteal;
      spinBackoffMax.store(
        sim_WorkerSpinBackoff > 1 ? static_cast<unsigned int>(sim_WorkerSpinBackoff) : 1u, std::memory_order_relaxed
      );
#if defined(SCFA_WORKER_ORDER_CHECK)
      orderCheck = sim_WorkerOrderCheck;
      earlyEnd = 0;
#endif
      published.store(0u, std::memory_order_relaxed); // `next` stands at job 0 of `round` since the last Close
      written = 0;
      finishedPrefix = 0;
      if (!pool.StartHelpers(&DrainEntry, this, round)) {
        return false;
      }
      open = true;
      epoch = (epoch + 1u) & 0x7FFFu;
      ++stats.mOpens;
      return true;
    }

    void Finish(
      const std::uint32_t index
    )
    {
      Slot& slot = slots[index];
      if (IsDoneState(slot.state.load(std::memory_order_acquire))) {
        return;
      }
      // A slot no worker can see yet runs here; the ones before it go to the workers first.
      PublishWritten();
      if (RunSlot(index, round)) {
        ++stats.mStolen;
        return; // no worker had taken it: ran here, as the serial code would have
      }
      SCFA_PROFILE_ZONE_NAMED("SimStream Wait");
      LARGE_INTEGER start{};
      LARGE_INTEGER end{};
      ::QueryPerformanceCounter(&start);
      while (!IsDoneState(slot.state.load(std::memory_order_acquire))) {
        platform::SpinPause();
      }
      ::QueryPerformanceCounter(&end);
      ++stats.mWaited;
      stats.mWaitMicroseconds += static_cast<std::uint64_t>((end.QuadPart - start.QuadPart) * 1000000 / qpcFrequency);
    }

    void FinishAll()
    {
      PublishWritten();
      const std::uint32_t end = written;
      // The jobs no worker has claimed yet run here first, the newest first, while the workers claim theirs from the
      // oldest on (`next`); only then does this thread wait, for the jobs the workers still run. Finishing the oldest
      // first waited while a worker ran it, and left the jobs behind it to the workers as they came free.
#if defined(SCFA_WORKER_ORDER_CHECK)
      if (orderCheck > 0) [[unlikely]] {
        RunInOrder(finishedPrefix, end, worker_order::EPlace::Late); // leaves the lines below nothing to run
      }
#endif
      if (finishAllSteals) {
        for (std::uint32_t index = end;
             index > finishedPrefix && index > static_cast<std::uint32_t>(next.load(std::memory_order_acquire));
             --index) {
          if (RunSlot(index - 1u, round)) {
            ++stats.mStolen;
          }
        }
        // Every job from the claim index on has run by now. Moving the index past them spares the workers claiming
        // each in turn, ahead of the jobs queued next.
        const std::uint64_t past = static_cast<std::uint64_t>(round) << 32u | end;
        std::uint64_t claim = next.load(std::memory_order_acquire);
        while (claim < past && !next.compare_exchange_weak(claim, past, std::memory_order_acq_rel)) {
          // A worker claimed one meanwhile; `claim` now holds the index it left.
        }
      }
      for (std::uint32_t index = finishedPrefix; index < end; ++index) {
        Finish(index);
      }
      finishedPrefix = end;
    }

    void Close()
    {
      if (!open) {
        return;
      }
      FinishAll();
      // Every job is done. The workers find the next round's number and leave whenever they get to it.
      ++round;
      next.store(static_cast<std::uint64_t>(round) << 32u, std::memory_order_seq_cst);
      WakeSleepers(true);
      open = false;
      CSimWorkerPool::Get().FinishAsync();

      std::exception_ptr error;
      {
        const std::lock_guard<std::mutex> lock(errorMutex);
        error = firstError;
        firstError = nullptr;
      }
      if (error) {
        std::rethrow_exception(error);
      }
    }
  };

  CSimJobStream::CSimJobStream()
    : mImpl(std::make_unique<Impl>())
  {}

  CSimJobStream::~CSimJobStream() = default;

  CSimJobStream& CSimJobStream::Get()
  {
    // Never destroyed: a worker may still be leaving the last round while the program ends.
    static CSimJobStream* const sStream = new CSimJobStream();
    return *sStream;
  }

  std::int32_t CSimJobStream::Enqueue(
    const JobFunction fn,
    void* const context
  )
  {
    Impl& impl = *mImpl;
    if (IsSimWorkerThread() || !CSimWorkerPool::ParallelEnabled()) {
      fn(context);
      return kRanInline;
    }
    if (impl.open && impl.written == kCapacity) {
      impl.Close();
    }
    if (!impl.open && !impl.Open()) {
      fn(context);
      return kRanInline;
    }

    const std::uint32_t index = impl.written;
    if (impl.prefetchSlots && index + 2u < kCapacity) {
      // The slot two ahead was last written by the worker that ran it: fetch it for writing now.
      __builtin_prefetch(&impl.slots[index + 2u], 1);
    }
    Slot& slot = impl.slots[index];
    slot.fn = fn;
    slot.context = context;
    slot.state.store(StateIn(impl.round, kQueued), std::memory_order_relaxed);
    impl.written = index + 1u;
    if (impl.written - impl.published.load(std::memory_order_relaxed) >= impl.publishBatch) {
      impl.published.store(impl.written, std::memory_order_seq_cst);
      impl.WakeSleepers(false);
#if defined(SCFA_WORKER_ORDER_CHECK)
      impl.RunPublishedEarly();
#endif
    }
    ++impl.stats.mQueued;
    return static_cast<std::int32_t>((impl.epoch << 16) | index);
  }

  void CSimJobStream::Finish(
    const std::int32_t ticket
  )
  {
    Impl& impl = *mImpl;
    // A ticket from before the last Close is done: Close finished every job.
    if (ticket < 0 || !impl.open || (static_cast<std::uint32_t>(ticket) >> 16) != impl.epoch) {
      return;
    }
    impl.Finish(static_cast<std::uint32_t>(ticket) & 0xFFFFu);
  }

  void CSimJobStream::FinishAll()
  {
    if (mImpl->open) {
      mImpl->FinishAll();
    }
  }

  void CSimJobStream::Close()
  {
    mImpl->Close();
  }

  bool CSimJobStream::TryDrop(
    const std::int32_t ticket
  )
  {
    Impl& impl = *mImpl;
    if (ticket < 0 || !impl.open || (static_cast<std::uint32_t>(ticket) >> 16) != impl.epoch) {
      return false;
    }
    std::uint64_t expected = StateIn(impl.round, kQueued);
    return impl.slots[static_cast<std::uint32_t>(ticket) & 0xFFFFu].state.compare_exchange_strong(
      expected, StateIn(impl.round, kDone), std::memory_order_acq_rel
    );
  }

  bool CSimJobStream::IsDone(
    const std::int32_t ticket
  ) const
  {
    const Impl& impl = *mImpl;
    if (ticket < 0 || !impl.open || (static_cast<std::uint32_t>(ticket) >> 16) != impl.epoch) {
      return true;
    }
    return IsDoneState(impl.slots[static_cast<std::uint32_t>(ticket) & 0xFFFFu].state.load(std::memory_order_acquire));
  }

  void CSimJobStream::Warm()
  {
    Impl& impl = *mImpl;
    if (!impl.open && !IsSimWorkerThread() && CSimWorkerPool::ParallelEnabled()) {
      (void)impl.Open();
    }
  }

  void CSimJobStream::Publish()
  {
    if (mImpl->open) {
      mImpl->PublishWritten();
    }
  }

  bool CSimJobStream::IsOpen() const noexcept
  {
    return mImpl->open;
  }

  const CSimJobStream::SStats& CSimJobStream::Stats() const noexcept
  {
    return mImpl->stats;
  }
} // namespace moho
