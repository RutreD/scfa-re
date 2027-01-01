// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CTaskThread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <stdexcept>
#include <typeinfo>
#include <utility>

#include "CTask.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/core/TypePool.h"
#include "moho/misc/StatItem.h"

using namespace moho;

scfa::RType* CTaskThread::sType = nullptr;
scfa::RType* CTaskThread::sPointerType = nullptr;
scfa::RType* CTaskStage::sType = nullptr;
moho::CTaskStage* moho::sUserStage = nullptr;

namespace
{

  template <class T>
  T* ReadTypedPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef,
    scfa::RType* expectedType
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<T*>(upcast.mObj);
    }

    const char* const expected = expectedType ? expectedType->GetName() : "<unknown>";
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "<unknown>",
      actual ? actual : "null"
    );
    throw std::runtime_error(msg.c_str());
  }

  /**
   * Loads an owned CTask pointer record used by task-stack payloads.
   */
  CTask* DeserializeOwnedTaskPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    CTask* task = nullptr;
    (void)archive->ReadPointerOwned(&task, &ownerRef);
    return task;
  }

  /**
   * Loads an unowned CTask pointer record used by task-stack payloads.
   */
  CTask* DeserializeWeakTaskPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    return ReadTypedPointer<CTask>(archive, ownerRef, scfa::RTypeOf<CTask>());
  }

  /**
   * Writes task stack chain: [owns-flag,bool] + [task pointer] pairs, then
   * appends terminating null pointer record.
   */
  void SerializeTaskStack(
    scfa::WriteArchive* archive,
    CTaskThread* thread,
    const scfa::RRef& ownerRef
  )
  {
    for (CTask* task = thread->mTaskTop; task != nullptr; task = task->mSubtask) {
      archive->WriteBool(task->mAutoDelete);
      const scfa::RRef taskRef = scfa::MakeTypedRef(task, scfa::RTypeOf<CTask>());
      const scfa::TrackedPointerState state =
        task->mAutoDelete ? scfa::TrackedPointerState::Owned : scfa::TrackedPointerState::Unowned;
      scfa::WriteRawPointer(archive, taskRef, state, ownerRef);
    }

    archive->WriteBool(false);
    const scfa::RRef nullTaskRef = scfa::MakeTypedRef<CTask>(nullptr, scfa::RTypeOf<CTask>());
    scfa::WriteRawPointer(archive, nullTaskRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  /**
   * Rebuilds task stack chain by reading [owns-flag,bool] + [task pointer]
   * records until null pointer terminator.
   */
  void DeserializeTaskStack(
    scfa::ReadArchive* archive,
    CTaskThread* thread,
    const scfa::RRef& ownerRef
  )
  {
    CTask** slot = &thread->mTaskTop;
    while (true) {
      bool ownsTask = false;
      archive->ReadBool(&ownsTask);

      CTask* const task =
        ownsTask ? DeserializeOwnedTaskPointer(archive, ownerRef) : DeserializeWeakTaskPointer(archive, ownerRef);
      *slot = task;
      if (!task) {
        break;
      }

      task->mAutoDelete = ownsTask;
      task->mOwnerThread = thread;
      slot = &task->mSubtask;
    }
  }

  /**
   * Upcasts one reflected reference lane to `CTaskStage` and returns the
   * resulting object pointer (or null on mismatch).
   */
  [[nodiscard]] CTaskStage* UpcastCTaskStageRef(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<CTaskStage>());
    return static_cast<CTaskStage*>(upcast.mObj);
  }

  CTaskStage* DeserializeTaskStagePointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    CTaskStage* const stage = UpcastCTaskStageRef(source);
    if (stage) {
      return stage;
    }

    const char* const expected = scfa::RTypeOf<CTaskStage>() ? scfa::RTypeOf<CTaskStage>()->GetName() : "<unknown>";
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "<unknown>",
      actual ? actual : "null"
    );
    throw std::runtime_error(msg.c_str());
  }

  /**
   * Upcasts one reflected reference lane to `CTaskThread` and returns the
   * resulting object pointer (or null on mismatch).
   */
  [[nodiscard]] CTaskThread* UpcastCTaskThreadRef(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<CTaskThread>());
    return static_cast<CTaskThread*>(upcast.mObj);
  }

  /**
   * Reads one tracked pointer lane, enforces owned-pointer transition
   * (`Unowned -> Owned`), and upcasts to `CTaskThread`.
   */
  CTaskThread* ReadOwnedTaskThreadPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    if (tracked.state != scfa::TrackedPointerState::Unowned) {
      throw scfa::SerializationError("Ownership clash while loading an archive");
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    CTaskThread* const thread = UpcastCTaskThreadRef(source);
    if (!thread) {
      const char* const expected = scfa::RTypeOf<CTaskThread>()->GetName();
      const char* const actual = source.GetTypeName();
      const fa::string msg = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expected ? expected : "CTaskThread",
        actual ? actual : "null"
      );
      throw scfa::SerializationError(msg.c_str());
    }

    tracked.state = scfa::TrackedPointerState::Owned;
    return thread;
  }

  scfa::RRef SerializeTaskThreadPointer(
    const CTaskThread* thread
  )
  {
    return scfa::MakeTypedRef(const_cast<CTaskThread*>(thread), scfa::RTypeOf<CTaskThread>());
  }

  void InitializeTaskStage(
    CTaskStage* const stage
  )
  {
    if (!stage) {
      return;
    }
    new (stage) CTaskStage();
  }

  scfa::RRef MakeTaskStageRef(
    CTaskStage* const stage
  )
  {
    scfa::RRef out{};
    out.mObj = stage;
    out.mType = scfa::RTypeOf<CTaskStage>();
    return out;
  }

  scfa::RRef NewTaskStageRef()
  {
    CTaskStage* const stage = static_cast<CTaskStage*>(::operator new(sizeof(CTaskStage)));
    InitializeTaskStage(stage);
    return MakeTaskStageRef(stage);
  }

  void DeleteTaskStage(
    void* const object
  )
  {
    delete static_cast<CTaskStage*>(object);
  }

  scfa::RRef ConstructTaskStageRef(
    void* const object
  )
  {
    auto* const stage = static_cast<CTaskStage*>(object);
    InitializeTaskStage(stage);
    return MakeTaskStageRef(stage);
  }

  void DestroyTaskStageOnly(
    void* const object
  )
  {
    static_cast<CTaskStage*>(object)->~CTaskStage();
  }

  void PopTaskStack(
    CTaskThread* const thread
  )
  {
    while (thread->mTaskTop != nullptr) {
      CTask* const task = thread->mTaskTop;
      thread->mTaskTop = task->mSubtask;
      const bool autoDelete = task->mAutoDelete;
      task->mSubtask = nullptr;
      task->mOwnerThread = nullptr;
      if (autoDelete) {
        delete task;
      }
    }
  }

  /**
   * A full lap of -4 results means all remaining entities are waiting for attachment targets that cannot
   * advance in this walk. Skip only complete laps, up to the first counter that would wrap. The normal walk
   * then retires the waits in their original order, including ties and threads that retried more often.
   */
  void SkipBlockedLaps(
    TDatList<CTaskThread, void>& threads
  )
  {
    int lowest = 0;
    for (auto* node = threads.mNext; node != &threads; node = node->mNext) {
      lowest = std::min(lowest, static_cast<CTaskThread*>(node)->mPendingFrames);
    }
    const auto laps = static_cast<std::int64_t>(lowest) - std::numeric_limits<int>::min();
    for (auto* node = threads.mNext; node != &threads; node = node->mNext) {
      auto& pending = static_cast<CTaskThread*>(node)->mPendingFrames;
      pending = static_cast<int>(pending - laps);
    }
  }

  /**
   * Per-thread task scheduler step. Executes top task, handles completion/
   * staging return codes, exception fallback, and pending-frame throttling.
   */
  int RunThreadUserFrameStep(
    CTaskThread* const thread
  )
  {
    if (!thread) {
      return -1;
    }

    // A permanently blocked attachment reaches INT_MIN. Preserve the engine's wrap to INT_MAX without signed overflow.
    thread->mPendingFrames = static_cast<int>(static_cast<unsigned>(thread->mPendingFrames) - 1u);
    if (thread->mPendingFrames > 0) {
      return 0;
    }

    while (true) {
      CTask* const task = thread->mTaskTop;
      if (!task) {
        return -1;
      }

      bool wasDestroyed = false;
      task->mDestroyFlag = &wasDestroyed;

      int executeResult = 0;
      try {
        // Profile builds: one zone per task type, so a stage's time splits by what ran.
        SCFA_PROFILE_ZONE_TRANSIENT(typeid(*task).name());
        executeResult = task->Execute();
      } catch (const std::exception& ex) {
        scfa::Warnf("Unhandled error -- stopping thread: %s", ex.what());
        executeResult = -3;
      } catch (...) {
        scfa::Warnf("Unhandled error -- stopping thread: %s", "<unknown>");
        executeResult = -3;
      }

      if (!wasDestroyed) {
        task->mDestroyFlag = nullptr;
      }

      switch (executeResult) {
      case -4:
        return -2;

      case -3:
        thread->Destroy();
        return -1;

      case -2:
        thread->Stage();
        return 0;

      case -1: {
        // Added in our engine implementation: a task that its own step deleted or interrupted has left the stack.
        if (wasDestroyed || task->mOwnerThread != thread) {
          continue;
        }

        CTask** slot = &thread->mTaskTop;
        while (*slot != task) {
          slot = &(*slot)->mSubtask;
        }

        *slot = task->mSubtask;
        const bool autoDelete = task->mAutoDelete;
        task->mSubtask = nullptr;
        task->mOwnerThread = nullptr;
        if (autoDelete) {
          delete task;
        }
        continue;
      }

      case 0:
        thread->mPendingFrames = 0;
        if (thread->mStaged) {
          return 0;
        }
        continue;

      case 1:
        thread->mPendingFrames = 1;
        return 0;

      default:
        thread->mPendingFrames = executeResult - 1;
        return 0;
      }
    }
  }

} // namespace

