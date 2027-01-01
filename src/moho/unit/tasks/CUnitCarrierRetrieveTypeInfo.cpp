// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCarrierRetrieveTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCarrierRetrieve.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitCarrierRetrieveTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitCarrierRetrieveRef(
    moho::CUnitCarrierRetrieve* const object
  )
  {
    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitCarrierRetrieve>(object);
    return ref;
  }
} // namespace

namespace moho
{
  CUnitCarrierRetrieveTypeInfo::CUnitCarrierRetrieveTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::CUnitCarrierRetrieve), this);
  }

  CUnitCarrierRetrieveTypeInfo::~CUnitCarrierRetrieveTypeInfo() = default;

  const char* CUnitCarrierRetrieveTypeInfo::GetName() const
  {
    return "CUnitCarrierRetrieve";
  }

  void CUnitCarrierRetrieveTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitCarrierRetrieve);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCarrierRetrieveTypeInfo::NewRef,
      &CUnitCarrierRetrieveTypeInfo::CtrRef,
      &CUnitCarrierRetrieveTypeInfo::Delete,
      &CUnitCarrierRetrieveTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitCarrierRetrieveTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitCarrierRetrieveTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitCarrierRetrieve>();
  }

  /**
   * Placement-constructs one carrier-retrieve task runtime lane in caller
   * storage and returns typed reflection reference.
   */
  scfa::RRef CUnitCarrierRetrieveTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitCarrierRetrieve>(objectStorage);
    return MakeCUnitCarrierRetrieveRef(object);
  }

  void CUnitCarrierRetrieveTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitCarrierRetrieve*>(objectStorage);
  }

  void CUnitCarrierRetrieveTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitCarrierRetrieve*>(objectStorage);
    if (!object) {
      return;
    }

    std::destroy_at(object);
  }

  void register_CUnitCarrierRetrieveTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitCarrierRetrieveTypeInfo_a01e2d,
  moho::register_CUnitCarrierRetrieveTypeInfo
)
