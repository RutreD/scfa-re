// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitMoveTaskTypeInfo.h"

#include <typeinfo>

#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

  void AddBaseField(
    scfa::RType* const typeInfo,
    scfa::RType* const baseType,
    const int offset
  )
  {
    scfa::AddReflectedBaseType(typeInfo, baseType, offset);
  }

  void Delete_CUnitMoveTask(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitMoveTask*>(objectStorage);
  }

  void Destruct_CUnitMoveTask(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<moho::CUnitMoveTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitMoveTask();
  }
} // namespace

namespace moho
{
  /**
   * Constructs/preregisters the startup `CUnitMoveTaskTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CUnitMoveTaskTypeInfo()
  {
    static CUnitMoveTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CUnitMoveTask), &sInstance);
    return &sInstance;
  }

  const char* CUnitMoveTaskTypeInfo::GetName() const
  {
    return "CUnitMoveTask";
  }

  /**
   * Sets move-task reflected size/callback lanes, registers reflected base
   * slices, and finalizes type-info initialization.
   */
  void CUnitMoveTaskTypeInfo::Init()
  {
    size_ = sizeof(CUnitMoveTask);
    AssignAllLifecycleCallbacks(*this);
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_EAiNavigatorEvent(this);
    AddBase_Listener_EFormationdStatus(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Assigns all lifecycle callbacks (`NewRef`, `CtrRef`, delete, destruct)
   * onto one move-task type descriptor.
   */
  void CUnitMoveTaskTypeInfo::AssignAllLifecycleCallbacks(
    CUnitMoveTaskTypeInfo& typeInfo
  )
  {
    AssignCtorCallbacks(typeInfo);
    AssignDtorCallbacks(typeInfo);
  }

  /**
   * Assigns constructor-lane callbacks (`NewRef`, `CtrRef`) to one move-task
   * type descriptor.
   */
  void CUnitMoveTaskTypeInfo::AssignCtorCallbacks(
    CUnitMoveTaskTypeInfo& typeInfo
  )
  {
    typeInfo.newRefFunc_ = &CUnitMoveTaskTypeInfo::NewRef;
    typeInfo.ctorRefFunc_ = &CUnitMoveTaskTypeInfo::CtrRef;
  }

  /**
   * Assigns destructor-lane callbacks (delete + in-place destruct) to one
   * move-task type descriptor.
   */
  void CUnitMoveTaskTypeInfo::AssignDtorCallbacks(
    CUnitMoveTaskTypeInfo& typeInfo
  )
  {
    typeInfo.deleteFunc_ = &Delete_CUnitMoveTask;
    typeInfo.dtrFunc_ = &Destruct_CUnitMoveTask;
  }

  /**
   * Registers `CCommandTask` as the primary base at offset 0.
   */
  void CUnitMoveTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(typeInfo, scfa::RTypeOf<moho::CCommandTask>(), 0);
  }

  /**
   * Registers the `Listener<EAiNavigatorEvent>` sub-object base.
   */
  void CUnitMoveTaskTypeInfo::AddBase_Listener_EAiNavigatorEvent(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::EAiNavigatorEvent>>(),
      scfa::BaseSubobjectOffset<CUnitMoveTask, Listener<EAiNavigatorEvent>>()
    );
  }

  /**
   * Registers the `Listener<EFormationdStatus>` sub-object base.
   */
  void CUnitMoveTaskTypeInfo::AddBase_Listener_EFormationdStatus(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::EFormationdStatus>>(),
      scfa::BaseSubobjectOffset<CUnitMoveTask, Listener<EFormationdStatus>>()
    );
  }

  /**
   * Registers the `Listener<ECommandEvent>` sub-object base.
   */
  void CUnitMoveTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::ECommandEvent>>(),
      scfa::BaseSubobjectOffset<CUnitMoveTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitMoveTask` and returns a typed reflection ref.
   */
  scfa::RRef CUnitMoveTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitMoveTask>();
  }

  /**
   * Placement-constructs one `CUnitMoveTask` in caller storage and returns
   * a typed reflection ref.
   */
  scfa::RRef CUnitMoveTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitMoveTask>(objectStorage);

    return scfa::RRef{task, scfa::RTypeOf<moho::CUnitMoveTask>()};
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitMoveTaskTypeInfo_86327d,
  moho::preregister_CUnitMoveTaskTypeInfo
)
