// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitRepairTaskTypeInfo.h"

#include "moho/unit/tasks/CUnitRepairTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitRepairTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Preregisters `CUnitRepairTask` RTTI into the reflection lookup table.
   */
  CUnitRepairTaskTypeInfo::CUnitRepairTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitRepairTask), this);
  }

  CUnitRepairTaskTypeInfo::~CUnitRepairTaskTypeInfo() = default;

  const char* CUnitRepairTaskTypeInfo::GetName() const
  {
    return "CUnitRepairTask";
  }

  /**
   * Sets the reflected size (0x9C) and wires base / allocator callbacks.
   */
  void CUnitRepairTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitRepairTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitRepairTaskTypeInfo::NewRef,
      &CUnitRepairTaskTypeInfo::CtrRef,
      &CUnitRepairTaskTypeInfo::Delete,
      &CUnitRepairTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    AddBase_Listener_ECommandEvent(this);
    Finish();
  }

  /**
   * Registers `CCommandTask` as the primary reflection base at offset 0.
   */
  void __stdcall CUnitRepairTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  /**
   * Registers `Listener<ECommandEvent>` as the secondary reflection base at
   * offset `0x34`.
   */
  void __stdcall CUnitRepairTaskTypeInfo::AddBase_Listener_ECommandEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Listener<moho::ECommandEvent>>(
      typeInfo, scfa::BaseSubobjectOffset<CUnitRepairTask, Listener<ECommandEvent>>()
    );
  }

  /**
   * Allocates one repair-task reflection object and returns its typed
   * reflection reference.
   */
  scfa::RRef CUnitRepairTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitRepairTask>();
  }

  /**
   * Placement-constructs one repair-task reflection object in caller-provided
   * storage and returns its typed reflection reference.
   */
  scfa::RRef CUnitRepairTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitRepairTask>(objectStorage);

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitRepairTask>(task);
    return ref;
  }

  /**
   * Deletes one heap-owned repair-task reflection object through the deleting
   * destructor lane.
   */
  void CUnitRepairTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitRepairTask*>(objectStorage);
  }

  /**
   * Runs the non-deleting destructor lane for one repair-task reflection
   * object.
   */
  void CUnitRepairTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitRepairTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitRepairTask();
  }

  /**
   * Constructs the global type-info owner.
   */
  void register_CUnitRepairTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitRepairTaskTypeInfo_348fbb,
  moho::register_CUnitRepairTaskTypeInfo
)
