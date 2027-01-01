// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitMeleeAttackTargetTaskTypeInfo.h"

#include <typeinfo>

#include "moho/ai/EAiAttackerEvent.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitMeleeAttackTargetTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

} // namespace

namespace moho
{
  /**
   * Preregisters `CUnitMeleeAttackTargetTask` RTTI into the reflection
   * lookup table.
   */
  CUnitMeleeAttackTargetTaskTypeInfo::CUnitMeleeAttackTargetTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitMeleeAttackTargetTask), this);
  }

  /**
   * Constructs the static descriptor in place on first call and returns it.
   */
  scfa::RType* preregister_CUnitMeleeAttackTargetTaskTypeInfo()
  {
    static moho::CUnitMeleeAttackTargetTaskTypeInfo sInstance;
    return &sInstance;
  }

  CUnitMeleeAttackTargetTaskTypeInfo::~CUnitMeleeAttackTargetTaskTypeInfo() = default;

  /**
   * Returns the reflected type name literal for
   * `CUnitMeleeAttackTargetTask`.
   */
  const char* CUnitMeleeAttackTargetTaskTypeInfo::GetName() const
  {
    return "CUnitMeleeAttackTargetTask";
  }

  /**
   * Sets reflected size (0x90), wires allocator callbacks, registers base
   * lanes, then finalizes reflection metadata.
   */
  void CUnitMeleeAttackTargetTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitMeleeAttackTargetTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitMeleeAttackTargetTaskTypeInfo::NewRef,
      &CUnitMeleeAttackTargetTaskTypeInfo::CtrRef,
      &CUnitMeleeAttackTargetTaskTypeInfo::Delete,
      &CUnitMeleeAttackTargetTaskTypeInfo::Destruct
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
  void CUnitMeleeAttackTargetTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<EAiAttackerEvent>` as a secondary base at offset
   * `0x34`.
   */
  void CUnitMeleeAttackTargetTaskTypeInfo::AddBase_Listener_EAiAttackerEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::EAiAttackerEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitMeleeAttackTargetTask, Listener<EAiAttackerEvent>>()
    );
  }

  /**
   * Registers `Listener<ECommandEvent>` as a secondary base at offset
   * `0x44`.
   */
  void CUnitMeleeAttackTargetTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitMeleeAttackTargetTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitMeleeAttackTargetTask` and returns a typed reflection
   * ref.
   */
  scfa::RRef CUnitMeleeAttackTargetTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitMeleeAttackTargetTask>();
  }

  /**
   * Placement-constructs one `CUnitMeleeAttackTargetTask` in caller-provided
   * storage and returns typed reflection ref.
   */
  scfa::RRef CUnitMeleeAttackTargetTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitMeleeAttackTargetTask>(objectStorage);
    return scfa::RRef{task, scfa::RTypeOf<moho::CUnitMeleeAttackTargetTask>()};
  }

  /**
   * Deletes one heap-owned `CUnitMeleeAttackTargetTask`.
   */
  void CUnitMeleeAttackTargetTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitMeleeAttackTargetTask*>(objectStorage);
  }

  /**
   * Runs in-place destructor for one `CUnitMeleeAttackTargetTask` without
   * deallocating storage.
   */
  void CUnitMeleeAttackTargetTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitMeleeAttackTargetTask*>(objectStorage);
    task->~CUnitMeleeAttackTargetTask();
  }
} // namespace moho

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitMeleeAttackTargetTaskTypeInfo_615270,
  moho::preregister_CUnitMeleeAttackTargetTaskTypeInfo
)
