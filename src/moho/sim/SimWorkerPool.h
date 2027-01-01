// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <system_error>
#include <type_traits>

#include "moho/sim/SimThreadRole.h"

namespace moho
{
  /**
   * Added in our engine implementation: the floating-point control state that sim arithmetic runs
   * under.
   *
   * The Sim thread sets 24-bit x87 precision (`_controlfp(_PC_24, _MCW_PC)` in
   * `CSimDriver::ThreadCreateSim`) and inherits the default SSE MXCSR. A new thread starts with
   * the CRT defaults instead, so a sim job run there could round differently from the serial path.
   * That is a desync. Every CSimWorkerPool job therefore runs under the dispatching thread's state,
   * captured at dispatch.
   */
  struct SFpuControlState
  {
    std::uint32_t mX87ControlWord; // FNSTCW: precision, rounding, exception masks (0 on non-x86 targets)
    std::uint32_t mMxcsr;          // SSE control bits only, the sticky exception flags dropped (0 on ARM64)
    std::uint64_t mFpcr;           // ARM64's FPCR: rounding, flush-to-zero, default NaN, traps (0 elsewhere)

    /**
     * Reads the calling thread's control registers (platform/FpControl.h).
     */
    [[nodiscard]] static SFpuControlState Capture() noexcept;

    /**
     * Loads this state into the calling thread's floating-point control registers.
     */
    void Apply() const noexcept;

    [[nodiscard]] friend bool operator==(const SFpuControlState&, const SFpuControlState&) noexcept = default;
  };

  /**
   * Added in our engine implementation: fixed worker pool for data-parallel sim phases.
   *
   * The contract is "execution order may vary, commit order may not":
   * - A job body may read shared sim state but writes only to storage owned by its own items.
   * - It must not draw from the sim RNG, create or destroy entities, call Lua, or create or copy
   *   `WeakPtr`s / `LuaObject`s. `MOHO_ASSERT_NOT_SIM_WORKER` enforces the last two in Debug.
   * - The caller then commits the per-item results serially, in item order.
   *
   * Determinism guarantees:
   * - Chunk boundaries depend only on `count` and `grain`, never on the worker count.
   * - Every chunk runs under the dispatcher's floating-point state (SFpuControlState).
   * - The same job with 0 workers (fully serial) and with N workers produces identical results.
   *   Checking exactly that is the determinism test for any parallel phase.
   *
   * These follow from the contract, and only as far as every body keeps it: the pool can't check a body, and played
   * replays show the phases and games they ran, not all there could be. How the pool keeps its part:
   * - `Run` cuts [0, count) every `grain` items; `RunAlone`, for no worker, walks the same pieces in order.
   * - `CWorkerJobChunks` gives each piece to one thread, once, and only to threads that hold the current job.
   * - `Run`, and `FinishAsync` after `StartAsync`, return after the last piece, so the caller's commit never overlaps
   *   a body.
   * - `StartHelpers` promises none of this: its bodies can start late or still run after `FinishAsync`. `CSimJobStream`
   *   uses it and keeps the order itself: a slot is taken by one thread, once, and `Finish` waits for its jobs to end.
   * - An error is the exception: it ends the job early with no worker, after the other pieces with some.
   * - The Lua collections keep another rule, as their marking and their sweep cut some jobs by the number of threads
   *   and mark shared objects: what is marked is what can be reached, whoever comes to it first, and the sim's thread
   *   frees the rest in the lists' order (`lua_ParallelMark`, `lua_ParallelSweep`, `lua_GcUpdate`).
   *
   * Worker count: the `sim_Workers` console variable, seeded from `/simworkers N` on the command
   * line, otherwise `gSimDefaultWorkers`. 0 runs every job inline on the caller, the original serial path.
   * A changed value takes effect at the next dispatch. Threads are created on first use.
   */

  /**
   * Added in our engine implementation: `sim_Workers`, a user-side (process-local) console
   * variable. It is never sent to the sim, so clients may differ; parallel phases produce the
   * serial result either way. -1 until first use, then the `/simworkers` value
   * (`gSimDefaultWorkers` when absent).
   */
  extern int sim_Workers;