/**
 * Loads stage pointer, pending-frame counter, staged flag, and task stack.
 */
void CTaskThread::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  mStage = DeserializeTaskStagePointer(archive, ownerRef);
  archive->ReadInt(&mPendingFrames);
  archive->ReadBool(&mStaged);
  DeserializeTaskStack(archive, this, ownerRef);
}

/**
 * Saves stage pointer, pending-frame counter, staged flag, and task stack.
 */
void CTaskThread::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int,
  const scfa::RRef& ownerRef
)
{
  archive->WritePointer<moho::CTaskStage>(mStage, scfa::TrackedPointerState::Unowned, ownerRef);
#if SCFA_ARCH_64BIT
  // sim_SubsetTimedWaits: a thread asleep in a wait is written with the frames it would have left in the walk.
  archive->WriteInt(mAsleep && mSleepDue != 0u && mStage != nullptr ? mStage->TimedPendingNow(this) : mPendingFrames);
#else
  archive->WriteInt(mPendingFrames);
#endif
  archive->WriteBool(mStaged);
  SerializeTaskStack(archive, this, ownerRef);
}

scfa::RType* CTaskThread::GetPointerType()
{
  scfa::RType* cached = sPointerType;
  if (!cached) {
    cached = scfa::LookupRType(typeid(CTaskThread*));
    sPointerType = cached;
  }
  return cached;
}

#if SCFA_ARCH_64BIT
namespace moho
{
  bool task_WalkAhead = true;
  TConVar<bool> gTConVar_task_WalkAhead(
    "task_WalkAhead",
    "A task stage's walk loads the threads and tasks a few places ahead (same order).",
    &task_WalkAhead
  );

  bool task_WalkAheadWide = true;
  TConVar<bool> gTConVar_task_WalkAheadWide(
    "task_WalkAheadWide",
    "With task_WalkAhead: the walk also asks for the three lines after each task's first one (an entity's task is "
    "inside the entity, so these are its first fields) (same order).",
    &task_WalkAheadWide
  );

