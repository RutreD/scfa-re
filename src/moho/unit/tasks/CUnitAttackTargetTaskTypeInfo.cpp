// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitAttackTargetTaskTypeInfo.h"

#include "moho/unit/tasks/CUnitAttackTargetTask.h"

#include <typeinfo>

#include "moho/ai/EAiAttackerEvent.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitAttackTargetTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `CUnitAttackTargetTask` RTTI into the reflection lookup table.
   */
  CUnitAttackTargetTaskTypeInfo::CUnitAttackTargetTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitAttackTargetTask), this);
  }

  CUnitAttackTargetTaskTypeInfo::~CUnitAttackTargetTaskTypeInfo() = default;

  const char* CUnitAttackTargetTaskTypeInfo::GetName() const
  {
    return "CUnitAttackTargetTask";
  }

  /**
   * Sets the reflected size (0x90) and wires base/allocator callbacks.
   */
  void CUnitAttackTargetTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitAttackTargetTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitAttackTargetTaskTypeInfo::NewRef,
      &CUnitAttackTargetTaskTypeInfo::CtrRef,
      &CUnitAttackTargetTaskTypeInfo::Delete,
      &CUnitAttackTargetTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_EAiAttackerEvent(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the primary reflection base.
   */
  void CUnitAttackTargetTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<EAiAttackerEvent>` as the secondary reflection base at
   * offset `0x34`.
   */
  void CUnitAttackTargetTaskTypeInfo::AddBase_Listener_EAiAttackerEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::EAiAttackerEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitAttackTargetTask, Listener<EAiAttackerEvent>>()
    );
  }

  /**
   * Registers `Listener<ECommandEvent>` as the secondary reflection base at
   * offset `0x44`.
   */
  void CUnitAttackTargetTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitAttackTargetTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitAttackTargetTask` and returns typed reflection
   * reference for it.
   */
  scfa::RRef CUnitAttackTargetTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitAttackTargetTask>();
  }

  /**
   * Placement-constructs one `CUnitAttackTargetTask` in caller-provided
   * storage and returns typed reflection reference for it.
   */
  scfa::RRef CUnitAttackTargetTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitAttackTargetTask>(objectStorage);
    return scfa::RRef{task, scfa::RTypeOf<moho::CUnitAttackTargetTask>()};
  }

  /**
   * Deletes one heap-owned `CUnitAttackTargetTask`.
   */
  void CUnitAttackTargetTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitAttackTargetTask*>(objectStorage);
  }

  /**
   * Runs in-place destructor for one `CUnitAttackTargetTask` without
   * deallocating storage.
   */
  void CUnitAttackTargetTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitAttackTargetTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitAttackTargetTask();
  }

  void register_CUnitAttackTargetTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitAttackTargetTaskTypeInfo_83cf44,
  moho::register_CUnitAttackTargetTaskTypeInfo
)
