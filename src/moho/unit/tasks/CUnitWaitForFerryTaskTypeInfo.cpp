// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitWaitForFerryTaskTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitWaitForFerryTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitWaitForFerryTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitWaitForFerryTaskRef(
    moho::CUnitWaitForFerryTask* const object
  )
  {
    return scfa::RRef{object, scfa::RTypeOf<moho::CUnitWaitForFerryTask>()};
  }
} // namespace

namespace moho
{
  CUnitWaitForFerryTaskTypeInfo::CUnitWaitForFerryTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::CUnitWaitForFerryTask), this);
  }

  CUnitWaitForFerryTaskTypeInfo::~CUnitWaitForFerryTaskTypeInfo() = default;

  const char* CUnitWaitForFerryTaskTypeInfo::GetName() const
  {
    return "CUnitWaitForFerryTask";
  }

  void CUnitWaitForFerryTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitWaitForFerryTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitWaitForFerryTaskTypeInfo::NewRef,
      &CUnitWaitForFerryTaskTypeInfo::CtrRef,
      &CUnitWaitForFerryTaskTypeInfo::Delete,
      &CUnitWaitForFerryTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitWaitForFerryTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitWaitForFerryTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitWaitForFerryTask>();
  }

  /**
   * Placement-constructs one wait-for-ferry task runtime lane in caller
   * storage and returns typed reflection reference.
   */
  scfa::RRef CUnitWaitForFerryTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitWaitForFerryTask>(objectStorage);
    return MakeCUnitWaitForFerryTaskRef(object);
  }

  void CUnitWaitForFerryTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitWaitForFerryTask*>(objectStorage);
  }

  void CUnitWaitForFerryTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitWaitForFerryTask*>(objectStorage);
    if (!object) {
      return;
    }

    std::destroy_at(object);
  }

  void register_CUnitWaitForFerryTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitWaitForFerryTaskTypeInfo_a0b296,
  moho::register_CUnitWaitForFerryTaskTypeInfo
)