  bool task_WalkAheadWider = true;
  TConVar<bool> gTConVar_task_WalkAheadWider(
    "task_WalkAheadWider",
    "With task_WalkAheadWide: the three lines after those as well (same order).",
    &task_WalkAheadWider
  );

  bool task_WalkAheadNested = true;
  TConVar<bool> gTConVar_task_WalkAheadNested(
    "task_WalkAheadNested",
    "With task_WalkAhead: the walks of the small stages inside other walks (each unit's attacker has one) share their "
    "places ahead, so the threads, tasks, stages, weapons and targets of the next units are asked for too (same "
    "order).",
    &task_WalkAheadNested
  );

  bool task_WalkAheadUnits = true;
  TConVar<bool> gTConVar_task_WalkAheadUnits(
    "task_WalkAheadUnits",
    "With task_WalkAhead: a unit's tick notes its motion, animation and resource lines, so the walk also asks for "
    "those of the units a few places ahead (same order).",
    &task_WalkAheadUnits
  );

  bool task_QuietStages = true;
  TConVar<bool> gTConVar_task_QuietStages(
    "task_QuietStages",
    "The walk of a task stage in which every thread is asleep ends at once (each unit's attacker has a stage that is "
    "walked every step), and the threads whose wait ends in a walk are asked for together (same order).",
    &task_QuietStages
  );

  bool sim_TaskSleep = true;
  TConVar<bool> gTConVar_sim_TaskSleep(
    "sim_TaskSleep",
    "A task whose next runs would do nothing (a navigator without a goal) leaves its stage's walk until something "
    "wakes "
    "it, and rejoins the walk at its own place (same order, same results).",
    &sim_TaskSleep
  );

  bool sim_TaskSleepCheck = false;
  TConVar<bool> gTConVar_sim_TaskSleepCheck(
    "sim_TaskSleepCheck",
    "Check mode for sim_TaskSleep: no task leaves the walk; a task that would be asleep and runs as if woken without a "
    "wake is logged (TASKSLEEP-CHECK).",
    &sim_TaskSleepCheck
  );

  bool sim_EntitySubsets = true;
  TConVar<bool> gTConVar_sim_EntitySubsets(
    "sim_EntitySubsets",
    "Per-tick walks visit only the members of persistent ordered subsets that have work this tick "
    "(sim_SubsetTimedWaits, "
    "sim_SubsetUnitCap); same visits, order and results.",
    &sim_EntitySubsets
  );

  bool sim_EntitySubsetsCheck = false;
  TConVar<bool> gTConVar_sim_EntitySubsetsCheck(
    "sim_EntitySubsetsCheck",
    "Check mode for sim_EntitySubsets: the full walks run and every difference from what the subsets would do is "
    "logged (SUBSETS-CHECK).",
    &sim_EntitySubsetsCheck
  );

  bool sim_SubsetTimedWaits = true;
  TConVar<bool> gTConVar_sim_SubsetTimedWaits(
    "sim_SubsetTimedWaits",
    "With sim_EntitySubsets: a task thread waiting more than one frame leaves its stage's walk and rejoins it at its "
    "own "
    "place in the walk at which its wait ends, or when something writes its wait (same order, same results).",
    &sim_SubsetTimedWaits
  );

  bool sim_TaskThreadPool = true;
  TConVar<bool> gTConVar_sim_TaskThreadPool(
    "sim_TaskThreadPool",
    "Task threads come from one dense pool of cache-line blocks (read once, at the first thread).",
    &sim_TaskThreadPool
  );

  namespace
  {
    /**
     * The interface's stages create threads on the main thread while the sim creates its own.
     */
    [[nodiscard]] CTypePool& TaskThreadPool() noexcept
    {
      static CTypePool sPool(sizeof(CTaskThread), sim_TaskThreadPool, 2048u);
      return sPool;
    }
  } // namespace

  void* CTaskThread::operator new(
    const std::size_t size
  )
  {
    return TaskThreadPool().Allocate(size);
  }

  void CTaskThread::operator delete(
    void* const block
  ) noexcept
  {
    TaskThreadPool().Free(block);
  }
} // namespace moho

namespace
{
  /**
   * The last threads visited. Each visit tells the one that far back who came behind it, and loads what the visited
   * one was told in the last walk. The lists hardly change between two walks.
   */
  struct WalkRing
  {
    std::array<CTaskThread*, 8> mThreads;
    CTaskThread* mTold; // the one the running visit told, which gets the task's notes too
    std::size_t mNext;
  };

  /**
   * One running walk with its ring. The walks inside an outermost one share a second ring (task_WalkAheadNested), as
   * each of them is only a few threads long.
   */
  class WalkTrail
  {
  public:
    WalkTrail() noexcept
      : mOuter(std::exchange(tInnermost, this))
      , mRing(mOuter != nullptr && task_WalkAheadNested ? &tNested : &mOwn)
    {
      if (mRing == &mOwn) {
        mOwn = WalkRing{};
      }
    }
    ~WalkTrail()
    {
      tInnermost = mOuter;
      if (mOuter == nullptr) {
        tNested = WalkRing{}; // no walk is left to forget a thread that dies from here on
      }
    }
    WalkTrail(const WalkTrail&) = delete;
    WalkTrail& operator=(const WalkTrail&) = delete;

