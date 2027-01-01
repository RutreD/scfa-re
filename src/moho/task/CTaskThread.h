// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <vector>

#include "scfa/core/reflection/Reflection.h"
#include "platform/PlatformDefines.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class SerConstructResult;
}

namespace moho
{
  class CTask;
  class CTaskThread;
  class CTaskStage;

  class CTaskThread : public TDatListItem<CTaskThread, void>, public WeakObject, InstanceCounter<CTaskThread>
  {
  public:
    static scfa::RType* sType;
    static scfa::RType* sPointerType;

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation: what a walk reads and writes of every thread it visits comes first, so that
     * with the list links it is one cache line (the pool's blocks start on one).
     */
    CTask* mTaskTop;
    int mPendingFrames;
    bool mStaged;
    /**
     * sim_TaskSleep: whether it left its stage's walk.
     */
    bool mAsleep = false;             // out of the walk until a wake
    bool mRejoin : 1 = false;         // woken, waiting to rejoin the walk at its place
    bool mCheckAsleep : 1 = false;    // sim_TaskSleepCheck: it would be asleep (the walk still runs it)
    bool mAheadHasNotes : 1 = false;  // task_WalkAhead: the task ahead noted what it reads (mAheadNotes)
    bool mAheadAddsNotes : 1 = false; // task_WalkAheadUnits: as that one, but the lines around its task are read too
    bool mSleepRequest = false;       // set by its task's run: every run until a wake would do nothing
    // sim_TaskSleep: its place in the walk (the main list is always in this order).
    std::uint64_t mOrderKey = 0;
    /**
     * task_WalkAhead: the thread that came a few places behind this one in the last walk, and its task. Only the
     * prefetch instruction gets these and the notes, so it does not matter whether they still exist.
     */
    const void* mAheadThread = nullptr;
    const void* mAheadTask = nullptr;

    CTaskStage* mStage;
    std::uint32_t mSleepIndex = 0; // its slot in the stage's sleepers while asleep
    // sim_SubsetTimedWaits: asleep while it waits frames, the walk of its stage at which the wait ends (0: an untimed
    // sleep); in check mode, the walk at which it would run.
    std::uint32_t mSleepDue = 0;
    std::uint32_t mCheckDue = 0;
    /**
     * task_WalkAhead: what that task noted (TaskWalkNote), up to the first null.
     */
    static constexpr std::size_t kNotes = 5u;
    const void* mAheadNotes[kNotes] = {};

    /**
     * Added in our engine implementation (sim_TaskThreadPool, 64-bit): threads come from one dense pool of cache-line
     * blocks, so the stage walk, which visits every thread each step.
     */
    [[nodiscard]] static void* operator new(std::size_t size);
    static void operator delete(void* block) noexcept;
    static void* operator new(
      std::size_t,
      void* where
    ) noexcept
    {
      return where;
    }
    static void operator delete(
      void*,
      void*
    ) noexcept
    {}
#else
    CTaskStage* mStage;
    CTask* mTaskTop;
    int mPendingFrames;
    bool mStaged;
#endif

    /**
     * Clears task stack, unlinks pending event-link chain, and unlinks thread
     * node from whichever stage list currently owns it.
     */
    ~CTaskThread();

    CTaskThread(CTaskStage* stage);

    /**
     * Stage-less thread for the serializer's construct callback, which the load then fills in: self-linked node, no
     * event links, the `InstanceCounter<CTaskThread>` +1, every other field zero.
     */
    CTaskThread();

    /**
     * Lazily resolves and caches the reflection descriptor for `CTaskThread*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    CTaskStage* Destroy() noexcept;

    void Stage();

    void Unstage();

    /**
     * Added in our engine implementation: writes the frames the thread still waits (`mPendingFrames`). On 64-bit a
     * thread that left its stage's walk comes back first (sim_TaskSleep, sim_SubsetTimedWaits).
     */
    void SetPendingFrames(int frames);

    /**
     * Builds a new `CTaskThread` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads stage pointer, pending-frame counter, staged flag, and task stack.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Saves stage pointer, pending-frame counter, staged flag, and task stack.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef);
  };

#if SCFA_ARCH_64BIT
  static_assert(
    offsetof(CTaskThread, mAheadTask) + sizeof(CTaskThread::mAheadTask) <= 64u && sizeof(CTaskThread) <= 128u,
    "a walk reads one cache line of a thread, and a second one when it holds notes"
  );
#endif

  class CTaskThreadTypeInfo : public scfa::RType
  {
  public:
    ~CTaskThreadTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    void Init() override;
  };

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_SubsetTimedWaits, 64-bit): a stage's threads asleep in a wait, by the walk
   * at which each wait ends. A few are one list, read only when the earliest end comes; more move into a wheel of
   * buckets by that walk, so each walk reads only the bucket of the waits that may end in it. Each thread's mSleepIndex
   * is its slot in its list or bucket and its mSleepDue the end, so a wake takes it out without reading the others.
   */
  class CTaskTimedSleepers
  {
  public:
    [[nodiscard]] bool Empty() const noexcept
    {
      return mCount == 0u;
    }
    /**
     * Whether a wait may end at walk `walk`: false needs no list read.
     */
    [[nodiscard]] bool MayEnd(
      const std::uint32_t walk
    ) const noexcept
    {
      return mCount != 0u && walk >= mFlatNext;
    }
    [[nodiscard]] std::size_t Size() const noexcept
    {
      return mCount;
    }
    void Add(CTaskThread* thread);
    void Remove(CTaskThread* thread) noexcept;
    /**
     * Moves the threads whose wait ends at or before walk `walk` to `out`. Called at every walk.
     */
    void TakeDue(std::uint32_t walk, std::vector<CTaskThread*>& out);
    /**
     * Moves every thread to `out`.
     */
    void TakeAll(std::vector<CTaskThread*>& out);

  private:
    struct SEntry
    {
      CTaskThread* mThread;
      std::uint32_t mDue;
    };
    static constexpr std::size_t kWheelSlots = 64u;
    static constexpr std::size_t kWheelFrom = 64u;

    [[nodiscard]] std::vector<SEntry>& ListOf(std::uint32_t due) noexcept;
    void TakeFrom(std::vector<SEntry>& list, std::uint32_t walk, std::vector<CTaskThread*>& out);

    std::uint32_t mCount = 0u;            // with the next, what a walk reads when no wait ends in it
    std::uint32_t mFlatNext = UINT32_MAX; // the list form: no wait ends before this walk
    std::vector<SEntry> mFlat;
    std::unique_ptr<std::array<std::vector<SEntry>, kWheelSlots>> mWheel;
  };
#endif

  class CTaskStage
  {
  public:
    /**
     * Saves this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CTaskStage>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CTaskStage>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;

    TDatList<CTaskThread, void> mThreads;
    TDatList<CTaskThread, void> mStagedThreads;
    bool mActive{true};
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_TaskSleep): threads whose task's runs would do nothing until something
     * wakes them leave the walk; a woken one rejoins it at its own place, so every run that happens comes in the order
     * and frame it would without them leaving.
     * Up to the counts of the timed sleepers lies what a walk needs when nobody wakes: every unit's attacker has a
     * small stage of its own that is walked each step.
     */
    bool mWalking = false;        // in UserFrame
    bool mWoken = false;          // a thread may wait in mRejoinNow or mRejoinNext
    bool mCheckNoted = false;     // sim_EntitySubsetsCheck: a thread may have a mCheckDue
    std::uint32_t mWalkCount = 0; // sim_SubsetTimedWaits: walks so far
    std::uint64_t mWalkKey = 0;   // the place of the thread the walk is at
    // Added in our engine implementation (sim_SubsetTimedWaits): the threads that left the walk while they wait frames.
    CTaskTimedSleepers mTimedSleepers;
    std::uint64_t mNextOrderKey = 1;
    std::vector<CTaskThread*> mSleepers; // asleep, any order
    /**
     * A woken thread and its place, so that ordering them does not read the threads.
     */
    struct SRejoin
    {
      std::uint64_t mOrderKey;
      CTaskThread* mThread;
    };
    std::vector<SRejoin> mRejoinNow;       // woken behind the walk's place: rejoin this walk (min-heap by place)
    std::vector<CTaskThread*> mRejoinNext; // woken otherwise: rejoin the next walk

    /**
     * Whether the next walk would visit nobody: no thread in the list, none woken, no wait that may end.
     */
    [[nodiscard]] bool NextWalkIsQuiet() const noexcept;
    /**
     * Puts a thread among those that rejoin the running walk.
     */
    void RejoinNow(CTaskThread* thread);
    /**
     * Links a thread at the end of the main list with the next place.
     */
    void LinkLast(CTaskThread* thread) noexcept;
    /**
     * A sleeping thread rejoins the walk at its place (this walk if the walk has not passed it, else the next).
     */
    void Wake(CTaskThread* thread);
    /**
     * Every sleeping and woken thread back in the main list at its place (before a save, a teardown, the switch off).
     */
    void FlushSleepers();
    /**
     * A thread being deleted leaves the stage's sleep lists.
     */
    void ForgetSleeper(CTaskThread* thread) noexcept;
    /**
     * A thread waiting frames leaves the walk (after its visit) until the walk at which its wait ends.
     */
    void SleepTimed(CTaskThread* thread);
    /**
     * The frames a thread asleep in a wait would have left now: the walks after the last one that would have
     * visited it, up to the one at which it runs.
     */
    [[nodiscard]] int TimedPendingNow(const CTaskThread* thread) const noexcept;
    /**
     * The last walk that has passed a thread's place, whether or not it was there to be visited.
     */
    [[nodiscard]] std::uint32_t LastWalkPast(const CTaskThread* thread) const noexcept;
    /**
     * Wakes every thread that sleeps without an end: something they all may read has changed.
     */
    void WakeSleepers();
#endif

    /**
     * Initializes both intrusive thread-list sentinels and marks stage active.
     */
    CTaskStage();

    /**
     * Tears the stage down; the two thread lists then unlink as members.
     */
    ~CTaskStage();

    void Teardown();

    /**
     * Runs one frame for staged task threads and reconciles stage lists.
     */
    void UserFrame();

    /**
     * Writes owned thread-pointer lanes for main list and staged list, each
     * terminated by a null pointer lane.
     */
    void SerializeThreads(scfa::WriteArchive* archive) const;

    /**
     * Reads owned thread-pointer lanes and relinks decoded nodes into stage
     * main list followed by stage staged-list.
     */
    void DeserializeThreads(scfa::ReadArchive* archive);
  };

  extern CTaskStage* sUserStage;

  class CTaskStageTypeInfo : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters RTTI descriptor for `CTaskStage`.
     */
    CTaskStageTypeInfo();

    ~CTaskStageTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    void Init() override;
  };

