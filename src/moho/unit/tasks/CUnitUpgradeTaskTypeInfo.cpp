// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitUpgradeTaskTypeInfo.h"

#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitUpgradeTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitUpgradeTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitUpgradeTaskRef(
    moho::CUnitUpgradeTask* const task
  )
  {
    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitUpgradeTask>(task);
    return ref;
  }
} // namespace

namespace moho
{
  CUnitUpgradeTaskTypeInfo::CUnitUpgradeTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitUpgradeTask), this);
  }

  CUnitUpgradeTaskTypeInfo::~CUnitUpgradeTaskTypeInfo() = default;

  const char* CUnitUpgradeTaskTypeInfo::GetName() const
  {
    return "CUnitUpgradeTask";
  }

  void CUnitUpgradeTaskTypeInfo::Init()
  {
    size_ = sizeof(CUnitUpgradeTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitUpgradeTaskTypeInfo::NewRef,
      &CUnitUpgradeTaskTypeInfo::CtrRef,
      &CUnitUpgradeTaskTypeInfo::Delete,
      &CUnitUpgradeTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitUpgradeTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitUpgradeTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitUpgradeTask>();
  }

  scfa::RRef CUnitUpgradeTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitUpgradeTask>(objectStorage);
    return MakeCUnitUpgradeTaskRef(task);
  }

  void CUnitUpgradeTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitUpgradeTask*>(objectStorage);
  }

  void CUnitUpgradeTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitUpgradeTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitUpgradeTask();
  }

  void register_CUnitUpgradeTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitUpgradeTaskTypeInfo_cbc000,
  moho::register_CUnitUpgradeTaskTypeInfo
)