    void Visit(
      CTaskThread* const thread
    ) noexcept
    {
      if (!task_WalkAhead) {
        mRing->mTold = nullptr;
        return;
      }
      __builtin_prefetch(thread->mAheadThread);
      const char* const task = static_cast<const char*>(thread->mAheadTask);
      __builtin_prefetch(task);
      if (thread->mAheadHasNotes || thread->mAheadAddsNotes) {
        // The thread ahead likely holds notes too, in its second line.
        __builtin_prefetch(static_cast<const char*>(thread->mAheadThread) + 64);
        for (const void* const note : thread->mAheadNotes) {
          if (note == nullptr) {
            break;
          }
          __builtin_prefetch(note);
        }
#if SCFA_ARCH_64BIT // task_WalkAheadUnits
        if (thread->mAheadAddsNotes) {
          for (const STaskWalkUnitLine& line : kTaskWalkUnitLines) {
            if (const void* const note = thread->mAheadNotes[line.mNote]; note != nullptr) {
              __builtin_prefetch(static_cast<const char*>(note) + line.mDistance);
            }
          }
        }
#endif
      }
      if (thread->mAheadHasNotes) {
        __builtin_prefetch(task + 64); // a small task's end, when it crosses a line
      } else if (task_WalkAheadWide && task != nullptr) {
        // The lines around the task's: an entity's task sits in the entity's second or third line, so these hold its
        // virtual table, list links, identity, transforms and the hint bytes its tick reads first.
        if (task_WalkAheadNested) {
          __builtin_prefetch(task - 128);
          __builtin_prefetch(task - 64);
        }
        __builtin_prefetch(task + 64);
        __builtin_prefetch(task + 128);
        __builtin_prefetch(task + 192);
        if (task_WalkAheadWider) {
          __builtin_prefetch(task + 256);
          __builtin_prefetch(task + 320);
          __builtin_prefetch(task + 384);
        }
      }
      CTaskThread*& slot = mRing->mThreads[mRing->mNext];
      mRing->mNext = (mRing->mNext + 1u) % mRing->mThreads.size();
      CTaskThread* const told = slot;
      mRing->mTold = told;
      if (told != nullptr) {
        if (told->mAheadThread != thread || told->mAheadTask != thread->mTaskTop) {
          told->mAheadThread = thread;
          told->mAheadTask = thread->mTaskTop;
          told->mAheadHasNotes = false;
          told->mAheadAddsNotes = false;
        }
      }
      slot = thread;
    }

    /**
     * The running task of this thread's innermost walk reads these. `more`: besides the lines around the task.
     */
    static void Note(
      const std::span<const void* const> notes,
      const bool more
    ) noexcept
    {
      CTaskThread* const told = tInnermost != nullptr ? tInnermost->mRing->mTold : nullptr;
      if (told == nullptr) {
        return;
      }
      // Written only when it changed: the walk reads these lines, but rarely has to write them.
      std::size_t count = 0u;
      for (const void* const note : notes) {
        const bool sameLine = count != 0u && LineOf(note) == LineOf(told->mAheadNotes[count - 1u]);
        if (note == nullptr || sameLine || count == CTaskThread::kNotes) {
          continue;
        }
        if (told->mAheadNotes[count] != note) {
          told->mAheadNotes[count] = note;
        }
        ++count;
      }
      if (count < CTaskThread::kNotes && told->mAheadNotes[count] != nullptr) {
        told->mAheadNotes[count] = nullptr;
      }
      if (told->mAheadHasNotes == more) {
        told->mAheadHasNotes = !more;
      }
      if (told->mAheadAddsNotes != more) {
        told->mAheadAddsNotes = more;
      }
    }

    /**
     * A dying thread leaves every running walk's trail.
     */
    static void Forget(
      const CTaskThread* const thread
    ) noexcept
    {
      if (tInnermost == nullptr) {
        return;
      }
      Forget(tNested, thread);
      for (WalkTrail* trail = tInnermost; trail != nullptr; trail = trail->mOuter) {
        if (trail->mRing == &trail->mOwn) {
          Forget(trail->mOwn, thread);
        }
      }
    }

  private:
    [[nodiscard]] static std::uintptr_t LineOf(
      const void* const address
    ) noexcept
    {
      return reinterpret_cast<std::uintptr_t>(address) / 64u;
    }

    static void Forget(
      WalkRing& ring,
      const CTaskThread* const thread
    ) noexcept
    {
      if (ring.mTold == thread) {
        ring.mTold = nullptr;
      }
      for (CTaskThread*& slot : ring.mThreads) {
        if (slot == thread) {
          slot = nullptr;
        }
      }
    }

    static thread_local WalkTrail* tInnermost;
    static thread_local WalkRing tNested;

    WalkRing mOwn;
    WalkTrail* mOuter;
    WalkRing* mRing;
  };

  thread_local WalkTrail* WalkTrail::tInnermost = nullptr;
  thread_local WalkRing WalkTrail::tNested{};
} // namespace

void moho::TaskWalkNote(
  const std::span<const void* const> notes
) noexcept
{
  WalkTrail::Note(notes, false);
}

void moho::TaskWalkNoteMore(
  const std::span<const void* const> notes
) noexcept
{
  if (task_WalkAheadUnits) {
    WalkTrail::Note(notes, true);
  }
}
#endif

/**
 * Initializes thread state and links it into stage main thread list.
 */
CTaskThread::CTaskThread(
  CTaskStage* const stage
)
  : WeakObject()
  , mStage(stage)
  , mTaskTop(nullptr)
  , mPendingFrames(0)
  , mStaged(false)
{
#if SCFA_ARCH_64BIT // sim_TaskSleep
  stage->LinkLast(this);
#else
  ListLinkBefore(&stage->mThreads);
#endif
}

/**
 * Builds a stage-less thread for the serializer's construct callback: the node links to itself, the
 * `InstanceCounter<CTaskThread>` base counts it, and the load fills in the rest.
 */
CTaskThread::CTaskThread()
  : WeakObject()
  , mStage(nullptr)
  , mTaskTop(nullptr)
  , mPendingFrames(0)
  , mStaged(false)
{}

/**
 * Clears owned task stack, detaches pending event links, and unlinks thread
 * from whichever intrusive list currently owns it.
 */
CTaskThread::~CTaskThread()
{
#if SCFA_ARCH_64BIT // sim_TaskSleep
  if ((mAsleep || mRejoin) && mStage != nullptr) {
    mStage->ForgetSleeper(this);
  }
#endif
  PopTaskStack(this);
#if SCFA_ARCH_64BIT // task_WalkAhead
  WalkTrail::Forget(this);
#endif
  // The bases then run in reverse: `InstanceCounter`, the `WeakObject` drain,
  // and the `TDatListItem` unlink.
}

