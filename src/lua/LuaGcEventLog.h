// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

struct global_State;

namespace lua
{
  /**
   * x64 port test mode (plan 4.1a, verification V12).
   */
  [[nodiscard]] bool GcEventLogEnabled() noexcept;

  /**
   * f_luaopen: a new global_State takes the next creation index.
   */
  void GcEventLogRegisterState(const global_State* globalState) noexcept;

  /**
   * close_state: the global_State is about to be freed.
   */
  void GcEventLogUnregisterState(const global_State* globalState) noexcept;

  /**
   * luaM_realloc: one more allocator call on this global_State.
   */
  void GcEventLogCountRealloc(const global_State* globalState) noexcept;

  /**
   * luaC_collectgarbage, before the collection runs.
   */
  void GcEventLogCollection(const global_State* globalState, std::size_t nblocks, std::size_t threshold) noexcept;

  /**
   * Added in our engine implementation (headless --load-trace, issue #779): luaC_collectgarbage counts every full
   * collection the sim thread runs, the same ones `SCFA_LUAGC_TIMING` logs, in the same order.
   */
  void GcCountSimCollection() noexcept;

  /**
   * How many full collections the sim thread has run since the process started.
   */
  [[nodiscard]] std::uint64_t GcSimCollections() noexcept;

  /**
   * What the sim thread's full collections took while they were measured, added up.
   */
  struct SGcSimTimes
  {
    std::uint64_t markNanoseconds = 0;
    std::uint64_t sweepNanoseconds = 0; // checkSizes and the finalizers included
    std::uint64_t blocks = 0;           // the accounted bytes each collection started from
  };

  /**
   * Added in our engine implementation (issue #779): while on, GcTimer adds the times of every full collection the sim
   * thread runs to GcSimTimes, with or without `SCFA_LUAGC_TIMING`. It only reads clocks: when a collection runs and
   * what it does stay the same.
   */
  void GcMeasureSimCollections(bool on) noexcept;

  [[nodiscard]] SGcSimTimes GcSimTimes() noexcept;

  /**
   * Added in our engine implementation, measurement only: with `SCFA_LUAGC_TIMING=1` every collection the sim
   * thread runs logs the wall time of its phases,
   *
   *   [LUAGC-T] n=<count> nblocks=<accounted> mark=<ms> sweep=<ms> final=<ms> total mark=<ms> sweep=<ms> final=<ms>
   *
   * (`final` is checkSizes plus the finalizers; the totals are since the process started). It is
   * how `lua_ParallelMark` and `lua_ParallelSweep` are measured. Without the variable a timer takes the phases' times
   * only while GcMeasureSimCollections is on; without both it is two flag tests.
   */
  class GcTimer
  {
  public:
    enum EPhase : int
    {
      kMark = 0,
      kSweep,
      kFinalize,
      kPhaseCount
    };

    GcTimer(const global_State* globalState, std::size_t nblocks) noexcept;
    ~GcTimer();
    GcTimer(const GcTimer&) = delete;
    GcTimer& operator=(const GcTimer&) = delete;

    /**
     * Charges the time since the previous lap (or the start) to `phase`.
     */
    void Lap(EPhase phase) noexcept;

    /**
     * The timer of the collection running on this thread, if `SCFA_LUAGC_TIMING` times it.
     */
    [[nodiscard]] static GcTimer* Current() noexcept;

    /**
     * QueryPerformanceCounter now.
     */
    [[nodiscard]] static long long Now() noexcept;

    /**
     * `Now()` ticks in milliseconds.
     */
    [[nodiscard]] static double TicksToMs(long long ticks) noexcept;

    /**
     * Parallel sweep detail: its classify, mark-reset and serial replay times, live and dead objects.
     */
    void NoteSweep(
      long long classifyTicks,
      long long clearTicks,
      long long replayTicks,
      std::size_t live,
      std::size_t dead
    ) noexcept;

    /**
     * Adds `ticks` to the named sub-phase (a string literal) of this collection.
     */
    void Detail(const char* name, long long ticks) noexcept;

  private:
    std::size_t mBlocks = 0;
    long long mLast = 0; // QueryPerformanceCounter ticks; 0: not timing
    bool mLogs = false;  // SCFA_LUAGC_TIMING: a log line and the phases' details
    long long mPhaseTicks[kPhaseCount]{};
    long long mSweepTicks[3]{}; // NoteSweep: classify, clear, replay
    std::size_t mLive = 0;
    std::size_t mDead = 0;
    bool mSweepNoted = false;
    const char* mDetailNames[8]{};
    long long mDetailTicks[8]{};
    int mAb = -1; // SCFA_GC_AB: the setting this collection ran with (index), -1 without
  };
} // namespace lua
