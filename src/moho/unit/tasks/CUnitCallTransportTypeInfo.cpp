// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCallTransportTypeInfo.h"

#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCallTransport.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitCallTransportTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }
} // namespace

namespace moho
{
  CUnitCallTransportTypeInfo::CUnitCallTransportTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitCallTransport), this);
  }

  CUnitCallTransportTypeInfo::~CUnitCallTransportTypeInfo() = default;

  const char* CUnitCallTransportTypeInfo::GetName() const
  {
    return "CUnitCallTransport";
  }

  void CUnitCallTransportTypeInfo::Init()
  {
    size_ = sizeof(CUnitCallTransport);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCallTransportTypeInfo::NewRef,
      &CUnitCallTransportTypeInfo::CtrRef,
      &CUnitCallTransportTypeInfo::Delete,
      &CUnitCallTransportTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitCallTransportTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitCallTransportTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitCallTransport>();
  }

  scfa::RRef CUnitCallTransportTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitCallTransport>(objectStorage);
    return scfa::RRef{task, scfa::LookupRType(typeid(CUnitCallTransport))};
  }

  void CUnitCallTransportTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitCallTransport*>(objectStorage);
  }

  void CUnitCallTransportTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitCallTransport*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitCallTransport();
  }

  void register_CUnitCallTransportTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitCallTransportTypeInfo_a90248,
  moho::register_CUnitCallTransportTypeInfo
)