  /**
   * Added in our engine implementation: the worker count without `/simworkers`. 0 unless the exe sets it before the
   * first sim: the game runs with workers (4), and with 2 the hidden copy that plays a replay ahead of its viewer
   * (`--keyframe-prepare`) and the server (issue #529: they shorten the 70-tick Lua collection that holds a beat's
   * views), while headless stays serial, as a full machine runs slower with them. Either way at most the process's
   * CPUs less two.
   */
  extern int gSimDefaultWorkers;

  /**
   * Added in our engine implementation: `lua_GcWorkers`, user-side like `sim_Workers`. Above `sim_Workers`, the sim's
   * Lua collections (parallel mark and sweep) run on that many threads of their own pool; 0 keeps them on the sim
   * workers. A collection's result does not depend on how many threads run it. -1 until first use, then
   * `gLuaGcDefaultWorkers`, at most the process's CPUs less two.
   */
  extern int lua_GcWorkers;
  /**
   * Added in our engine implementation: `lua_GcWorkers` when unset. 0 unless the exe sets it: the game and editor ask
   * for 8.
   */
  extern int gLuaGcDefaultWorkers;

  /**
   * Added in our engine implementation: per-phase switches, user-side like `sim_Workers`, so any
   * parallel phase can be forced back to its serial path for bisection. They only matter while
   * `sim_Workers > 0`.
   */
  extern bool sim_ParallelRecon;
  extern bool sim_ParallelSync;
  extern bool sim_ParallelCoords;          // Sim.cpp: the coordinate pass on workers
  extern bool sim_ParallelUnitSyncRefresh; // Sim.cpp: units' own sync blocks refreshed on workers

  /**
   * Added in our engine implementation, debug only: microseconds a worker thread waits before each
   * chunk it takes (0, the default, waits nothing). The dispatching thread takes the first chunks
   * itself and the workers come in late, so chunks overlap in other combinations than they do
   * without it: a chunk that touches state another chunk owns shows up as a checksum mismatch
   * instead of passing by luck. Results must not change with any value.
   */
  extern int sim_WorkerJobDelayUs;

  /**
   * Added in our engine implementation, debug only: every worker pool acts as if the system refused each thread past
   * this many (-1, the default: no such limit). Results must not change with any value.
   */
  extern int sim_WorkerStartLimit;

  /**
   * Added in our engine implementation: throws what a refused thread throws when `sim_WorkerStartLimit` allows no
   * more than the `started` a pool has. A thread that only helps, outside the pools, asks with 0.
   */
  void CheckWorkerStartLimit(std::size_t started);

  /**
   * Added in our engine implementation: the threads that `CSimWorkerPool::StartNeededThread` starts, by the number
   * `sim_RefuseNeededThread` has for each.
   */
  enum class ENeededThread : int
  {
    Sim = 1,         // makes the sim and runs its beats
    Beats = 2,       // issues the beats
    MapReader = 3,   // loads the game's rules and map
    MapLoad = 4,     // loads the map while the rules are built
    Recorder = 5,    // writes what a desync report needs
    ReplayFiles = 6, // packs and deletes a replay's keyframe files
    LiveReplay = 7,  // waits for more of a live replay
  };

  /**
   * Added in our engine implementation, debug only: the `ENeededThread` that every start of acts as if the system
   * refused it, also after the worker pools gave up theirs (0, the default: none).
   */
  extern int sim_RefuseNeededThread;

  /**
   * Added in our engine implementation: throws what a refused thread throws when `sim_RefuseNeededThread` names it.
   */
  void CheckNeededThread(ENeededThread thread);

  /**
   * GUARDED(sim-parity): the result does not depend on the number of threads.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/threads-and-memory.md#work-on-several-threads
   * - **Differs:** each computer has another number of cores, and a thread stops at another moment in each run.
   * - **Right:** the result of one thread.
   * - **Use:** moho::CSimWorkerPool and moho::CSimJobStream: a job writes only what is its own, and the results are
   *   taken in the order of the items.
   * - **Never:** a std::thread of its own for the simulation.
   * - **Test:** WorkerPoolCounts.AnyNumberOfHelpersInEitherPoolGivesTheSerialResult,
   *   SimJobStream.EveryJobRunsOnceWithFinishFinishAllAndCloseAmongTheJobs
   */
  class CSimWorkerPool
  {
  public:
    using RangeFunction = void (*)(void* context, std::size_t begin, std::size_t end);

