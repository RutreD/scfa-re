// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitRefuelTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitRefuel.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitRefuelTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitRefuelRef(
    moho::CUnitRefuel* const object
  )
  {
    return scfa::RRef{object, scfa::RTypeOf<moho::CUnitRefuel>()};
  }
} // namespace

namespace moho
{
  CUnitRefuelTypeInfo::CUnitRefuelTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitRefuel), this);
  }

  CUnitRefuelTypeInfo::~CUnitRefuelTypeInfo() = default;

  const char* CUnitRefuelTypeInfo::GetName() const
  {
    return "CUnitRefuel";
  }

  void CUnitRefuelTypeInfo::Init()
  {
    size_ = sizeof(CUnitRefuel);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitRefuelTypeInfo::NewRef,
      &CUnitRefuelTypeInfo::CtrRef,
      &CUnitRefuelTypeInfo::Delete,
      &CUnitRefuelTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitRefuelTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitRefuelTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitRefuel>();
  }

  scfa::RRef CUnitRefuelTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<CUnitRefuel>(objectStorage);

    return MakeCUnitRefuelRef(object);
  }

  void CUnitRefuelTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitRefuel*>(objectStorage);
  }

  void CUnitRefuelTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<CUnitRefuel*>(objectStorage);
    if (!object) {
      return;
    }

    object->~CUnitRefuel();
  }

  void register_CUnitRefuelTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitRefuelTypeInfo_cb70ca,
  moho::register_CUnitRefuelTypeInfo
)
