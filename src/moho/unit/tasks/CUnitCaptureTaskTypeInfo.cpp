// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCaptureTaskTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitCaptureTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

} // namespace

namespace moho
{
  /**
   * Constructs/preregisters the startup `CUnitCaptureTaskTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CUnitCaptureTaskTypeInfo()
  {
    static CUnitCaptureTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CUnitCaptureTask), &sInstance);
    return &sInstance;
  }

  const char* CUnitCaptureTaskTypeInfo::GetName() const
  {
    return "CUnitCaptureTask";
  }

  /**
   * Sets reflected object size/callback lanes, then registers
   * `CCommandTask` and `Listener<ECommandEvent>` base metadata.
   */
  void CUnitCaptureTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitCaptureTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCaptureTaskTypeInfo::NewRef,
      &CUnitCaptureTaskTypeInfo::CtrRef,
      &CUnitCaptureTaskTypeInfo::Delete,
      &CUnitCaptureTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the primary reflection base.
   */
  void __stdcall CUnitCaptureTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<ECommandEvent>` as the secondary reflection base at
   * offset `0x34`.
   */
  void __stdcall CUnitCaptureTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitCaptureTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitCaptureTask` and returns a typed reflection ref.
   */
  scfa::RRef CUnitCaptureTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitCaptureTask>();
  }

  /**
   * Constructs one `CUnitCaptureTask` in caller-provided storage and returns a
   * typed reflection ref.
   */
  scfa::RRef CUnitCaptureTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    CUnitCaptureTask* task = nullptr;
    if (objectStorage != nullptr) {
      task = new (objectStorage) CUnitCaptureTask();
    }

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitCaptureTask>(task);
    return ref;
  }

  /**
   * Deletes one heap-owned `CUnitCaptureTask`.
   */
  void CUnitCaptureTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitCaptureTask*>(objectStorage);
  }

  /**
   * Runs the in-place `CUnitCaptureTask` destructor body.
   */
  void CUnitCaptureTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitCaptureTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitCaptureTask();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitCaptureTaskTypeInfo_25c7bf,
  moho::preregister_CUnitCaptureTaskTypeInfo
)