/**
 * Clears task stack and returns staged threads back to the main stage list.
 */
CTaskStage* CTaskThread::Destroy() noexcept
{
#if SCFA_ARCH_64BIT    // sim_TaskSleep
  TaskSleepWake(this); // no task left: the walk deletes it at its place
#endif
  PopTaskStack(this);
  mPendingFrames = 0;

  if (mStaged) {
    Unstage();
  }

  return mStage;
}

/**
 * Moves thread node from main list into staged list.
 */
void CTaskThread::Stage()
{
  if (mStaged) {
    return;
  }

#if SCFA_ARCH_64BIT // sim_TaskSleep
  if (mAsleep || mRejoin) {
    mStage->ForgetSleeper(this); // the staged list holds it now
  }
#endif
  ListLinkBefore(&mStage->mStagedThreads);
  mStaged = true;
}

/**
 * Moves thread node from staged list back to main stage list.
 */
void CTaskThread::Unstage()
{
#if SCFA_ARCH_64BIT // sim_TaskSleep
  TaskSleepWake(this);
#endif
  if (!mStaged) {
    return;
  }

#if SCFA_ARCH_64BIT // sim_TaskSleep
  mStage->LinkLast(this);
#else
  ListLinkBefore(&mStage->mThreads);
#endif
  mStaged = false;
}

/**
 * Initializes both intrusive thread-list sentinels and marks stage active.
 */
CTaskStage::CTaskStage()
{
  mThreads.mPrev = &mThreads;
  mThreads.mNext = &mThreads;
  mStagedThreads.mPrev = &mStagedThreads;
  mStagedThreads.mNext = &mStagedThreads;
  mActive = true;
}

/**
 * Tears the stage down; `mStagedThreads` and `mThreads` then unlink as
 * members.
 */
CTaskStage::~CTaskStage()
{
  Teardown();
}

/**
 * Marks stage inactive and destroys all thread nodes from both lists.
 */
#if SCFA_ARCH_64BIT // sim_TaskSleep
namespace
{
  /**
   * Min-heap order for CTaskStage::mRejoinNow: the smallest place on top.
   */
  struct LaterPlace
  {
    bool operator()(
      const CTaskStage::SRejoin& a,
      const CTaskStage::SRejoin& b
    ) const noexcept
    {
      return a.mOrderKey > b.mOrderKey;
    }
  };
} // namespace

void CTaskStage::LinkLast(
  CTaskThread* const thread
) noexcept
{
  thread->ListLinkBefore(&mThreads);
  thread->mOrderKey = mNextOrderKey++;
}

bool CTaskStage::NextWalkIsQuiet() const noexcept
{
  return mThreads.ListIsSingleton() && !mWoken && !mTimedSleepers.MayEnd(mWalkCount + 1u);
}

void CTaskStage::RejoinNow(
  CTaskThread* const thread
)
{
  mRejoinNow.push_back({thread->mOrderKey, thread});
  std::push_heap(mRejoinNow.begin(), mRejoinNow.end(), LaterPlace{});
}

void CTaskStage::Wake(
  CTaskThread* const thread
)
{
  if (!thread->mAsleep) {
    return;
  }
  if (thread->mSleepDue != 0u) {
    // Asleep in a wait: the frames it would have left now, out of the timed sleepers.
    thread->mPendingFrames = TimedPendingNow(thread);
    mTimedSleepers.Remove(thread);
    thread->mSleepDue = 0u;
  } else {
    // Out of the sleepers (swap with the last one).
    CTaskThread* const last = mSleepers.back();
    mSleepers[thread->mSleepIndex] = last;
    last->mSleepIndex = thread->mSleepIndex;
    mSleepers.pop_back();
  }
  thread->mAsleep = false;
  thread->mRejoin = true;
  mWoken = true;
  if (mWalking && thread->mOrderKey > mWalkKey) {
    RejoinNow(thread); // the walk has not reached its place: it runs in this walk, as it would have
  } else {
    mRejoinNext.push_back(thread); // its place is behind the walk (or no walk runs): the next walk
  }
}

void CTaskStage::ForgetSleeper(
  CTaskThread* const thread
) noexcept
{
  if (thread->mAsleep) {
    if (thread->mSleepDue != 0u) {
      thread->mPendingFrames = TimedPendingNow(thread); // a staged thread keeps the count it would have
      mTimedSleepers.Remove(thread);
      thread->mSleepDue = 0u;
    } else {
      CTaskThread* const last = mSleepers.back();
      mSleepers[thread->mSleepIndex] = last;
      last->mSleepIndex = thread->mSleepIndex;
      mSleepers.pop_back();
    }
    thread->mAsleep = false;
  }
  if (thread->mRejoin) {
    // A heap stays a heap when an element is replaced by a larger key and sifted; simpler: drop and rebuild.
    std::erase_if(mRejoinNow, [thread](const SRejoin& woken) {
      return woken.mThread == thread;
    });
    std::erase(mRejoinNext, thread);
    std::make_heap(mRejoinNow.begin(), mRejoinNow.end(), LaterPlace{});
    thread->mRejoin = false;
  }
}

