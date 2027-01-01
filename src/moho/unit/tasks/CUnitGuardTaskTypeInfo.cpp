// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitGuardTaskTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitGuardTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

} // namespace

namespace moho
{
  /**
   * Constructs/preregisters the startup `CUnitGuardTaskTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CUnitGuardTaskTypeInfo()
  {
    static CUnitGuardTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CUnitGuardTask), &sInstance);
    return &sInstance;
  }

  const char* CUnitGuardTaskTypeInfo::GetName() const
  {
    return "CUnitGuardTask";
  }

  /**
   * Sets reflected object size/callback lanes, then registers
   * `CCommandTask` and `Listener<ECommandEvent>` base metadata.
   */
  void CUnitGuardTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitGuardTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitGuardTaskTypeInfo::NewRef,
      &CUnitGuardTaskTypeInfo::CtrRef,
      &CUnitGuardTaskTypeInfo::Delete,
      &CUnitGuardTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the primary reflection base.
   */
  void __stdcall CUnitGuardTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<ECommandEvent>` as the secondary reflection base at
   * offset `0x34`.
   */
  void __stdcall CUnitGuardTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitGuardTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitGuardTask` and returns a typed reflection ref.
   */
  scfa::RRef CUnitGuardTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitGuardTask>();
  }

  /**
   * Constructs one `CUnitGuardTask` in caller-provided storage and returns a
   * typed reflection ref.
   */
  scfa::RRef CUnitGuardTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    CUnitGuardTask* task = nullptr;
    if (objectStorage != nullptr) {
      task = new (objectStorage) CUnitGuardTask();
    }

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitGuardTask>(task);
    return ref;
  }

  /**
   * Deletes one heap-owned `CUnitGuardTask`.
   */
  void CUnitGuardTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitGuardTask*>(objectStorage);
  }

  /**
   * Runs the in-place `CUnitGuardTask` destructor body.
   */
  void CUnitGuardTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitGuardTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitGuardTask();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitGuardTaskTypeInfo_15e799,
  moho::preregister_CUnitGuardTaskTypeInfo
)
