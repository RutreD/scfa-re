// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CTask.h"

#include <cstddef>
#include <cstdlib>
#include <new>
#include <string>
#include <stdexcept>
#include <typeinfo>

#include "CTaskThread.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "moho/misc/StatItem.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{
  bool gCTaskTypeInfoPreregistered = false;

  /**
   * Constructs the process-wide CTaskTypeInfo and pre-registers it as the
   * reflected type for CTask.
   */
  [[nodiscard]] scfa::RType* InitializeCTaskTypeInfoStorage()
  {
    static moho::CTaskTypeInfo sInstance;
    if (!gCTaskTypeInfoPreregistered) {
      scfa::PreRegisterRType(typeid(moho::CTask), &sInstance);
      gCTaskTypeInfoPreregistered = true;
    }

    return &sInstance;
  }

  /**
   * Packs one `CTask` pointer into `RRef` lanes using reflected dynamic type
   * ownership when available.
   */
  scfa::RRef MakeCTaskRef(
    CTask* task
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::CachedLookup<CTask>(CTask::sType);
    if (!task) {
      return out;
    }

    scfa::RType* dynamicType = scfa::CachedLookup<CTask>(CTask::sType);
    try {
      dynamicType = scfa::LookupRType(typeid(*task));
    } catch (...) {
      dynamicType = scfa::CachedLookup<CTask>(CTask::sType);
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType->IsDerivedFrom(scfa::CachedLookup<CTask>(CTask::sType), &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = task;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(task, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  /**
   * Upcasts one reflected reference lane to `CTask` and returns the resulting
   * object pointer (or null on mismatch).
   */
  [[nodiscard]] CTask* UpcastCTaskRef(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::CachedLookup<CTask>(CTask::sType));
    return static_cast<CTask*>(upcast.mObj);
  }

  CTask* ReadCTaskPointer(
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
    CTask* const task = UpcastCTaskRef(source);
    if (task) {
      return task;
    }

    const char* const expected = scfa::CachedLookup<CTask>(CTask::sType)->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "CTask",
      actual ? actual : "null"
    );
    throw std::runtime_error(msg.c_str());
  }

  struct CTaskReflectionBootstrap
  {
    CTaskReflectionBootstrap()
    {
      moho::register_CTaskTypeInfo();
    }
  };

  [[maybe_unused]] CTaskReflectionBootstrap gCTaskReflectionBootstrap;

} // namespace

namespace moho
{
  /**
   * Materializes the startup `CTaskTypeInfo` descriptor.
   */
  void register_CTaskTypeInfo()
  {
    (void)InitializeCTaskTypeInfoStorage();
  }
} // namespace moho

scfa::RType* CTask::sType = nullptr;

scfa::RType* CTask::StaticGetClass()
{
  return scfa::CachedLookup<CTask>(CTask::sType);
}

/**
 * Loads one `CTask` base lane through reflected type metadata.
 */
void moho::ReadCTaskBase(
  scfa::ReadArchive* const archive,
  void* const object,
  const scfa::RRef& ownerRef
)
{
  scfa::RType* taskType = CTask::sType;
  if (!taskType) {
    taskType = scfa::LookupRType(typeid(CTask));
    CTask::sType = taskType;
  }

  archive->Read(taskType, object, ownerRef);
}

/**
 * Saves one `CTask` base lane through reflected type metadata.
 */
void moho::WriteCTaskBase(
  scfa::WriteArchive* const archive,
  const void* const object,
  const scfa::RRef& ownerRef
)
{
  scfa::RType* taskType = CTask::sType;
  if (!taskType) {
    taskType = scfa::LookupRType(typeid(CTask));
    CTask::sType = taskType;
  }

  archive->Write(taskType, object, ownerRef);
}

/**
 * Resets task vtable, resumes owning thread, interrupts subtasks above this task,
 * unlinks this task from the thread stack, and signals pending destroy-guard.
 */
CTask::~CTask()
{
  if (mOwnerThread != nullptr) {
    mOwnerThread->SetPendingFrames(0);
    mOwnerThread->Unstage();

    TaskInterruptSubtasks();

    CTask** slot = &mOwnerThread->mTaskTop;
    while (*slot != this) {
      slot = &(*slot)->mSubtask;
    }

    *slot = mSubtask;
    mSubtask = nullptr;
    mOwnerThread = nullptr;
  }

  if (mDestroyFlag != nullptr) {
    *mDestroyFlag = true;
  }
}

/**
 * Initializes task state and pushes this task to the owning thread stack when
 * a thread is provided.
 */
CTask::CTask(
  CTaskThread* const thread,
  const bool owning
)
{

  if (thread != nullptr) {
    mAutoDelete = owning;
    mOwnerThread = thread;
    mSubtask = thread->mTaskTop;
    thread->mTaskTop = this;
#if SCFA_ARCH_64BIT
    TaskSleepWake(
      thread
    ); // Added in our engine implementation (sim_TaskSleep): a new top task runs at the thread's next visit
#endif
  }
}

/**
 * Pops tasks above `this` from the owning thread stack and deletes only
 * auto-delete tasks.
 */
void CTask::TaskInterruptSubtasks()
{
  CTaskThread* const thread = mOwnerThread;
  if (thread == nullptr) {
    return;
  }

#if SCFA_ARCH_64BIT
  if (thread->mTaskTop != this) {
    TaskSleepWake(thread); // Added in our engine implementation (sim_TaskSleep): the top task changes
  }
#endif
  while (thread->mTaskTop != this) {
    CTask* const task = thread->mTaskTop;
    if (task != nullptr) {
      thread->mTaskTop = task->mSubtask;
      const bool autoDelete = task->mAutoDelete;
      task->mSubtask = nullptr;
      task->mOwnerThread = nullptr;
      if (autoDelete) {
        delete task;
      }
    }
  }
}

/**
 * Updates thread pending frame count, unstages thread, and optionally interrupts
 * subtask stack above this task.
 */
void CTask::TaskResume(
  const bool recursiveInterrupt,
  const int pendingFrames
)
{
  CTaskThread* const thread = mOwnerThread;
  if (thread == nullptr) {
    return;
  }

  thread->SetPendingFrames(pendingFrames);
  thread->Unstage();
  if (recursiveInterrupt) {
    TaskInterruptSubtasks();
  }
}

/**
 * Allocates one `CTaskThread` on `stage` and pushes `dispatch` onto that
 * thread's task stack, keeping the previous top as `dispatch->mSubtask`.
 */
CTaskThread* CTask::CreateTaskThread(
  CTask* const dispatch,
  CTaskStage* const stage,
  const bool own
)
{
  if (dispatch == nullptr) {
    return nullptr;
  }

  auto* const taskThread = new CTaskThread(stage);
  dispatch->mAutoDelete = own;
  dispatch->mOwnerThread = taskThread;
  dispatch->mSubtask = taskThread->mTaskTop;
  taskThread->mTaskTop = dispatch;
  return taskThread;
}

CTaskTypeInfo::~CTaskTypeInfo() = default;

const char* CTaskTypeInfo::GetName() const
{
  return "CTask";
}

void CTaskTypeInfo::Init()
{
  size_ = sizeof(CTask);
  scfa::RType::Init();
  Finish();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CTaskTypeInfo_e70b77,
  moho::register_CTaskTypeInfo
)

SCFA_PREREGISTER_INIT(
  InitializeCTaskTypeInfoStorage_e70b77,
  InitializeCTaskTypeInfoStorage
)

namespace moho
{
  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTask>::Deserialize`.
   */
  void CTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    CTask* subtask = mSubtask;
    subtask = ReadCTaskPointer(archive, scfa::RRef{});
    (void)subtask;
  }

  /**
   * Inlined into `scfa::SerSaveLoadHelper<CTask>::Serialize`.
   */
  void CTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef subtaskRef = MakeCTaskRef(mSubtask);
    scfa::WriteRawPointer(archive, subtaskRef, scfa::TrackedPointerState::Unowned, scfa::RRef{});
  }
} // namespace moho

namespace moho
{
  struct CTaskSerializer : scfa::SerSaveLoadHelper<CTask>
  {};
} // namespace moho

namespace
{
  moho::CTaskSerializer gCTaskSerializer;
} // namespace