  /**
   * Materializes the startup `CTaskThreadTypeInfo` descriptor.
   */
  void register_CTaskThreadTypeInfo();

  /**
   * Materializes the startup `CTaskStageTypeInfo` descriptor.
   */
  void register_CTaskStageTypeInfo();
#if SCFA_ARCH_64BIT
  extern bool sim_TaskSleep;
  extern bool sim_TaskSleepCheck;
  extern bool sim_EntitySubsets;
  extern bool sim_EntitySubsetsCheck;
  extern bool sim_SubsetTimedWaits;
  extern bool task_WalkAheadNested;
  extern bool task_WalkAheadUnits;
  extern bool task_QuietStages;

#if SCFA_ARCH_64BIT // task_WalkAheadUnits
  /**
   * Added in our engine implementation (task_WalkAheadUnits): a line that a unit's tick reads at a fixed distance from
   * one of its first two notes, so that it needs no note of its own.
   */
  struct STaskWalkUnitLine
  {
    std::uint8_t mNote;
    std::int16_t mDistance;
  };
  extern const STaskWalkUnitLine kTaskWalkUnitLines[8];
#endif

  /**
   * Added in our engine implementation (task_WalkAheadNested): the running task, a small object, tells its walk what
   * it reads, so that the walk of the next step asks for it a few threads before this one. Null notes are left out.
   */
  void TaskWalkNote(std::span<const void* const> notes) noexcept;
  /**
   * Added in our engine implementation (task_WalkAheadUnits): the same for a task inside a large object (a unit),
   * besides the lines around the task, which the walk asks for anyway. The first two notes are the unit's line that
   * holds its parts' addresses and its animation actor.
   */
  void TaskWalkNoteMore(std::span<const void* const> notes) noexcept;

