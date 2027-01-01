// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitReclaimTaskTypeInfo.h"

#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitReclaimTask.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] moho::CUnitReclaimTaskTypeInfo* AcquireCUnitReclaimTaskTypeInfo()
  {
    static moho::CUnitReclaimTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::CUnitReclaimTask), &sInstance);
    return &sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitReclaimTaskRef(
    moho::CUnitReclaimTask* const object
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = scfa::RTypeOf<moho::CUnitReclaimTask>();
    scfa::RRef_CUnitReclaimTask(&out, object);
    return out;
  }
} // namespace

namespace moho
{
  const char* CUnitReclaimTaskTypeInfo::GetName() const
  {
    return "CUnitReclaimTask";
  }

  /**
   * Sets reclaim-task reflected size/callback lanes, registers reflected base
   * slices, and finalizes type-info initialization.
   */
  void CUnitReclaimTaskTypeInfo::Init()
  {
    size_ = sizeof(CUnitReclaimTask);
    AssignAllLifecycleCallbacks(this);
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Assigns all lifecycle callbacks (`NewRef`, `CtrRef`, delete, destruct)
   * to one reclaim-task type descriptor.
   */
  scfa::RType* CUnitReclaimTaskTypeInfo::AssignAllLifecycleCallbacks(
    scfa::RType* const typeInfo
  )
  {
    AssignCtorCallbacks(typeInfo);
    AssignDtorCallbacks(typeInfo);
    return typeInfo;
  }

  /**
   * Assigns constructor-lane callbacks (`NewRef`, `CtrRef`) to one reclaim-task
   * type descriptor.
   */
  scfa::RType* CUnitReclaimTaskTypeInfo::AssignCtorCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &CUnitReclaimTaskTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &CUnitReclaimTaskTypeInfo::CtrRef;
    return typeInfo;
  }

  /**
   * Assigns destructor-lane callbacks (delete + in-place destruct) to one
   * reclaim-task type descriptor.
   */
  scfa::RType* CUnitReclaimTaskTypeInfo::AssignDtorCallbacks(
    scfa::RType* const typeInfo
  )
  {
    typeInfo->deleteFunc_ = &CUnitReclaimTaskTypeInfo::Delete;
    typeInfo->dtrFunc_ = &CUnitReclaimTaskTypeInfo::Destruct;
    return typeInfo;
  }

  void __stdcall CUnitReclaimTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  void __stdcall CUnitReclaimTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitReclaimTask, Listener<ECommandEvent>>()
    );
  }

  scfa::RRef CUnitReclaimTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitReclaimTask>();
  }

  scfa::RRef CUnitReclaimTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitReclaimTask>(objectStorage);

    return MakeCUnitReclaimTaskRef(static_cast<CUnitReclaimTask*>(object));
  }

  void CUnitReclaimTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitReclaimTask*>(objectStorage);
  }

  void CUnitReclaimTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitReclaimTask*>(objectStorage);
    if (!object) {
      return;
    }

    object->~CUnitReclaimTask();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  AcquireCUnitReclaimTaskTypeInfo_13dd41,
  AcquireCUnitReclaimTaskTypeInfo
)
