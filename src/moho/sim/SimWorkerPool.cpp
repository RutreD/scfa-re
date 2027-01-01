// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WorkerJobChunks.h"
#include "scfa/core/profiling/Profiler.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>

#include "legacy/math/X87Block.h"
#include "platform/FpControl.h"
#include "platform/SimulationThread.h"
#include "platform/SpinPause.h"
#include "platform/NumberText.h"

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/core/CpuBudget.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/SimWorkerOrder.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  int gSimDefaultWorkers = 0;

  namespace
  {
    /**
     * More workers than usable CPUs only adds contention.
     */
    constexpr unsigned int kMaxWorkers = 64u;

    /**
     * No setting gives this count: a pool that has it asks the system again at its next dispatch.
     */
    constexpr unsigned int kAskAgain = ~0u;

    /**
     * True on a thread while it is inside CSimWorkerPool::Run as the dispatcher, so a job body that
     * calls Run again takes the serial path instead of deadlocking on its own dispatch.
     */
    thread_local bool tIsDispatchingSimJob = false;

    /**
     * `/simworkers N` on the command line, otherwise the exe's default, leaving two CPUs for the main and sim threads.
     */
    [[nodiscard]] int CommandLineWorkerCount()
    {
      fa::vector<fa::string> args;
      if (CFG_GetArgOption("/simworkers", 1u, &args) && !args.empty()) {
        return std::max(0, platform::ReadInt(args[0].c_str()));
      }
      // Kept in `sim_Workers` until it is set again, so from the OS now; the clamp then sees the same count.
      const unsigned int cpus = ProcessCpusNow();
      return cpus > 2u ? std::min(gSimDefaultWorkers, static_cast<int>(cpus - 2u)) : 0;
    }

    /**
     * Clamps a requested worker count to [0, min(usable CPUs, kMaxWorkers)].
     */
    [[nodiscard]] unsigned int ClampWorkerCount(
      const int requested
    )
    {
      if (requested <= 0) {
        return 0u;
      }
      return std::min({static_cast<unsigned int>(requested), UsableProcessCpus(), kMaxWorkers});
    }

    /**
     * The serial path: the chunks of the parallel one, in order, on this thread.
     */
    void RunAlone(
      const std::size_t count,
      const std::size_t grain,
      const CSimWorkerPool::RangeFunction fn,
      void* const context
    )
    {
      for (std::size_t begin = 0; begin < count; begin += grain) {
        fn(context, begin, std::min(count, begin + grain));
      }
    }
  } // namespace

  int sim_Workers = -1;

  int lua_GcWorkers = -1;
  int gLuaGcDefaultWorkers = 0;

  TConVar<int> gTConVar_lua_GcWorkers(
    "lua_GcWorkers",
    "Above sim_Workers: the sim's Lua collections (parallel mark and sweep) run on this many threads of their own "
    "pool; 0 keeps them on the sim workers. Results are identical either way.",
    &lua_GcWorkers
  );

  bool sim_ParallelRecon = true;

  TConVar<bool> gTConVar_sim_ParallelRecon(
    "sim_ParallelRecon",
    "Refresh each army's recon blips on sim workers (when sim_Workers > 0).",
    &sim_ParallelRecon
  );

  bool sim_ParallelSync = true;

  TConVar<bool> gTConVar_sim_ParallelSync(
    "sim_ParallelSync",
    "Copy the sync packet's unit updates on sim workers (when sim_Workers > 0).",
    &sim_ParallelSync
  );

  int sim_WorkerJobDelayUs = 0;

  TConVar<int> gTConVar_sim_WorkerJobDelayUs(
    "sim_WorkerJobDelayUs",
    "Debug: microseconds a sim worker waits before each chunk it takes (0 = none). Stress test for "
    "parallel phases; results are identical with any value.",
    &sim_WorkerJobDelayUs
  );

  int sim_WorkerStartLimit = -1;

  TConVar<int> gTConVar_sim_WorkerStartLimit(
    "sim_WorkerStartLimit",
    "Debug: every worker pool acts as if the system refused each thread past this many (-1 = no limit), and with 0 the "
    "threads that read ahead, encode the normal map, move keyframe files, send the live replay, serve observers and "
    "predict the lobby's sim speed are refused too. "
    "Set it before they start; results are identical with any value.",
    &sim_WorkerStartLimit
  );

  void CheckWorkerStartLimit(
    const std::size_t started
  )
  {
    if (sim_WorkerStartLimit >= 0 && started >= static_cast<std::size_t>(sim_WorkerStartLimit)) {
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }
  }

  int sim_RefuseNeededThread = 0;

  TConVar<int> gTConVar_sim_RefuseNeededThread(
    "sim_RefuseNeededThread",
    "Debug: acts as if the system refused a thread that a game needs, each time it is started: 1 the simulation's, 2 "
    "the one that issues its beats, 3 the map reader, 4 the map's own load, 5 the desync recorder's, 6 the one for a "
    "replay's keyframe files, 7 the one that waits for more of a live replay (0 = none).",
    &sim_RefuseNeededThread
  );

  void CheckNeededThread(
    const ENeededThread thread
  )
  {
    if (sim_RefuseNeededThread == static_cast<int>(thread)) {
      throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }
  }

  TConVar<int> gTConVar_sim_Workers(
    "sim_Workers",
    "Worker threads for parallel sim phases; 0 runs every phase serially. Results are identical "
    "either way.",
    &sim_Workers
  );

  SFpuControlState SFpuControlState::Capture() noexcept
  {
    SFpuControlState state{};
#if SCFA_ARCH_X86 // math/rounding#control-registers
    std::uint16_t controlWord = 0;
    SCFA_X87("fnstcw %[controlWord]\n", ([controlWord] "=m"(controlWord)));
    state.mX87ControlWord = controlWord;
#endif
#if SCFA_ARCH_X86 || SCFA_ARCH_X64 // math/rounding#control-registers
    state.mMxcsr = platform::ReadMxcsr() & platform::kMxcsrControlMask;
#endif
#if SCFA_ARCH_ARM64 // math/rounding#control-registers
    state.mFpcr = platform::ReadFpcr();
#endif
    return state;
  }

  void SFpuControlState::Apply() const noexcept
  {
#if SCFA_ARCH_X86 // math/rounding#control-registers
    std::uint16_t controlWord = static_cast<std::uint16_t>(mX87ControlWord);
    SCFA_X87("fldcw %[controlWord]\n", (), [controlWord] "m"(controlWord));
#endif
#if SCFA_ARCH_X86 || SCFA_ARCH_X64 // math/rounding#control-registers
    platform::WriteMxcsr(
      (platform::ReadMxcsr() & ~platform::kMxcsrControlMask) | (mMxcsr & platform::kMxcsrControlMask)
    );
#endif
#if SCFA_ARCH_ARM64 // math/rounding#control-registers
    platform::WriteFpcr(mFpcr);
#endif
  }

  struct CSimWorkerPool::Impl
  {
    bool collector = false; // lua_GcWorkers: GetCollector's pool
    // Written by the dispatching thread, read by others too (the lobby's probe, the desync recorder).
    std::atomic<unsigned int> asked{0};       // what the setting asked for when the pool last took it
    std::atomic<bool> started{false};         // the system was asked for that many threads
    std::atomic<unsigned int> workerCount{0}; // the same, or fewer once the system refused some of them
    std::vector<std::thread> threads;

    std::mutex dispatchMutex; // one dispatcher at a time

    std::mutex mutex; // guards everything below except `chunks`
    std::condition_variable wake;
    std::condition_variable done;
    std::uint64_t generation = 0;
    bool stopping = false;

    struct SJob
    {
      std::uint32_t number = 0;
      RangeFunction fn = nullptr;
      void* context = nullptr; // valid while one of the job's chunks is claimed
      std::size_t count = 0;
      std::size_t grain = 1;
      std::size_t chunkCount = 0;
      SFpuControlState fpu{};
      scfa::RefusalRule refusal;         ///< the waiting thread's
      std::int64_t workerDelayTicks = 0; // sim_WorkerJobDelayUs in QueryPerformanceCounter ticks
      bool helpers = false;              // StartHelpers: no chunks, each worker runs `fn` once with `count` as its tag
    };
    SJob job; // the current one, under `mutex`; every thread works from its own copy
    CWorkerJobChunks chunks;

    std::mutex errorMutex;
    std::exception_ptr firstError;

    /**
     * StartAsync's dispatch, held until FinishAsync; touched only by the dispatching thread.
     */
    std::unique_lock<std::mutex> asyncDispatchLock;
    std::atomic<bool> asyncPending{false}; // also read by a thread that wants the workers to end

#if defined(SCFA_WORKER_ORDER_CHECK)
    /**
     * sim_WorkerOrderCheck: a job the dispatching thread runs alone. The workers never see it, so it is kept apart
     * from the fields above, which one that woke late may still read.
     */
    struct SOrderedJob
    {
      int order = 0; // the switch's value when the job was dispatched; 0: no such job
      RangeFunction fn = nullptr;
      void* context = nullptr;
      std::size_t count = 0;
      std::size_t grain = 1;

      /**
       * Runs every chunk once in the switch's order and returns the first error one threw.
       */
      [[nodiscard]] std::exception_ptr Run(
        const worker_order::EPlace place
      ) const
      {
        std::exception_ptr error;
        const std::size_t chunks = (count + grain - 1u) / grain;
        for (const std::size_t chunk :
             worker_order::NextOrder(order, reinterpret_cast<const void*>(fn), chunks, place)) {
          const std::size_t begin = chunk * grain;
          try {
            fn(context, begin, std::min(count, begin + grain));
          } catch (...) {
            if (!error) {
              error = std::current_exception();
            }
          }
        }
        return error;
      }
    };
    SOrderedJob asyncOrdered; // StartAsync's, until FinishAsync
    std::exception_ptr asyncOrderedError;
#endif

    /**
     * Makes this the current job and wakes the workers. Only while the job before it is done.
     */
    void Open(
      const std::size_t count,
      const std::size_t grain,
      const RangeFunction fn,
      void* const context,
      const bool helpers = false
    )
    {
      {
        const std::lock_guard<std::mutex> lock(mutex);
        ++generation;
        job = {
          .number = static_cast<std::uint32_t>(generation),
          .fn = fn,
          .context = context,
          .count = count,
          .grain = grain,
          .chunkCount = helpers ? 0u : (count + grain - 1u) / grain,
          .fpu = SFpuControlState::Capture(),
          .refusal = scfa::RefusalRule::Here(),
          .helpers = helpers,
        };
        if (sim_WorkerJobDelayUs > 0) {
          LARGE_INTEGER frequency{};
          ::QueryPerformanceFrequency(&frequency);
          job.workerDelayTicks = frequency.QuadPart * sim_WorkerJobDelayUs / 1000000;
        }
        firstError = nullptr;
        chunks.Begin(job.number, job.chunkCount);
      }
      wake.notify_all();
    }

    /**
     * The dispatching thread's part: takes chunks as long as there are some, then waits for those others claimed.
     */
    void HelpAndWait()
    {
      RunChunks(job);
      if (!chunks.Done()) {
        std::unique_lock<std::mutex> lock(mutex);
        done.wait(lock, [this] {
          return chunks.Done();
        });
      }
    }

    /**
     * Runs chunks of `job` until none is left to claim.
     */
    void RunChunks(
      const SJob& job
    )
    {
      const bool delayed = job.workerDelayTicks > 0 && IsSimWorkerThread();
      for (;;) {
        if (delayed) {
          LARGE_INTEGER start{};
          LARGE_INTEGER now{};
          ::QueryPerformanceCounter(&start);
          do {
            platform::SpinPause();
            ::QueryPerformanceCounter(&now);
          } while (now.QuadPart - start.QuadPart < job.workerDelayTicks);
        }
        const std::optional<std::size_t> chunk = chunks.Claim(job.number, job.chunkCount);
        if (!chunk) {
          return;
        }

        const std::size_t begin = *chunk * job.grain;
        const std::size_t end = std::min(job.count, begin + job.grain);
        try {
          SCFA_PROFILE_ZONE_NAMED("SimWorker Task");
          job.fn(job.context, begin, end);
        } catch (...) {
          const std::lock_guard<std::mutex> errorLock(errorMutex);
          if (!firstError) {
            firstError = std::current_exception();
          }
        }

        if (chunks.Finish()) {
          const std::lock_guard<std::mutex> lock(mutex);
          done.notify_all();
        }
      }
    }

    void WorkerMain(
      const unsigned int index,
      const SThreadPlacement placement,
      std::uint64_t seenGeneration
    )
    {
      tIsSimWorkerThread = true;
      char name[32];
      std::snprintf(name, sizeof(name), collector ? "SimGcWorker %u" : "SimWorker %u", index);
      scfa::SetThreadName(0xFFFFFFFFu, name);
      PlaceCurrentThread(placement);
      platform::SetUpSimulationThread(); // each job sets the rounding of its own dispatcher besides

      // `seenGeneration` is the generation current when this thread was started, so a pool that
      // was resized wakes it only for jobs dispatched after that.
      for (;;) {
        SJob own;
        {
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait(lock, [&] {
            return stopping || generation != seenGeneration;
          });
          if (stopping) {
            return;
          }
          seenGeneration = generation;
          own = job;
        }

        own.fpu.Apply();
        const scfa::WithRefusalRule refusals(own.refusal);
#if MOHO_SIM_AFFINITY_CHECKS
        if (!(SFpuControlState::Capture() == own.fpu)) {
          scfa::HandleAssertFailure(
            "invariant broken: sim worker failed to adopt the dispatcher's FPU control state", __LINE__, __FILE__
          );
        }
#endif
        if (own.helpers) {
          own.fn(own.context, own.count, own.count);
        } else {
          RunChunks(own);
        }
      }
    }

    /**
     * The placement of each worker comes from here, so that a worker reads no setting. The destructor joins the workers
     * when the program ends. On Windows exit() then holds a lock of the C runtime, and a worker that had only just
     * begun needed it, to build the static object behind the launch arguments: both stood for ever
     * (https://github.com/Draiget/scfa-re/issues/912).
     *
     * Where the system refuses a thread, the pool goes on with those it has, none included: every result is the same
     * with any number of them. It asks again when its setting changes or after GiveUpThreads.
     */
    void Start()
    {
      const unsigned int wanted = workerCount;
      started = true;
      threads.reserve(wanted);
      std::uint64_t startGeneration = 0;
      {
        const std::lock_guard<std::mutex> lock(mutex);
        startGeneration = generation;
      }
      const char* const kind = collector ? "collector" : "worker";
      try {
        for (unsigned int index = 0; index < wanted; ++index) {
          const SThreadPlacement placement =
            collector ? PlacementFor(EThreadRole::SimCollector) : PlacementFor(EThreadRole::SimWorker, index);
          CheckWorkerStartLimit(threads.size());
          threads.emplace_back([this, index, placement, startGeneration] {
            WorkerMain(index, placement, startGeneration);
          });
        }
      } catch (const std::system_error& error) {
        workerCount = static_cast<unsigned int>(threads.size());
        scfa::Warnf(
          "SimWorkerPool: the system gave %zu of %u %s threads (%s); the sim's thread does the rest of their work",
          threads.size(),
          wanted,
          kind,
          error.what()
        );
        return;
      }
      scfa::Logf("SimWorkerPool: started %u %s threads", wanted, kind);
    }

    /**
     * Starts the threads on first use. False: there are none, and the caller runs its job alone.
     */
    [[nodiscard]] bool Ready()
    {
      if (threads.empty() && workerCount > 0u) {
        Start();
      }
      return workerCount > 0u;
    }

    /**
     * Takes a new count from the setting: retires the old threads, the new ones start on demand.
     */
    void Take(
      const unsigned int wanted
    )
    {
      Stop();
      started = false;
      asked = wanted;
      workerCount = wanted;
    }

    /**
     * The thread count this pool should have now: `sim_Workers`, or `lua_GcWorkers` for the collectors' pool.
     */
    [[nodiscard]] unsigned int Wanted() const
    {
      if (collector) {
        if (lua_GcWorkers < 0) {
          const unsigned int cpus = ProcessCpusNow();
          lua_GcWorkers = cpus > 2u ? std::min(gLuaGcDefaultWorkers, static_cast<int>(cpus - 2u)) : 0;
        }
        return ClampWorkerCount(lua_GcWorkers);
      }
      if (sim_Workers < 0) {
        sim_Workers = CommandLineWorkerCount();
      }
      return ClampWorkerCount(sim_Workers);
    }

    void Stop()
    {
      {
        const std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
      }
      wake.notify_all();
      for (std::thread& thread : threads) {
        if (thread.joinable()) {
          thread.join();
        }
      }
      threads.clear();
      stopping = false;
    }
  };

  CSimWorkerPool::CSimWorkerPool(
    const bool collector
  )
    : mImpl(std::make_unique<Impl>())
  {
    mImpl->collector = collector;
    mImpl->Take(mImpl->Wanted());
  }

  CSimWorkerPool::~CSimWorkerPool()
  {
    mImpl->Stop();
  }

  bool CSimWorkerPool::ParallelEnabled()
  {
    if (sim_Workers < 0) {
      sim_Workers = CommandLineWorkerCount();
    }
    return sim_Workers > 0;
  }

  CSimWorkerPool& CSimWorkerPool::Get()
  {
    // On Windows its threads build no static object: `PlacementFor(EThreadRole`, `PlaceCurrentThread(placement);`.
    static CSimWorkerPool sPool(false);
    return sPool;
  }

  CSimWorkerPool& CSimWorkerPool::GetCollector()
  {
    // On Windows its threads build no static object: `PlacementFor(EThreadRole`, `PlaceCurrentThread(placement);`.
    static CSimWorkerPool sCollectorPool(true);
    return sCollectorPool;
  }

  unsigned int CSimWorkerPool::WorkerCount() const noexcept
  {
    return mImpl->workerCount;
  }

  unsigned int CSimWorkerPool::WantedWorkerCount() const
  {
    const unsigned int wanted = mImpl->Wanted();
    return wanted == mImpl->asked ? mImpl->workerCount.load() : wanted;
  }

  unsigned int CSimWorkerPool::AskedWorkerCount() const
  {
    return mImpl->Wanted();
  }

  bool CSimWorkerPool::CountIsKnown() const
  {
    const unsigned int wanted = mImpl->Wanted();
    return wanted == mImpl->asked && (wanted == 0u || mImpl->started);
  }

  bool CSimWorkerPool::GiveUpThreads()
  {
    if (IsSimWorkerThread() || tIsDispatchingSimJob) {
      return false; // inside a job
    }
    bool given = false;
    for (CSimWorkerPool* const pool : {&Get(), &GetCollector()}) {
      Impl& impl = *pool->mImpl;
      if (impl.asyncPending) {
        continue; // a job of this thread is out: its workers are in use
      }
      const std::lock_guard<std::mutex> dispatchLock(impl.dispatchMutex);
      if (!impl.threads.empty()) {
        given = true;
        impl.Take(0u);
        impl.asked = kAskAgain;
      }
    }
    return given;
  }

  void CSimWorkerPool::Run(
    const std::size_t count,
    std::size_t grain,
    const RangeFunction fn,
    void* const context
  )
  {
    if (count == 0u || fn == nullptr) {
      return;
    }
    if (grain == 0u) {
      grain = 1u;
    }

    Impl& impl = *mImpl;

    // `sim_Workers` (or `lua_GcWorkers` for the collectors' pool) changed since the last dispatch: retire the old
    // threads (none is inside a job, dispatches are serialized and this one has not started), new ones start below on
    // demand.
    if (!IsSimWorkerThread() && !tIsDispatchingSimJob) {
      const unsigned int wanted = impl.Wanted();
      if (wanted != impl.asked) {
        const std::lock_guard<std::mutex> dispatchLock(impl.dispatchMutex);
        impl.Take(wanted);
      }
    }

    // Serial path: no workers, a single chunk, a call from a worker, or a nested call from inside a
    // job on the dispatching thread. It walks the same chunk boundaries as the parallel path, so a
    // body that accumulates per chunk sees identical partitions either way.
    if (impl.workerCount == 0u || count <= grain || IsSimWorkerThread() || tIsDispatchingSimJob) {
      RunAlone(count, grain, fn, context);
      return;
    }

    std::unique_lock<std::mutex> dispatchLock(impl.dispatchMutex);
#if defined(SCFA_WORKER_ORDER_CHECK)
    if (const int order = sim_WorkerOrderCheck; order > 0) [[unlikely]] {
      tIsDispatchingSimJob = true;
      const std::exception_ptr error =
        Impl::SOrderedJob{order, fn, context, count, grain}.Run(worker_order::EPlace::Run);
      tIsDispatchingSimJob = false;
      if (error) {
        std::rethrow_exception(error);
      }
      return;
    }
#endif
    if (!impl.Ready()) {
      dispatchLock.unlock(); // the job may dispatch another
      RunAlone(count, grain, fn, context);
      return;
    }

    impl.Open(count, grain, fn, context);

    tIsDispatchingSimJob = true;
    impl.HelpAndWait();
    tIsDispatchingSimJob = false;

    if (impl.firstError) {
      std::rethrow_exception(impl.firstError);
    }
  }

  bool CSimWorkerPool::StartAsync(
    const std::size_t count,
    std::size_t grain,
    const RangeFunction fn,
    void* const context
  )
  {
    if (count == 0u || fn == nullptr) {
      return false;
    }
    if (grain == 0u) {
      grain = 1u;
    }

    Impl& impl = *mImpl;
    if (
      impl.asyncPending || IsSimWorkerThread() || tIsDispatchingSimJob || impl.workerCount == 0u || count <= grain ||
      impl.Wanted() != impl.asked
    ) {
      // Serial: the chunks run now, which is where the serial phase would run them.
      RunAlone(count, grain, fn, context);
      return false;
    }

    impl.asyncDispatchLock = std::unique_lock<std::mutex>(impl.dispatchMutex);
#if defined(SCFA_WORKER_ORDER_CHECK)
    if (const int order = sim_WorkerOrderCheck; order > 0) [[unlikely]] {
      impl.asyncOrdered = {order, fn, context, count, grain};
      impl.asyncPending = true;
      tIsDispatchingSimJob = true;
      if (worker_order::RunsEarly(order)) {
        impl.asyncOrderedError = impl.asyncOrdered.Run(worker_order::EPlace::Early);
      }
      return true;
    }
#endif
    if (!impl.Ready()) {
      impl.asyncDispatchLock.unlock();
      RunAlone(count, grain, fn, context);
      return false;
    }
    impl.Open(count, grain, fn, context);

    impl.asyncPending = true;
    tIsDispatchingSimJob = true;
    return true;
  }

  bool CSimWorkerPool::StartHelpers(
    const RangeFunction fn,
    void* const context,
    const std::uint32_t tag
  )
  {
    Impl& impl = *mImpl;
    if (
      impl.asyncPending || IsSimWorkerThread() || tIsDispatchingSimJob || impl.workerCount == 0u ||
      impl.Wanted() != impl.asked
    ) {
      return false;
    }

    impl.asyncDispatchLock = std::unique_lock<std::mutex>(impl.dispatchMutex);
    bool wake = true;
#if defined(SCFA_WORKER_ORDER_CHECK)
    wake = sim_WorkerOrderCheck <= 0; // the dispatching thread runs everything itself
#endif
    if (wake) {
      if (!impl.Ready()) {
        impl.asyncDispatchLock.unlock();
        return false;
      }
      impl.Open(tag, 1u, fn, context, true);
    }
    impl.asyncPending = true;
    tIsDispatchingSimJob = true;
    return true;
  }

  void CSimWorkerPool::FinishAsync()
  {
    Impl& impl = *mImpl;
    if (!impl.asyncPending) {
      return;
    }
#if defined(SCFA_WORKER_ORDER_CHECK)
    if (impl.asyncOrdered.order > 0) [[unlikely]] {
      if (!worker_order::RunsEarly(impl.asyncOrdered.order)) {
        impl.asyncOrderedError = impl.asyncOrdered.Run(worker_order::EPlace::Late);
      }
      impl.asyncOrdered = {};
      impl.asyncPending = false;
      tIsDispatchingSimJob = false;
      impl.asyncDispatchLock.unlock();
      if (const std::exception_ptr error = std::exchange(impl.asyncOrderedError, nullptr)) {
        std::rethrow_exception(error);
      }
      return;
    }
#endif

    impl.HelpAndWait();
    impl.asyncPending = false;
    tIsDispatchingSimJob = false;
    impl.asyncDispatchLock.unlock();

    if (impl.firstError) {
      std::rethrow_exception(impl.firstError);
    }
  }
} // namespace moho
