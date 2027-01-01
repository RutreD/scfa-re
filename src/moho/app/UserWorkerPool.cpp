// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/UserWorkerPool.h"
#include "scfa/core/profiling/Profiler.h"
#include "moho/core/CpuBudget.h"
#include "moho/core/ThreadPlacement.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WorkerJobChunks.h"
#include "platform/GiveWay.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  namespace
  {
    constexpr unsigned int kMaxUserWorkers = 32u;
    constexpr unsigned int kDefaultUserWorkers = 6u;

    /**
     * Set on pool workers, and on the dispatcher while it runs chunks, so a nested dispatch runs
     * serially instead of waiting on itself.
     */
    thread_local bool tInsideUserJob = false;

    /**
     * Static initialisation runs on the main thread. (`THREAD_InitInvoke`, which would record it
     * too, has no caller.)
     */
    const DWORD sDispatcherThreadId = ::GetCurrentThreadId();
  } // namespace

  int user_Workers = -1;

  TConVar<int> gTConVar_user_Workers(
    "user_Workers",
    "Worker threads for parallel main-thread work (strategic icons, culling...): -1 = automatic, "
    "0 = everything on the main thread. Rendering only; never affects the simulation.",
    &user_Workers
  );

  TConVar<bool> gTConVar_user_GiveWay(
    "user_GiveWay",
    "Background work that no frame waits for gives way to the frame and the simulation when the processor is full. "
    "Never affects the simulation.",
    &platform::gGiveWay
  );

  struct CUserWorkerPool::Impl
  {
    unsigned int asked = 0;       // what the setting asked for when the pool last took it
    unsigned int workerCount = 0; // the same, or fewer once the system refused some of them
    std::vector<std::thread> threads;

    std::mutex mutex; // guards everything below except `chunks`
    std::condition_variable wake;
    std::condition_variable done;
    std::uint64_t generation = 0;
    bool stopping = false;

    struct SSide
    {
      CUserSideTask* task = nullptr;
      SFpuControlState fpu{};
      scfa::RefusalRule refusal; ///< the waiting thread's
    };
    std::vector<SSide> side; // started and taken by no thread yet, the oldest first

    struct SJob
    {
      std::uint32_t number = 0;
      RangeFunction fn = nullptr;
      void* context = nullptr; // valid while one of the job's chunks is claimed
      std::size_t count = 0;
      std::size_t grain = 1;
      std::size_t chunkCount = 0;
      SFpuControlState fpu{};
      scfa::RefusalRule refusal; ///< the waiting thread's
    };
    SJob job; // the current one, under `mutex`; every thread works from its own copy
    CWorkerJobChunks chunks;

    std::mutex errorMutex;
    std::exception_ptr firstError;

    /**
     * Makes this the current job and wakes the workers. Only while the job before it is done.
     */
    void Open(
      const std::size_t count,
      const std::size_t grain,
      const RangeFunction fn,
      void* const context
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
          .chunkCount = (count + grain - 1u) / grain,
          .fpu = SFpuControlState::Capture(),
          .refusal = scfa::RefusalRule::Here(),
        };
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
      for (;;) {
        const std::optional<std::size_t> chunk = chunks.Claim(job.number, job.chunkCount);
        if (!chunk) {
          return;
        }

        const std::size_t begin = *chunk * job.grain;
        try {
          SCFA_PROFILE_ZONE_NAMED("UserWorker Task");
          job.fn(job.context, begin, std::min(job.count, begin + job.grain));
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

    /**
     * A worker's part of a side task. The task is the main thread's again once `mutex` is let go.
     */
    void RunSide(
      const SSide& taken
    )
    {
      SCFA_PROFILE_ZONE_NAMED("UserWorker Side Task");
      taken.fpu.Apply();
      const scfa::WithRefusalRule refusals(taken.refusal);
      std::exception_ptr error;
      try {
        taken.task->mFunction(taken.task->mContext);
      } catch (...) {
        error = std::current_exception();
      }
      const std::lock_guard<std::mutex> lock(mutex);
      taken.task->mError = std::move(error);
      taken.task->mState = CUserSideTask::EState::Done;
      done.notify_all();
    }

    /**
     * Takes up a changed `user_Workers`; the threads start with the first work that needs them.
     */
    void Configure()
    {
      const unsigned int wanted = ConfiguredWorkerCount();
      if (wanted != asked) {
        Stop();
        asked = wanted;
        workerCount = wanted;
      }
    }

    void WorkerMain(
      const unsigned int index,
      const SThreadPlacement placement,
      std::uint64_t seenGeneration
    )
    {
      tInsideUserJob = true;
      char name[32];
      std::snprintf(name, sizeof(name), "UserWorker %u", index);
      scfa::SetThreadName(0xFFFFFFFFu, name);
      PlaceCurrentThread(placement);

      for (;;) {
        SJob own;
        {
          std::unique_lock<std::mutex> lock(mutex);
          wake.wait(lock, [&] {
            return stopping || generation != seenGeneration || !side.empty();
          });
          if (stopping) {
            return;
          }
          if (generation == seenGeneration) { // a job goes first: the main thread waits for it
            const SSide taken = side.front();
            side.erase(side.begin());
            taken.task->mState = CUserSideTask::EState::Running;
            lock.unlock();
            RunSide(taken);
            continue;
          }
          seenGeneration = generation;
          own = job;
        }

        own.fpu.Apply();
        const scfa::WithRefusalRule refusals(own.refusal);
        RunChunks(own);
      }
    }

    /**
     * Each worker is given its placement, for the reason given at CSimWorkerPool's Start; refused threads too.
     */
    void Start()
    {
      std::uint64_t startGeneration = 0;
      {
        const std::lock_guard<std::mutex> lock(mutex);
        startGeneration = generation;
      }
      threads.reserve(workerCount);
      try {
        for (unsigned int index = 0; index < workerCount; ++index) {
          const SThreadPlacement placement = PlacementFor(EThreadRole::UserWorker, index);
          CheckWorkerStartLimit(threads.size());
          threads.emplace_back([this, index, placement, startGeneration] {
            WorkerMain(index, placement, startGeneration);
          });
        }
      } catch (const std::system_error& error) {
        scfa::Warnf(
          "UserWorkerPool: the system gave %zu of %u worker threads (%s); the main thread does the rest of their work",
          threads.size(),
          workerCount,
          error.what()
        );
        workerCount = static_cast<unsigned int>(threads.size());
        return;
      }
      scfa::Logf("UserWorkerPool: started %u worker threads", workerCount);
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

  CUserWorkerPool::CUserWorkerPool()
    : mImpl(std::make_unique<Impl>())
  {}

  CUserWorkerPool::~CUserWorkerPool()
  {
    mImpl->Stop();
  }

  CUserWorkerPool& CUserWorkerPool::Get()
  {
    // On Windows its threads build no static object: `PlacementFor(EThreadRole`, `PlaceCurrentThread(placement);`.
    static CUserWorkerPool sPool;
    return sPool;
  }

  unsigned int CUserWorkerPool::ConfiguredWorkerCount()
  {
    if (user_Workers == 0) {
      return 0u;
    }
    const unsigned int cpus = UsableProcessCpus();
    if (user_Workers < 0) {
      return cpus > 2u ? std::min(cpus - 2u, kDefaultUserWorkers) : 0u;
    }
    return std::min({static_cast<unsigned int>(user_Workers), cpus, kMaxUserWorkers});
  }

  bool CUserWorkerPool::IsDispatcherThread() noexcept
  {
    return ::GetCurrentThreadId() == sDispatcherThreadId;
  }

  void CUserWorkerPool::Run(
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

    // Serial path: the same chunk boundaries as the parallel one.
    if (tInsideUserJob || !IsDispatcherThread()) {
      for (std::size_t begin = 0; begin < count; begin += grain) {
        fn(context, begin, std::min(count, begin + grain));
      }
      return;
    }

    Impl& impl = *mImpl;
    impl.Configure();
    if (impl.workerCount > 0u && count > grain && impl.threads.empty()) {
      impl.Start();
    }
    if (impl.workerCount == 0u || count <= grain) {
      for (std::size_t begin = 0; begin < count; begin += grain) {
        fn(context, begin, std::min(count, begin + grain));
      }
      return;
    }

    impl.Open(count, grain, fn, context);

    tInsideUserJob = true;
    impl.HelpAndWait();
    tInsideUserJob = false;

    if (impl.firstError) {
      std::rethrow_exception(impl.firstError);
    }
  }

  void CUserWorkerPool::Start(
    CUserSideTask& task,
    const CUserSideTask::Function fn,
    void* const context
  )
  {
    try {
      Finish(task); // started twice: nothing may work on its data any more, and what came of it is dropped
    } catch (...) {}
    if (fn == nullptr) {
      return;
    }
    task.mFunction = fn;
    task.mContext = context;
    task.mState = CUserSideTask::EState::Waiting;
    task.mError = nullptr;
    if (tInsideUserJob || !IsDispatcherThread()) {
      return;
    }
    Impl& impl = *mImpl;
    impl.Configure();
    if (impl.workerCount > 0u && impl.threads.empty()) {
      impl.Start();
    }
    if (impl.workerCount == 0u) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(impl.mutex);
      impl.side.push_back({.task = &task, .fpu = SFpuControlState::Capture(), .refusal = scfa::RefusalRule::Here()});
    }
    impl.wake.notify_one();
  }

  void CUserWorkerPool::Finish(
    CUserSideTask& task
  )
  {
    if (!task.Started()) {
      return;
    }
    Impl& impl = *mImpl;
    bool here = false;
    {
      std::unique_lock<std::mutex> lock(impl.mutex);
      here = task.mState == CUserSideTask::EState::Waiting;
      if (here) {
        std::erase_if(impl.side, [&task](const Impl::SSide& entry) {
          return entry.task == &task;
        });
      } else {
        impl.done.wait(lock, [&task] {
          return task.mState == CUserSideTask::EState::Done;
        });
      }
    }
    const CUserSideTask::Function fn = std::exchange(task.mFunction, nullptr);
    if (here) {
      fn(task.mContext);
      return;
    }
    if (task.mError) {
      std::rethrow_exception(std::exchange(task.mError, nullptr));
    }
  }
} // namespace moho
