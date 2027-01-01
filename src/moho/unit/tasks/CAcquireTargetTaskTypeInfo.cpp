// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CAcquireTargetTaskTypeInfo.h"
#include "moho/core/PartSlab.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/unit/tasks/CAcquireTargetTask.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CAcquireTargetTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  /**
   * Runs the in-place default construction path for one
   * `CAcquireTargetTask` instance used by type-info `NewRef`/`CtrRef`.
   */
  [[nodiscard]] moho::CAcquireTargetTask* ConstructAcquireTargetTaskInPlace(
    void* const objectStorage
  )
  {
    if (objectStorage == nullptr) {
      return nullptr;
    }

    return ::new (objectStorage) moho::CAcquireTargetTask(nullptr, nullptr);
  }

  /**
   * Assigns all lifecycle callback slots (`NewRef`, `CtrRef`, `Delete`,
   * `Destruct`) on one `CAcquireTargetTaskTypeInfo` descriptor.
   */
  [[nodiscard]] moho::CAcquireTargetTaskTypeInfo* AssignAcquireTargetTaskLifecycleCallbacks(
    moho::CAcquireTargetTaskTypeInfo* const typeInfo
  ) noexcept
  {
    typeInfo->newRefFunc_ = &moho::CAcquireTargetTaskTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &moho::CAcquireTargetTaskTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &moho::CAcquireTargetTaskTypeInfo::Delete;
    typeInfo->dtrFunc_ = &moho::CAcquireTargetTaskTypeInfo::Destruct;
    return typeInfo;
  }
} // namespace

namespace moho
{
  CAcquireTargetTaskTypeInfo::CAcquireTargetTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CAcquireTargetTask), this);
  }

  CAcquireTargetTaskTypeInfo::~CAcquireTargetTaskTypeInfo() = default;

  const char* CAcquireTargetTaskTypeInfo::GetName() const
  {
    return "CAcquireTargetTask";
  }

  void CAcquireTargetTaskTypeInfo::Init()
  {
    size_ = sizeof(CAcquireTargetTask);
    (void)AssignAcquireTargetTaskLifecycleCallbacks(this);
    scfa::RType::Init();
    AddBase_CTask(this);
    AddBase_ManyToOneListener_EProjectileImpactEvent(this);
    AddBase_ManyToOneListener_ECollisionBeamEvent(this);
    Finish();
  }

  void CAcquireTargetTaskTypeInfo::AddBase_CTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* baseType = CTask::sType;
    if (!baseType) {
      baseType = scfa::LookupRType(typeid(CTask));
      CTask::sType = baseType;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  void CAcquireTargetTaskTypeInfo::AddBase_ManyToOneListener_EProjectileImpactEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* baseType = ManyToOneListener_EProjectileImpactEvent::sType;
    if (!baseType) {
      baseType = scfa::LookupRType(typeid(ManyToOneListener_EProjectileImpactEvent));
      ManyToOneListener_EProjectileImpactEvent::sType = baseType;
    }

    scfa::AddReflectedBaseType(
      typeInfo, baseType, scfa::BaseSubobjectOffset<CAcquireTargetTask, ManyToOneListener_EProjectileImpactEvent>()
    );
  }

  void CAcquireTargetTaskTypeInfo::AddBase_ManyToOneListener_ECollisionBeamEvent(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* baseType = ManyToOneListener_ECollisionBeamEvent::sType;
    if (!baseType) {
      baseType = scfa::LookupRType(typeid(ManyToOneListener_ECollisionBeamEvent));
      ManyToOneListener_ECollisionBeamEvent::sType = baseType;
    }

    scfa::AddReflectedBaseType(
      typeInfo, baseType, scfa::BaseSubobjectOffset<CAcquireTargetTask, ManyToOneListener_ECollisionBeamEvent>()
    );
  }

  scfa::RRef CAcquireTargetTaskTypeInfo::NewRef()
  {
    void* const storage = SCFA_PART_SLAB_RAW_NEW(CAcquireTargetTask);
    auto* const task = ConstructAcquireTargetTaskInPlace(storage);
    return scfa::RRef{task, scfa::LookupRType(typeid(CAcquireTargetTask))};
  }

  scfa::RRef CAcquireTargetTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = ConstructAcquireTargetTaskInPlace(objectStorage);
    return scfa::RRef{task, scfa::LookupRType(typeid(CAcquireTargetTask))};
  }

  void CAcquireTargetTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CAcquireTargetTask*>(objectStorage);
  }

  void CAcquireTargetTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CAcquireTargetTask*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CAcquireTargetTask();
  }

  void register_CAcquireTargetTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAcquireTargetTaskTypeInfo_304df2,
  moho::register_CAcquireTargetTaskTypeInfo
)
