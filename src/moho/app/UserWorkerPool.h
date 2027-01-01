// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <exception>
#include <memory>
#include <type_traits>

namespace moho
{
  /**
   * Added in our engine implementation: `user_Workers`, a process-local console variable giving
   * the worker threads CUserWorkerPool may use for main-thread (user-side) jobs: -1 (the
   * default) picks min(usable CPUs - 2, 6), 0 runs every job inline on the main thread. Nothing
   * a user-side job computes reaches the simulation, so this never affects a checksum.
   */
  extern int user_Workers;

  /**
   * Added in our engine implementation: `ren_ParallelCull`, user-side. Run large view queries
   * (visible meshes and decals, fog-of-war circles) on CUserWorkerPool. The results and their
   * order are exactly the serial ones.
   */
  extern bool ren_ParallelCull;

  /**
   * Added in our engine implementation: one piece of work a worker of CUserWorkerPool does while the main thread goes
   * on (`Start`), until the main thread wants the result (`Finish`). It has to outlive the work: a static, or a member.
   */
  class CUserSideTask
  {
  public:
    using Function = void (*)(void* context);

    CUserSideTask() = default;
    CUserSideTask(const CUserSideTask&) = delete;
    CUserSideTask& operator=(const CUserSideTask&) = delete;

    /**
     * True from `Start` to the end of `Finish`. The main thread's to ask.
     */
    [[nodiscard]] bool Started() const noexcept
    {
      return mFunction != nullptr;
    }

  private:
    friend class CUserWorkerPool;

    enum class EState
    {
      Waiting, // no thread has it
      Running, // a worker does it
      Done,
    };

    Function mFunction = nullptr;
    void* mContext = nullptr;
    EState mState = EState::Waiting; // under the pool's mutex
    std::exception_ptr mError;
  };

  /**
   * Added in our engine implementation: fork-join pool for data-parallel work on the main
   * (render/UI) thread, separate from CSimWorkerPool so neither side ever waits on the other's
   * jobs.
   *
   * The contract matches CSimWorkerPool's: a job body reads shared state that nothing writes during
   * the job and writes only storage owned by its own items; the caller merges per-chunk results in
   * chunk order afterwards, so the result is the serial result whatever the worker count. Job
   * bodies must not run Lua, touch D3D, create or copy `WeakPtr`s / `LuaObject`s, or change any
   * container the main thread shares. Allocation is allowed (the engine heap is thread-safe and
   * user-side addresses never reach the sim).
   *
   * Chunks run under the dispatching thread's x87/SSE control state, so floating-point results are
   * bit-identical to the serial path.
   *
   * The pool has one dispatcher: the main thread. `Run` from any other thread (the scenario
   * loader collecting its blueprint Lua state, say) runs serially, since two dispatchers would
   * overwrite each other's job.
   */
  class CUserWorkerPool
  {
  public:
    using RangeFunction = void (*)(void* context, std::size_t begin, std::size_t end);

    [[nodiscard]] static CUserWorkerPool& Get();

    CUserWorkerPool(const CUserWorkerPool&) = delete;
    CUserWorkerPool& operator=(const CUserWorkerPool&) = delete;
    ~CUserWorkerPool();

    /**
     * Worker threads the next dispatch will use (0 = serial), after resolving `user_Workers`.
     */
    [[nodiscard]] static unsigned int ConfiguredWorkerCount();

    /**
     * True on the main thread, the only thread whose dispatches use the workers.
     */
    [[nodiscard]] static bool IsDispatcherThread() noexcept;

    /**
     * Runs `fn(context, begin, end)` over [0, count) in chunks of `grain` items; the calling thread helps. Returns once
     * every chunk has finished; the first exception a chunk threw is rethrown here.
     */
    void Run(std::size_t count, std::size_t grain, RangeFunction fn, void* context);

    /**
     * `Run` over a callable taking `(std::size_t begin, std::size_t end)`.
     */
    template <class Body>
    void ParallelFor(
      const std::size_t count,
      const std::size_t grain,
      Body&& body
    )
    {
      using BodyType = std::remove_reference_t<Body>;
      Run(count, grain, [](void* const context, const std::size_t begin, const std::size_t end) {
        (*static_cast<BodyType*>(context))(begin, end);
      }, const_cast<void*>(static_cast<const void*>(std::addressof(body))));
    }

    /**
     * Gives `fn(context)` to a worker and returns at once. The contract of a job body holds, and what it reads and
     * writes is the task's own until `Finish`. With no worker to give it to, `Finish` does the work.
     */
    void Start(CUserSideTask& task, CUserSideTask::Function fn, void* context);

    /**
     * Returns once the work is done, here if no worker took it yet; what it threw is rethrown. Nothing if not started.
     */
    void Finish(CUserSideTask& task);

  private:
    CUserWorkerPool();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
  };
} // namespace moho