void CTaskStage::FlushSleepers()
{
  std::vector<CTaskThread*> back;
  back.reserve(mSleepers.size() + mTimedSleepers.Size() + mRejoinNow.size() + mRejoinNext.size());
  for (CTaskThread* const thread : mSleepers) {
    thread->mAsleep = false;
    back.push_back(thread);
  }
  const std::size_t timedFrom = back.size();
  mTimedSleepers.TakeAll(back);
  for (std::size_t i = timedFrom; i < back.size(); ++i) {
    CTaskThread* const thread = back[i];
    thread->mPendingFrames = TimedPendingNow(thread);
    thread->mSleepDue = 0u;
    thread->mAsleep = false;
  }
  for (const SRejoin& woken : mRejoinNow) {
    woken.mThread->mRejoin = false;
    back.push_back(woken.mThread);
  }
  for (CTaskThread* const thread : mRejoinNext) {
    thread->mRejoin = false;
    back.push_back(thread);
  }
  mSleepers.clear();
  mRejoinNow.clear();
  mRejoinNext.clear();
  if (back.empty()) {
    return;
  }
  std::sort(back.begin(), back.end(), [](const CTaskThread* a, const CTaskThread* b) {
    return a->mOrderKey < b->mOrderKey;
  });
  // Merge into the main list, which is in place order.
  auto* const sentinel = static_cast<TDatListItem<CTaskThread, void>*>(&mThreads);
  auto* node = mThreads.mNext;
  for (CTaskThread* const thread : back) {
    while (node != sentinel && static_cast<CTaskThread*>(node)->mOrderKey < thread->mOrderKey) {
      node = node->mNext;
    }
    thread->ListLinkBefore(node);
  }
}

std::vector<CTaskTimedSleepers::SEntry>& CTaskTimedSleepers::ListOf(
  const std::uint32_t due
) noexcept
{
  return mWheel != nullptr ? (*mWheel)[due % kWheelSlots] : mFlat;
}

void CTaskTimedSleepers::Add(
  CTaskThread* const thread
)
{
  if (mWheel == nullptr && mCount >= kWheelFrom) {
    // Into the wheel: each thread to the bucket of its end.
    mWheel = std::make_unique<std::array<std::vector<SEntry>, kWheelSlots>>();
    for (const SEntry& entry : mFlat) {
      std::vector<SEntry>& bucket = (*mWheel)[entry.mDue % kWheelSlots];
      entry.mThread->mSleepIndex = static_cast<std::uint32_t>(bucket.size());
      bucket.push_back(entry);
    }
    mFlat.clear();
    mFlat.shrink_to_fit();
    mFlatNext = 0u; // the wheel has a bucket for every walk
  }
  std::vector<SEntry>& list = ListOf(thread->mSleepDue);
  thread->mSleepIndex = static_cast<std::uint32_t>(list.size());
  list.push_back(SEntry{thread, thread->mSleepDue});
  if (mWheel == nullptr && thread->mSleepDue < mFlatNext) {
    mFlatNext = thread->mSleepDue;
  }
  ++mCount;
}

void CTaskTimedSleepers::Remove(
  CTaskThread* const thread
) noexcept
{
  std::vector<SEntry>& list = ListOf(thread->mSleepDue);
  const std::uint32_t at = thread->mSleepIndex;
  const SEntry last = list.back();
  list[at] = last;
  last.mThread->mSleepIndex = at;
  list.pop_back();
  --mCount;
}

void CTaskTimedSleepers::TakeFrom(
  std::vector<SEntry>& list,
  const std::uint32_t walk,
  std::vector<CTaskThread*>& out
)
{
  // Ended ones out; the rest keep their order, and only the moved ones learn their new slot.
  std::size_t kept = 0u;
  for (std::size_t i = 0u; i < list.size(); ++i) {
    const SEntry entry = list[i];
    if (entry.mDue <= walk) {
      out.push_back(entry.mThread);
      --mCount;
      continue;
    }
    if (kept != i) {
      list[kept] = entry;
      entry.mThread->mSleepIndex = static_cast<std::uint32_t>(kept);
    }
    ++kept;
  }
  list.resize(kept);
}

void CTaskTimedSleepers::TakeDue(
  const std::uint32_t walk,
  std::vector<CTaskThread*>& out
)
{
  if (mCount == 0u) {
    return;
  }
  if (mWheel != nullptr) {
    TakeFrom((*mWheel)[walk % kWheelSlots], walk, out);
    return;
  }
  if (walk < mFlatNext) {
    return;
  }
  TakeFrom(mFlat, walk, out);
  mFlatNext = UINT32_MAX;
  for (const SEntry& entry : mFlat) {
    if (entry.mDue < mFlatNext) {
      mFlatNext = entry.mDue;
    }
  }
}

void CTaskTimedSleepers::TakeAll(
  std::vector<CTaskThread*>& out
)
{
  for (const SEntry& entry : mFlat) {
    out.push_back(entry.mThread);
  }
  mFlat.clear();
  if (mWheel != nullptr) {
    for (std::vector<SEntry>& bucket : *mWheel) {
      for (const SEntry& entry : bucket) {
        out.push_back(entry.mThread);
      }
      bucket.clear();
    }
  }
  mFlatNext = mWheel != nullptr ? 0u : UINT32_MAX;
  mCount = 0u;
}

void CTaskStage::SleepTimed(
  CTaskThread* const thread
)
{
  thread->ListUnlink();
  thread->mAsleep = true;
  // Its visits at the next walks would count the frames down; the one that takes the last runs it.
  thread->mSleepDue = mWalkCount + static_cast<std::uint32_t>(thread->mPendingFrames);
  mTimedSleepers.Add(thread);
}

int CTaskStage::TimedPendingNow(
  const CTaskThread* const thread
) const noexcept
{
  return static_cast<int>(thread->mSleepDue - LastWalkPast(thread));
}

std::uint32_t CTaskStage::LastWalkPast(
  const CTaskThread* const thread
) const noexcept
{
  // This one once the walk has passed its place, else the one before.
  return mWalking && thread->mOrderKey > mWalkKey ? mWalkCount - 1u : mWalkCount;
}

void CTaskStage::WakeSleepers()
{
  const std::vector<CTaskThread*> sleepers = mSleepers; // each wake takes one out
  for (CTaskThread* const thread : sleepers) {
    Wake(thread);
  }
  if (sim_TaskSleepCheck) { // nobody left the walk
    for (auto* item = mThreads.mNext; item != static_cast<TDatListItem<CTaskThread, void>*>(&mThreads);
         item = item->mNext) {
      static_cast<CTaskThread*>(item)->mCheckAsleep = false;
    }
  }
}
#endif

