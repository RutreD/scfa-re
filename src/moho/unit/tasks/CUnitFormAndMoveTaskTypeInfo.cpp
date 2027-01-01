// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFormAndMoveTaskTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitFormAndMoveTask.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitFormAndMoveTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  void AddBaseField(
    scfa::RType* const typeInfo,
    scfa::RType* const baseType,
    const std::int32_t offset
  )
  {
    scfa::AddReflectedBaseType(typeInfo, baseType, offset);
  }

  [[nodiscard]] scfa::RRef MakeFormAndMoveTaskRef(
    moho::CUnitFormAndMoveTask* const task
  )
  {
    return scfa::RRef{task, scfa::RTypeOf<moho::CUnitFormAndMoveTask>()};
  }

  /**
   * Assigns allocator and placement-constructor callback lanes to this type
   * descriptor.
   */
  void AssignCtorCallbacks(
    TypeInfo& typeInfo
  )
  {
    typeInfo.newRefFunc_ = &moho::CUnitFormAndMoveTaskTypeInfo::NewRef;
    typeInfo.ctorRefFunc_ = &moho::CUnitFormAndMoveTaskTypeInfo::CtrRef;
  }

  /**
   * Assigns delete and in-place-destruct callback lanes to this type
   * descriptor.
   */
  void AssignDtorCallbacks(
    TypeInfo& typeInfo
  )
  {
    typeInfo.deleteFunc_ = &moho::CUnitFormAndMoveTaskTypeInfo::Delete;
    typeInfo.dtrFunc_ = &moho::CUnitFormAndMoveTaskTypeInfo::Destruct;
  }

  /**
   * Assigns all lifecycle callback lanes (`NewRef`, `CtrRef`, `Delete`,
   * `Destruct`) on this type descriptor.
   */
  void AssignAllLifecycleCallbacks(
    TypeInfo& typeInfo
  )
  {
    AssignCtorCallbacks(typeInfo);
    AssignDtorCallbacks(typeInfo);
  }
} // namespace

namespace moho
{
  /**
   * Constructs one type-info owner and preregisters
   * `CUnitFormAndMoveTask` RTTI binding.
   */
  CUnitFormAndMoveTaskTypeInfo::CUnitFormAndMoveTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitFormAndMoveTask), this);
  }

  CUnitFormAndMoveTaskTypeInfo::~CUnitFormAndMoveTaskTypeInfo() = default;

  /**
   * Returns the reflected type-name literal for `CUnitFormAndMoveTask`.
   */
  const char* CUnitFormAndMoveTaskTypeInfo::GetName() const
  {
    return "CUnitFormAndMoveTask";
  }

  /**
   * Sets reflected size/callback lanes, registers reflected base slices, and
   * finalizes type-info initialization.
   */
  void CUnitFormAndMoveTaskTypeInfo::Init()
  {
    size_ = sizeof(CUnitFormAndMoveTask);
    AssignAllLifecycleCallbacks(*this);
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_EAiNavigatorEvent(this);
    AddBase_Listener_EFormationdStatus(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the reflected primary base.
   */
  void CUnitFormAndMoveTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(typeInfo, scfa::RTypeOf<moho::CCommandTask>(), 0x00);
  }

  /**
   * Registers `Listener<EAiNavigatorEvent>` as reflected secondary base at
   * offset `0x34`.
   */
  void CUnitFormAndMoveTaskTypeInfo::AddBase_Listener_EAiNavigatorEvent(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::EAiNavigatorEvent>>(),
      scfa::BaseSubobjectOffset<CUnitFormAndMoveTask, Listener<EAiNavigatorEvent>>()
    );
  }

  /**
   * Registers `Listener<EFormationdStatus>` as reflected secondary base at
   * offset `0x44`.
   */
  void CUnitFormAndMoveTaskTypeInfo::AddBase_Listener_EFormationdStatus(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::EFormationdStatus>>(),
      scfa::BaseSubobjectOffset<CUnitFormAndMoveTask, Listener<EFormationdStatus>>()
    );
  }

  /**
   * Registers `Listener<ECommandEvent>` as reflected secondary base at
   * offset `0x54`.
   */
  void CUnitFormAndMoveTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    AddBaseField(
      typeInfo,
      scfa::RTypeOf<moho::Listener<moho::ECommandEvent>>(),
      scfa::BaseSubobjectOffset<CUnitFormAndMoveTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one `CUnitFormAndMoveTask` and returns a typed reflection ref.
   */
  scfa::RRef CUnitFormAndMoveTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitFormAndMoveTask>();
  }

  /**
   * Placement-constructs one `CUnitFormAndMoveTask` in caller storage and
   * returns a typed reflection ref.
   */
  scfa::RRef CUnitFormAndMoveTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitFormAndMoveTask>(objectStorage);
    return MakeFormAndMoveTaskRef(task);
  }

  /**
   * Deletes one heap-owned `CUnitFormAndMoveTask`.
   */
  void CUnitFormAndMoveTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitFormAndMoveTask*>(objectStorage);
  }

  /**
   * Runs in-place destructor for one `CUnitFormAndMoveTask` without
   * deallocating storage.
   */
  void CUnitFormAndMoveTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitFormAndMoveTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitFormAndMoveTask();
  }

  /**
   * Constructs the global type-info owner.
   */
  void register_CUnitFormAndMoveTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitFormAndMoveTaskTypeInfo_13bafd,
  moho::register_CUnitFormAndMoveTaskTypeInfo
)