    [[nodiscard]] static CSimWorkerPool& Get();

    /**
     * True when parallel phases should run: `sim_Workers`, resolved from `/simworkers` on first
     * call, is above 0. Callers test this before taking a phase's parallel path.
     */
    [[nodiscard]] static bool ParallelEnabled();

    /**
     * Added in our engine implementation (`lua_GcWorkers`): the pool the sim's Lua collections run on when
     * `lua_GcWorkers` asks for more threads than `sim_Workers`; idle on every other beat.
     */
    [[nodiscard]] static CSimWorkerPool& GetCollector();

    CSimWorkerPool(const CSimWorkerPool&) = delete;
    CSimWorkerPool& operator=(const CSimWorkerPool&) = delete;
    ~CSimWorkerPool();

    /**
     * Worker threads this pool will use (0 = every job runs serially on the calling thread). Once it started them,
     * those the system really gave it.
     */
    [[nodiscard]] unsigned int WorkerCount() const noexcept;

    /**
     * Added in our engine implementation: ends the threads of both pools, for a caller to whom the system refused a
     * thread the game can't do without. The pools ask for theirs again at their next dispatch. False when they had
     * none to give, or a job is out.
     */
    static bool GiveUpThreads();

    /**
     * Added in our engine implementation: calls `start`, which starts a thread the game can't do without. When the
     * system refuses it, the pools' threads end and it is called once more; its second error is the caller's.
     */
    template <class TStart>
    static void StartNeededThread(
      const ENeededThread thread,
      TStart&& start
    )
    {
      try {
        CheckNeededThread(thread);
        start();
        return;
      } catch (const std::system_error&) {
        if (!GiveUpThreads()) {
          throw;
        }
      }
      CheckNeededThread(thread);
      start();
    }

    /**
     * Added in our engine implementation: the thread count the next dispatch takes: what its console variable asks
     * for now, or fewer when the system refused some of just that many.
     */
    [[nodiscard]] unsigned int WantedWorkerCount() const;

    /**
     * Added in our engine implementation: what its console variable asks for now, whatever the system gave.
     */
    [[nodiscard]] unsigned int AskedWorkerCount() const;

    /**
     * Added in our engine implementation: true once the pool asked the system for that many threads, so that
     * `WorkerCount` is what it got; also when it asks for none.
     */
    [[nodiscard]] bool CountIsKnown() const;

    /**
     * Runs `fn(context, begin, end)` over [0, count) in chunks of `grain` items. The calling thread helps, and the call
     * returns once every chunk has finished. - If a chunk throws.
     */
    void Run(std::size_t count, std::size_t grain, RangeFunction fn, void* context);

    /**
     * Starts `fn(context, begin, end)` over [0, count) on the workers and returns at once. The calling thread takes no
     * chunk until `FinishAsync`, where it helps with the chunks left and waits for the rest.
     */
    bool StartAsync(std::size_t count, std::size_t grain, RangeFunction fn, void* context);

    /**
     * Wakes the workers to run `fn(context, tag, tag)` once each and returns; false, and nobody runs it, where
     * `StartAsync` would run its chunks here. `FinishAsync` ends the dispatch without waiting for them, so `fn` may
     * start or still run after it: it needs `tag` to see that it came late, and a `context` that stays. It must not
     * throw.
     */
    bool StartHelpers(RangeFunction fn, void* context, std::uint32_t tag);

    /**
     * Ends the dispatch `StartAsync` or `StartHelpers` began (nothing when none is pending); rethrows a chunk's error.
     */
    void FinishAsync();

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

  private:
    explicit CSimWorkerPool(bool collector);

    struct Impl;
    std::unique_ptr<Impl> mImpl;
  };
} // namespace moho
