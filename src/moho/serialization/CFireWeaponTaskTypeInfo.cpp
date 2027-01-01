// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/serialization/CFireWeaponTaskTypeInfo.h"

#include <cstdlib>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/task/CTask.h"
#include "moho/unit/tasks/CFireWeaponTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CFireWeaponTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }
} // namespace

namespace moho
{
  CFireWeaponTaskTypeInfo::CFireWeaponTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CFireWeaponTask), this);
  }

  CFireWeaponTaskTypeInfo::~CFireWeaponTaskTypeInfo() = default;

  const char* CFireWeaponTaskTypeInfo::GetName() const
  {
    return "CFireWeaponTask";
  }

  void CFireWeaponTaskTypeInfo::Init()
  {
    size_ = sizeof(CFireWeaponTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CFireWeaponTaskTypeInfo::NewRef,
      &CFireWeaponTaskTypeInfo::CtrRef,
      &CFireWeaponTaskTypeInfo::Delete,
      &CFireWeaponTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CTask(this);
    Finish();
  }

  void __stdcall CFireWeaponTaskTypeInfo::AddBase_CTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* taskType = CTask::sType;
    if (!taskType) {
      taskType = scfa::LookupRType(typeid(CTask));
      CTask::sType = taskType;
    }

    SCFA_ASSERT(taskType != nullptr);
    scfa::AddReflectedBaseType(typeInfo, taskType);
  }

  scfa::RRef CFireWeaponTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CFireWeaponTask>();
  }

  scfa::RRef CFireWeaponTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CFireWeaponTask>(objectStorage);
    return scfa::RRef{task, scfa::LookupRType(typeid(CFireWeaponTask))};
  }

  void CFireWeaponTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CFireWeaponTask*>(objectStorage);
  }

  void CFireWeaponTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CFireWeaponTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CFireWeaponTask();
  }

  void register_CFireWeaponTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CFireWeaponTaskTypeInfo_cd5fe2,
  moho::register_CFireWeaponTaskTypeInfo
)