void CTaskStage::Teardown()
{
  mActive = false;
#if SCFA_ARCH_64BIT // sim_TaskSleep
  FlushSleepers();
#endif

  while (!mThreads.ListIsSingleton()) {
    auto* const thread = static_cast<CTaskThread*>(mThreads.mNext);
    delete thread;
  }

  while (!mStagedThreads.ListIsSingleton()) {
    auto* const thread = static_cast<CTaskThread*>(mStagedThreads.mNext);
    delete thread;
  }
}

/**
 * Executes frame-step for all main-list threads, applies staged/destroy
 * side effects, then splices processed list back before current main head.
 */
void CTaskStage::UserFrame()
{
#if SCFA_ARCH_64BIT
  // Added in our engine implementation (task_QuietStages): nobody to visit, and no sleeper that a switch wakes.
  if (task_QuietStages && sim_TaskSleep && sim_EntitySubsets && sim_SubsetTimedWaits && NextWalkIsQuiet()) {
    ++mWalkCount;
    mWalkKey = 0;
    return;
  }
#endif
  TDatList<CTaskThread, void> processed;
  auto* const stageSentinel = static_cast<TDatListItem<CTaskThread, void>*>(&mThreads);
  auto* const processedSentinel = static_cast<TDatListItem<CTaskThread, void>*>(&processed);

#if SCFA_ARCH_64BIT // task_WalkAhead
  WalkTrail trail;
#endif
#if SCFA_ARCH_64BIT
  const bool timedWaits = sim_EntitySubsets && sim_SubsetTimedWaits;
  if ((!sim_TaskSleep && !mSleepers.empty()) || (!timedWaits && !mTimedSleepers.Empty())) {
    FlushSleepers(); // a switch went off: everyone back at their places
  }
  const bool timedCheck = timedWaits && sim_EntitySubsetsCheck;
  ++mWalkCount;
  // Threads woken since the last walk rejoin at their places in this one.
  if (mWoken) {
    for (CTaskThread* const thread : mRejoinNext) {
      RejoinNow(thread);
    }
    mRejoinNext.clear();
    mWoken = !mRejoinNow.empty();
  }
  // Threads whose wait ends in this walk rejoin it too: the visit takes their last frame and runs them.
  if (mTimedSleepers.MayEnd(mWalkCount)) {
    thread_local std::vector<CTaskThread*> sEnded; // UI stages walk on the main thread
    sEnded.clear();
    mTimedSleepers.TakeDue(mWalkCount, sEnded);
    mWoken = mWoken || !sEnded.empty();
    if (task_QuietStages && sEnded.size() > 1u) {
      for (const CTaskThread* const thread : sEnded) {
        __builtin_prefetch(thread, 1);
        __builtin_prefetch(reinterpret_cast<const char*>(thread) + 64, 1);
      }
    }
    for (CTaskThread* const thread : sEnded) {
      if (task_QuietStages) {
        __builtin_prefetch(thread->mTaskTop);
      }
      thread->mPendingFrames = static_cast<int>(thread->mSleepDue - (mWalkCount - 1u)); // 1: this walk takes the last
      thread->mSleepDue = 0u;
      thread->mAsleep = false;
      thread->mRejoin = true;
      RejoinNow(thread);
    }
  }
  mWalking = true;
  mWalkKey = 0;
#endif
  CTaskThread* firstRetry = nullptr;
  auto* stageNode = mThreads.mNext;
  while (true) {
#if SCFA_ARCH_64BIT // sim_TaskSleep
    CTaskThread* thread = nullptr;
    if (
      mWoken && !mRejoinNow.empty() &&
      (stageNode == stageSentinel || mRejoinNow.front().mOrderKey < static_cast<CTaskThread*>(stageNode)->mOrderKey)
    ) {
      std::pop_heap(mRejoinNow.begin(), mRejoinNow.end(), LaterPlace{});
      thread = mRejoinNow.back().mThread;
      mRejoinNow.pop_back();
      thread->mRejoin = false;
    } else if (stageNode != stageSentinel) {
      thread = static_cast<CTaskThread*>(stageNode);
    } else {
      break;
    }
    mWalkKey = thread->mOrderKey;
    thread->mSleepRequest = false;
    trail.Visit(thread);
#else
    if (stageNode == stageSentinel) {
      break;
    }
    auto* const thread = static_cast<CTaskThread*>(stageNode);
#endif
    thread->ListLinkBefore(&processed);

#if SCFA_ARCH_64BIT
    if (mCheckNoted && thread->mCheckDue != 0u) {
      // sim_EntitySubsetsCheck: a thread that would be asleep in a wait comes here with the frames it would have when
      // it rejoins; anything else wrote its wait without the wake that brings a sleeping thread back.
      const int expected = static_cast<int>(thread->mCheckDue - (mWalkCount - 1u));
      if (thread->mPendingFrames != expected) {
        static int sReported = 0;
        if (++sReported <= 20) {
          scfa::Warnf(
            "SUBSETS-CHECK: timed wait of a %s thread has %d frames, %d expected (walk %u)",
            thread->mTaskTop != nullptr ? typeid(*thread->mTaskTop).name() : "taskless",
            thread->mPendingFrames,
            expected,
            mWalkCount
          );
        }
      }
      thread->mCheckDue = 0u;
    }
#endif
    const int stepResult = RunThreadUserFrameStep(thread);
    if (stepResult == -2) {
#if SCFA_ARCH_64BIT // sim_TaskSleep
      LinkLast(thread);
#else
      thread->ListLinkBefore(&mThreads);
#endif
      if (!firstRetry) {
        firstRetry = thread;
      }
#if SCFA_ARCH_64BIT // sim_TaskSleep
      if (!mRejoinNow.empty()) {
        firstRetry = nullptr; // a woken task can still advance the parent
      }
#endif
      if (mThreads.mNext == firstRetry) {
        SkipBlockedLaps(mThreads);
        firstRetry = nullptr;
      }
      stageNode = mThreads.mNext;
      continue;
    }

    firstRetry = nullptr;
    if (stepResult == -1) {
      delete thread;
    }
#if SCFA_ARCH_64BIT // sim_TaskSleep
    else if (thread->mSleepRequest && stepResult == 0 && !thread->mStaged && thread->mPendingFrames == 1) {
      // Its task asked to sleep and the step left it waiting one frame (it ran and returned 1): out of the walk.
      thread->ListUnlink();
      thread->mAsleep = true;
      thread->mSleepIndex = static_cast<std::uint32_t>(mSleepers.size());
      mSleepers.push_back(thread);
    } else if (timedWaits && stepResult == 0 && !thread->mStaged && thread->mPendingFrames > 1) {
      // It waits more frames: its next visits would only count them down.
      if (timedCheck) {
        static bool sNoted = false;
        if (!sNoted) {
          sNoted = true;
          scfa::Logf("sim_EntitySubsetsCheck: comparing task waits with the walk\n");
        }
        mCheckNoted = true;
        thread->mCheckDue = mWalkCount + static_cast<std::uint32_t>(thread->mPendingFrames);
      } else {
        SleepTimed(thread);
      }
    }
#endif

    stageNode = mThreads.mNext;
  }
#if SCFA_ARCH_64BIT // sim_TaskSleep
  mWalking = false;
  mWoken = !mRejoinNext.empty(); // the others have rejoined this walk
#endif

  auto* const localHead = processed.mNext;
  if (localHead != processedSentinel) {
    auto* const localTail = processed.mPrev;
    auto* const stageFirst = mThreads.mNext;
    auto* const stageBeforeFirst = stageFirst->mPrev;

    stageBeforeFirst->mNext = localHead;
    stageFirst->mPrev = localTail;
    localTail->mNext = stageFirst;
    localHead->mPrev = stageBeforeFirst;

    processed.mNext = processedSentinel;
    processed.mPrev = processedSentinel;
  }
}