  /**
   * Added in our engine implementation (sim_TaskSleep): a thread that left the walk comes back (a no-op for one
   * in the walk), and in check mode the thread no longer counts as asleep.
   */
  inline void TaskSleepWake(
    CTaskThread* const thread
  )
  {
    if (thread == nullptr) {
      return;
    }
    if (thread->mCheckAsleep) {
      thread->mCheckAsleep = false; // only when set: it shares its byte with flags the walk writes
    }
    thread->mCheckDue = 0;
    if (thread->mAsleep && thread->mStage != nullptr) {
      thread->mStage->Wake(thread);
    }
  }

  /**
   * Added in our engine implementation (sim_TaskSleep): the running task's next runs, until a TaskSleepWake, would do
   * nothing: the thread leaves the walk after this run (in check mode it stays and the task checks it).
   */
  inline void TaskSleepRequest(
    CTaskThread* const thread
  ) noexcept
  {
    if (thread == nullptr) {
      return;
    }
    if (sim_TaskSleepCheck) {
      thread->mCheckAsleep = true;
    } else if (sim_TaskSleep) {
      thread->mSleepRequest = true;
    }
  }
#endif

  /**
   * Added in our engine implementation: lets a staged or sleeping thread run
   * again on the next tick.
   */
  inline void WakeTaskThreadForImmediateTick(
    CTaskThread* const ownerThread
  )
  {
    if (ownerThread == nullptr) {
      return;
    }
#if SCFA_ARCH_64BIT // sim_TaskSleep
    TaskSleepWake(ownerThread);
#endif

    ownerThread->SetPendingFrames(0);
    if (ownerThread->mStaged) {
      ownerThread->Unstage();
    }
  }

  inline void CTaskThread::SetPendingFrames(
    const int frames
  )
  {
#if SCFA_ARCH_64BIT // sim_TaskSleep
    TaskSleepWake(this);
#endif
    mPendingFrames = frames;
  }
} // namespace moho
