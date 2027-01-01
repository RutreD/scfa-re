// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFerryTaskTypeInfo.h"

#include <cstdint>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitFerryTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitFerryTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitFerryTaskRef(
    moho::CUnitFerryTask* const object
  )
  {
    return scfa::RRef{object, scfa::RTypeOf<moho::CUnitFerryTask>()};
  }

  /**
   * Binds lifecycle callback lanes (`new/ctor/delete/destruct`) for one
   * `CUnitFerryTaskTypeInfo` descriptor.
   */
  scfa::RType* BindCUnitFerryTaskTypeLifecycleCallbacks(
    scfa::RType* const typeInfo
  ) noexcept
  {
    typeInfo->newRefFunc_ = &moho::CUnitFerryTaskTypeInfo::NewRef;
    typeInfo->ctorRefFunc_ = &moho::CUnitFerryTaskTypeInfo::CtrRef;
    typeInfo->deleteFunc_ = &moho::CUnitFerryTaskTypeInfo::Delete;
    typeInfo->dtrFunc_ = &moho::CUnitFerryTaskTypeInfo::Destruct;
    return typeInfo;
  }
} // namespace

namespace moho
{
  CUnitFerryTaskTypeInfo::CUnitFerryTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitFerryTask), this);
  }

  CUnitFerryTaskTypeInfo::~CUnitFerryTaskTypeInfo() = default;

  const char* CUnitFerryTaskTypeInfo::GetName() const
  {
    return "CUnitFerryTask";
  }

  void CUnitFerryTaskTypeInfo::Init()
  {
    size_ = sizeof(CUnitFerryTask);
    (void)BindCUnitFerryTaskTypeLifecycleCallbacks(this);
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitFerryTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitFerryTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitFerryTask>();
  }

  scfa::RRef CUnitFerryTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<CUnitFerryTask>(objectStorage);
    return MakeCUnitFerryTaskRef(object);
  }

  void CUnitFerryTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitFerryTask*>(objectStorage);
  }

  void CUnitFerryTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<CUnitFerryTask*>(objectStorage);
    if (!object) {
      return;
    }

    object->~CUnitFerryTask();
  }

  void register_CUnitFerryTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitFerryTaskTypeInfo_71ac00,
  moho::register_CUnitFerryTaskTypeInfo
)