/**
 * Writes owned thread-pointer lanes for main list and staged list, each
 * terminated by a null pointer lane.
 */
void CTaskStage::SerializeThreads(
  scfa::WriteArchive* const archive
) const
{
#if SCFA_ARCH_64BIT                               // sim_TaskSleep
  const_cast<CTaskStage*>(this)->FlushSleepers(); // a save holds every thread at its place
#endif
  const scfa::RRef nullOwner{};
  for (const CTaskThread* const node : mThreads.owners()) {
    const scfa::RRef threadRef = SerializeTaskThreadPointer(node);
    scfa::WriteRawPointer(archive, threadRef, scfa::TrackedPointerState::Owned, nullOwner);
  }

  const scfa::RRef nullThread = SerializeTaskThreadPointer(nullptr);
  scfa::WriteRawPointer(archive, nullThread, scfa::TrackedPointerState::Owned, nullOwner);

  for (const CTaskThread* const node : mStagedThreads.owners()) {
    const scfa::RRef threadRef = SerializeTaskThreadPointer(node);
    scfa::WriteRawPointer(archive, threadRef, scfa::TrackedPointerState::Owned, nullOwner);
  }

  scfa::WriteRawPointer(archive, nullThread, scfa::TrackedPointerState::Owned, nullOwner);
}

/**
 * Reads owned thread-pointer lanes and relinks decoded nodes into stage main
 * list followed by stage staged-list.
 */
void CTaskStage::DeserializeThreads(
  scfa::ReadArchive* const archive
)
{
  const scfa::RRef nullOwner{};

  while (CTaskThread* const thread = ReadOwnedTaskThreadPointer(archive, nullOwner)) {
#if SCFA_ARCH_64BIT // sim_TaskSleep
    LinkLast(thread);
#else
    thread->ListLinkBefore(&mThreads);
#endif
  }

  while (CTaskThread* const thread = ReadOwnedTaskThreadPointer(archive, nullOwner)) {
    thread->ListLinkBefore(&mStagedThreads);
  }
}

CTaskThreadTypeInfo::~CTaskThreadTypeInfo() = default;

const char* CTaskThreadTypeInfo::GetName() const
{
  return "CTaskThread";
}

void CTaskThreadTypeInfo::Init()
{
  size_ = sizeof(CTaskThread);
  scfa::RType::Init();
  Finish();
}

/**
 * Constructs and preregisters RTTI descriptor for `CTaskStage`.
 */
CTaskStageTypeInfo::CTaskStageTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CTaskStage), this);
}

CTaskStageTypeInfo::~CTaskStageTypeInfo() = default;

const char* CTaskStageTypeInfo::GetName() const
{
  return "CTaskStage";
}

void CTaskStageTypeInfo::Init()
{
  size_ = sizeof(CTaskStage);
  newRefFunc_ = &NewTaskStageRef;
  deleteFunc_ = &DeleteTaskStage;
  ctorRefFunc_ = &ConstructTaskStageRef;
  dtrFunc_ = &DestroyTaskStageOnly;
  scfa::RType::Init();
  Finish();
}

namespace moho
{
  void CTaskThread::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CTaskThread()), 0u);
  }

  struct CTaskThreadConstruct : scfa::SerConstructHelper<CTaskThread>
  {};
} // namespace moho

namespace
{
  moho::CTaskThreadConstruct gCTaskThreadConstruct;
} // namespace

namespace moho
{
  struct CTaskThreadSerializer : scfa::SerSaveLoadHelper<CTaskThread>
  {};
} // namespace moho

namespace
{
  moho::CTaskThreadSerializer gCTaskThreadSerializer;
} // namespace

namespace moho
{
  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTaskStage>::Deserialize`.
   */
  void CTaskStage::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {

    archive->ReadBool(&mActive);
    DeserializeThreads(archive);
  }

  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTaskStage>::Serialize`.
   */
  void CTaskStage::MemberSerialize(
    scfa::WriteArchive* const archive
  )
  {

    archive->WriteBool(mActive);
    SerializeThreads(archive);
  }
} // namespace moho

namespace moho
{
  struct CTaskStageSerializer : scfa::SerSaveLoadHelper<CTaskStage>
  {};
} // namespace moho

namespace
{
  moho::CTaskStageSerializer gCTaskStageSerializer;
} // namespace
