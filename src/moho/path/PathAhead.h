// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace moho
{
  class CAiPathFinder;
  class CAiPathNavigator;
  class PathQueue;
  class Sim;

  /**
   * Added in our engine implementation (`sim_ParallelPath`, 64-bit, with sim workers): the armies' path searches run
   * ahead on the sim workers while their army's task stages go on.
   *
   * A navigator queues its path finder on its army's path queue during the army's tick (CAiPathFinder::QueueSearch),
   * and the army's `PathQueue::Work` serves the queue at the end of the same tick. While the armies tick, each queued
   * finder's search is handed to a sim stream worker at once: it runs to its end on the worker's own search state and
   * writes nothing the sim reads; the result path, the expansions spent, the closest cell, every traversability answer
   * the search asked for and the finder inputs it read are kept. A dirty cluster stops it (the search on its turn
   * rebuilds the cluster and is charged for it).
   *
   * On the army's turn, `Work` takes a search run ahead while its finder is the one the serial loop would start (the
   * queue's front, nothing in flight), nothing wrote the finder since it was queued, the inputs are the same, no
   * cluster was dirtied since, every traversability answer is the same when asked again now, and the budget left is
   * larger than its expansions (so the serial search would end within this tick). Taking it does what the serial loop
   * does around the search: the query begins, the budget and counters end as the search left them, and the path is
   * handed to the traveler in the same call. Anything else is served by the serial loop from there. The same paths
   * reach the same travelers in the same order on the same tick.
   *
   * Before the sim thread writes a finder (PATH_AheadFinderWrite), a cluster map, or the unit occupation grid, or Lua
   * calls an engine function, the searches that may read it finish.
   */
  extern bool sim_ParallelPath;

  /**
   * `sim_ParallelPathCheck`: the searches still run ahead, but every search runs on its turn as well and a kept one
   * that would have been taken is compared with it (`PATHAHEAD mismatch` lines, counts every 500 armies phases).
   */
  extern bool sim_ParallelPathCheck;

  /**
   * `sim_ParallelPathJobLinks`, `sim_ParallelPathNoWait`, `sim_ParallelPathWarm`, `sim_ParallelPathCancel`
   * (docs/reference/SWITCHES.md).
   */
  extern bool sim_ParallelPathJobLinks;
  extern bool sim_ParallelPathNoWait;
  extern bool sim_ParallelPathWarm;
  extern bool sim_ParallelPathCancel;
  extern bool sim_ParallelPathBarrierCancel;

  /**
   * `sim_PathAheadAcrossTicks` (with `sim_ParallelPath`): before the first army ticks, one job per path queue with work
   * runs the queue's whole next `Work`: the search in flight goes on in the queue's own state, with a list that puts it
   * back, and the queued ones follow until the budget is spent. On the army's turn each search of the pass is taken
   * while it is the next one, its finder was not written, its inputs are the same, and every cluster and every
   * traversability answer it read is the same when asked again now. The first one
   * that fails, and all after it, are left to the serial loop. A pass no worker has started by then is dropped. What a
   * pass did not hand over is put back before the armies phase ends, so nothing outside of it (a keyframe, a save, a
   * checksum) sees a queue ahead of its turn.
   *
   * `sim_PathAheadDirtyClusters`: a pass that meets a cluster to rebuild builds it for itself, for the usual charge,
   * and goes on. On the turn the map rebuilds the same clusters in the same order from what was computed.
   *
   * `sim_PathAheadAcrossTicksCheck`: every search that would be taken also runs on its turn and is compared, its path
   * or the whole search state (`PATHPASS mismatch` lines, counts every 500 armies phases).
   */
  extern bool sim_PathAheadAcrossTicks;
  extern bool sim_PathAheadDirtyClusters;
  extern bool sim_PathAheadAcrossTicksCheck;

  /**
   * `sim_PathAheadExpected` (with `sim_PathAheadAcrossTicks`): a navigator that waits out a countdown, before its first
   * request or after a search that failed, will ask on a known tick. What it will ask for is worked out on a copy of it
   * (`WouldAsk`) as the first army ticks, on that tick and on the one before, and searched on a copy of its path
   * finder. On the turn that search is taken as one of a pass is: when the navigator did ask, for the same, and
   * everything the search read is the same.
   */
  extern bool sim_PathAheadExpected;

  /**
   * `sim_PathAheadReadingCalls` (with `sim_PathAheadAcrossTicks`): a script's call of an engine function that only
   * reads leaves the passes running. The checks of the passes cover it: a search they spoiled would differ.
   */
  extern bool sim_PathAheadReadingCalls;

  /**
   * `navigator` will most likely ask for a path in `steps` steps.
   */
  void PATH_AheadWatch(CAiPathNavigator& navigator, std::int32_t steps);

  /**
   * `navigator` goes away.
   */
  void PATH_AheadUnwatch(CAiPathNavigator& navigator);

  /**
   * `finder` goes away, and its unit may: no search on a copy of it reads the unit any more.
   */
  void PATH_AheadFinderGone(const CAiPathFinder& finder);

  /**
   * `sim_PathAheadQueued` (with `sim_PathAheadAcrossTicks`): a search that is queued while the armies tick runs ahead
   * as one of a pass does, on a copy of its finder: writes to the finder wait for nothing, it rebuilds clusters for
   * itself, and one that a worker still runs on its turn is waited for, as it is nearer to its end than a new one.
   */
  extern bool sim_PathAheadQueued;

  /**
   * `sim_PathWorkLater` (with `sim_PathAheadAcrossTicks`): on an army's turn whose next search a worker still runs, the
   * armies after it tick first; the queues are served in the armies' order as their searches end, and at the latest
   * when the armies phase ends or something they read or write is about to be used (PATH_FinishArmyWork): before a
   * script calls an engine function, a navigator or its path states are read, or a search runs at once. What the
   * armies feed to the checksum meanwhile is held back behind what the queues feed to it.
   *
   * `sim_PathWorkLaterCheck`: every queue waits until something serves it, also when its searches are done, so a use
   * of what it writes that serves nothing changes the game on every run, not only when a worker was slow. The
   * traversability around the waiting finders is asked when a queue is left waiting and again when it goes on
   * (`PATHLATER mismatch` lines).
   */
  extern bool sim_PathWorkLater;
  extern bool sim_PathWorkLaterCheck;

  /**
   * Serves `queue` on its army's turn, now or later in this armies phase.
   */
  void PATH_ArmyWork(Sim& sim, PathQueue& queue, int budget);

  /**
   * Every queue whose turn has passed is served now.
   */
  void PATH_FinishArmyWork();

  /**
   * Something other than its path queue is about to read or change `navigator`: its queue is served first if its turn
   * passed.
   */
  void PATH_BeforeNavigatorUse(const CAiPathNavigator& navigator);

  /**
   * What the passes did so far (sim thread), for tests.
   */
  struct SPathPassCounts
  {
    std::uint64_t mTaken = 0;            ///< searches handed over
    std::uint64_t mContinued = 0;        ///< of them, those that were in flight
    std::uint64_t mBuilt = 0;            ///< clusters the map rebuilt from a pass
    std::uint64_t mPutBack = 0;          ///< passes whose search in flight went back
    std::uint64_t mFinderWritten = 0;    ///< refused, as the ones below: the finder was written
    std::uint64_t mBudget = 0;           ///< the turn had less to spend
    std::uint64_t mClusters = 0;         ///< a cluster changed
    std::uint64_t mAnswers = 0;          ///< a traversability answer changed
    std::uint64_t mRecorded = 0;         ///< records (sim_PathReplay) kept of searches that a pass ran
    std::uint64_t mRecordsTaken = 0;     ///< of them, handed over to a later search
    std::uint64_t mRecordsChecked = 0;   ///< with sim_PathReplayCheck: of them, compared with the search
    std::uint64_t mRecordMismatches = 0; ///< with sim_PathReplayCheck: records that differ
    std::uint64_t mExpected = 0;         ///< searches run ahead of being asked for (sim_PathAheadExpected)
    std::uint64_t mExpectedTaken = 0;    ///< of them, handed over
    std::uint64_t mExpectedOther = 0;    ///< of them, those whose navigator asked for something else
    std::uint64_t mExpectedKept = 0;     ///< searches run in the armies phase before, still good in this one
    std::uint64_t mMismatches = 0;       ///< with sim_PathAheadAcrossTicksCheck: searches that differ
    std::uint64_t mSettles = 0;          ///< barriers that ended every pass that still ran
    std::uint64_t mReadingCalls = 0;     ///< script calls let through while a search ran (sim_PathAheadReadingCalls)
    std::uint64_t mLater = 0;            ///< turns that ended after a later army's tick (sim_PathWorkLater)
    std::uint64_t mLaterMismatches = 0;  ///< with sim_PathWorkLaterCheck: answers that changed meanwhile
    std::uint64_t mJobs = 0;             ///< searches run ahead as they were queued (sim_ParallelPath)
    std::uint64_t mJobsTaken = 0;        ///< of them, handed over
    std::uint64_t mJobsWritten = 0;      ///< of them, refused: the finder was written
    std::uint64_t mJobsFound = 0;        ///< with sim_ParallelPathCheck: finders' own searches compared with all
    std::uint64_t mJobMismatches = 0;    ///< with sim_ParallelPathCheck: searches or finders' notes that differ

    [[nodiscard]] SPathPassCounts operator-(
      const SPathPassCounts& other
    ) const noexcept
    {
      return {
        mTaken - other.mTaken,
        mContinued - other.mContinued,
        mBuilt - other.mBuilt,
        mPutBack - other.mPutBack,
        mFinderWritten - other.mFinderWritten,
        mBudget - other.mBudget,
        mClusters - other.mClusters,
        mAnswers - other.mAnswers,
        mRecorded - other.mRecorded,
        mRecordsTaken - other.mRecordsTaken,
        mRecordsChecked - other.mRecordsChecked,
        mRecordMismatches - other.mRecordMismatches,
        mExpected - other.mExpected,
        mExpectedTaken - other.mExpectedTaken,
        mExpectedOther - other.mExpectedOther,
        mExpectedKept - other.mExpectedKept,
        mMismatches - other.mMismatches,
        mSettles - other.mSettles,
        mReadingCalls - other.mReadingCalls,
        mLater - other.mLater,
        mLaterMismatches - other.mLaterMismatches,
        mJobs - other.mJobs,
        mJobsTaken - other.mJobsTaken,
        mJobsWritten - other.mJobsWritten,
        mJobsFound - other.mJobsFound,
        mJobMismatches - other.mJobMismatches,
      };
    }
  };
  [[nodiscard]] SPathPassCounts PATH_PassCounts() noexcept;

  /**
   * Before the armies tick (sim thread).
   */
  void PATH_BeginArmiesPhase(Sim& sim);

  /**
   * Before army `armyIndex` ticks: its job is finished or dropped.
   */
  void PATH_BeforeArmyTick(std::size_t armyIndex);

  /**
   * After the armies tick: every job finished or dropped, the kept searches forgotten.
   */
  void PATH_EndArmiesPhase();

  /**
   * `finder` was just queued on its army's path queue (end of CAiPathFinder::QueueSearch): its search may run ahead.
   */
  void PATH_AheadQueued(CAiPathFinder& finder);

  /**
   * The sim thread is about to write `finder`: a search of it running ahead finishes first and is not taken.
   * `structural`: a list or unit the search walks changes, so a running search finishes first.
   */
  void PATH_AheadFinderWrite(const CAiPathFinder& finder, bool structural = false);

  /**
   * True while jobs may be running (sim thread writes it, any thread reads it).
   */
  extern std::atomic<bool> gPathAheadActive;

  /**
   * What makes the sim thread wait for the searches running ahead (counted per cause).
   */
  enum class EPathAheadWrite : int
  {
    ClusterMap = 0,
    LuaCall = 1,
    UnitGrid = 2,
  };

  /**
   * Out of line part of PATH_AheadBarrier.
   */
  void PATH_AheadBarrierSlow(EPathAheadWrite cause) noexcept;

  /**
   * The sim thread is about to write what a search running ahead may read: those searches finish first.
   */
  inline void PATH_AheadBarrier(
    const EPathAheadWrite cause
  ) noexcept
  {
    if (gPathAheadActive.load(std::memory_order_relaxed)) {
      PATH_AheadBarrierSlow(cause);
    }
  }
} // namespace moho
