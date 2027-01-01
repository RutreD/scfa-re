// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCallLandTransportTypeInfo.h"

#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCallLandTransport.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitCallLandTransportTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }
} // namespace

namespace moho
{
  CUnitCallLandTransportTypeInfo::CUnitCallLandTransportTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitCallLandTransport), this);
  }

  CUnitCallLandTransportTypeInfo::~CUnitCallLandTransportTypeInfo() = default;

  const char* CUnitCallLandTransportTypeInfo::GetName() const
  {
    return "CUnitCallLandTransport";
  }

  void CUnitCallLandTransportTypeInfo::Init()
  {
    size_ = sizeof(CUnitCallLandTransport);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCallLandTransportTypeInfo::NewRef,
      &CUnitCallLandTransportTypeInfo::CtrRef,
      &CUnitCallLandTransportTypeInfo::Delete,
      &CUnitCallLandTransportTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitCallLandTransportTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitCallLandTransportTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitCallLandTransport>();
  }

  scfa::RRef CUnitCallLandTransportTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitCallLandTransport>(objectStorage);
    return scfa::RRef{task, scfa::LookupRType(typeid(CUnitCallLandTransport))};
  }

  void CUnitCallLandTransportTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitCallLandTransport*>(objectStorage);
  }

  void CUnitCallLandTransportTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitCallLandTransport*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitCallLandTransport();
  }

  void register_CUnitCallLandTransportTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitCallLandTransportTypeInfo_1db318,
  moho::register_CUnitCallLandTransportTypeInfo
)
