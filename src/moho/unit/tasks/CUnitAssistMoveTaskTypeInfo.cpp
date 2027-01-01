// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitAssistMoveTaskTypeInfo.h"

#include "moho/unit/tasks/CUnitAssistMoveTask.h"

#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitAssistMoveTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeAssistMoveTaskRef(
    moho::CUnitAssistMoveTask* const task
  )
  {
    return scfa::RRef{task, scfa::RTypeOf<moho::CUnitAssistMoveTask>()};
  }
} // namespace

namespace moho
{
  /**
   * Preregisters `CUnitAssistMoveTask` RTTI into the reflection lookup table.
   */
  CUnitAssistMoveTaskTypeInfo::CUnitAssistMoveTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitAssistMoveTask), this);
  }

  CUnitAssistMoveTaskTypeInfo::~CUnitAssistMoveTaskTypeInfo() = default;

  const char* CUnitAssistMoveTaskTypeInfo::GetName() const
  {
    return "CUnitAssistMoveTask";
  }

  /**
   * Sets the reflected size (0x68) and wires base/allocator callbacks.
   */
  void CUnitAssistMoveTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitAssistMoveTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitAssistMoveTaskTypeInfo::NewRef,
      &CUnitAssistMoveTaskTypeInfo::CtrRef,
      &CUnitAssistMoveTaskTypeInfo::Delete,
      &CUnitAssistMoveTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as reflection base for `CUnitAssistMoveTask`.
   */
  void CUnitAssistMoveTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Allocates one `CUnitAssistMoveTask` and returns a typed reflection
   * reference to it.
   */
  scfa::RRef CUnitAssistMoveTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitAssistMoveTask>();
  }

  /**
   * Placement-constructs one `CUnitAssistMoveTask` in caller storage and
   * returns a typed reflection reference to it.
   */
  scfa::RRef CUnitAssistMoveTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitAssistMoveTask>(objectStorage);
    return MakeAssistMoveTaskRef(static_cast<CUnitAssistMoveTask*>(task));
  }

  /**
   * Deletes one heap-owned `CUnitAssistMoveTask`.
   */
  void CUnitAssistMoveTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitAssistMoveTask*>(objectStorage);
  }

  /**
   * Runs in-place destructor for one `CUnitAssistMoveTask` without
   * deallocating storage.
   */
  void CUnitAssistMoveTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<CUnitAssistMoveTask>(objectStorage);
  }

  void register_CUnitAssistMoveTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitAssistMoveTaskTypeInfo_aa59cd,
  moho::register_CUnitAssistMoveTaskTypeInfo
)
