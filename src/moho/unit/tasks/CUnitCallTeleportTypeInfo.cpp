// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCallTeleportTypeInfo.h"

#include <new>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCallTeleport.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitCallTeleportTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  void InitializeTeleportState(
    moho::CUnitCallTeleport* const task
  )
  {
    task->mTargetTransportUnit.ClearLinkState();
    task->mCompletedSuccessfully = false;
    task->mIsOccupying = false;
  }
} // namespace

namespace moho
{
  CUnitCallTeleportTypeInfo::CUnitCallTeleportTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CUnitCallTeleport), this);
  }

  CUnitCallTeleportTypeInfo::~CUnitCallTeleportTypeInfo() = default;

  const char* CUnitCallTeleportTypeInfo::GetName() const
  {
    return "CUnitCallTeleport";
  }

  void CUnitCallTeleportTypeInfo::Init()
  {
    size_ = sizeof(CUnitCallTeleport);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCallTeleportTypeInfo::NewRef,
      &CUnitCallTeleportTypeInfo::CtrRef,
      &CUnitCallTeleportTypeInfo::Delete,
      &CUnitCallTeleportTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitCallTeleportTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitCallTeleportTypeInfo::NewRef()
  {
    auto* const task = new CUnitCallTeleport();
    InitializeTeleportState(task);
    return scfa::RRef{task, scfa::LookupRType(typeid(CUnitCallTeleport))};
  }

  scfa::RRef CUnitCallTeleportTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitCallTeleport*>(objectStorage);
    if (task) {
      new (task) CUnitCallTeleport();
      InitializeTeleportState(task);
    }
    return scfa::RRef{task, scfa::LookupRType(typeid(CUnitCallTeleport))};
  }

  void CUnitCallTeleportTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CUnitCallTeleport*>(objectStorage);
  }

  void CUnitCallTeleportTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const task = static_cast<CUnitCallTeleport*>(objectStorage);
    if (!task) {
      return;
    }

    task->~CUnitCallTeleport();
  }

  void register_CUnitCallTeleportTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitCallTeleportTypeInfo_9cf7f9,
  moho::register_CUnitCallTeleportTypeInfo
)
