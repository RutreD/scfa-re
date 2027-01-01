// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCarrierLaunchTypeInfo.h"

#include <typeinfo>

#include "moho/unit/tasks/CUnitCarrierLaunch.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  /**
   * Deletes one heap-owned `CUnitCarrierLaunch` instance.
   */
  void DeleteCUnitCarrierLaunchOwned(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitCarrierLaunch*>(objectStorage);
  }

  /**
   * Executes one in-place `CUnitCarrierLaunch` destructor lane.
   */
  void DestroyCUnitCarrierLaunchInPlace(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<moho::CUnitCarrierLaunch>(objectStorage);
  }
} // namespace

namespace moho
{
  /**
   * Registers `CCommandTask` as this type's reflected base at offset 0.
   */
  void CUnitCarrierLaunchTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::LookupRType(typeid(CCommandTask));
    }
    scfa::AddBaseIfPresent(typeInfo, sType, 0);
  }

  /**
   * Constructs/preregisters the startup `CUnitCarrierLaunchTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CUnitCarrierLaunchTypeInfo()
  {
    static CUnitCarrierLaunchTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CUnitCarrierLaunch), &sInstance);
    return &sInstance;
  }

  const char* CUnitCarrierLaunchTypeInfo::GetName() const
  {
    return "CUnitCarrierLaunch";
  }

  void CUnitCarrierLaunchTypeInfo::Init()
  {
    size_ = sizeof(CUnitCarrierLaunch);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitCarrierLaunchTypeInfo::NewRef,
      &CUnitCarrierLaunchTypeInfo::CtrRef,
      &DeleteCUnitCarrierLaunchOwned,
      &DestroyCUnitCarrierLaunchInPlace
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  /**
   * Allocates one `CUnitCarrierLaunch` and returns a typed reflection ref.
   */
  scfa::RRef CUnitCarrierLaunchTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitCarrierLaunch>();
  }

  /**
   * Placement-constructs one `CUnitCarrierLaunch` in caller storage and
   * returns a typed reflection ref.
   */
  scfa::RRef CUnitCarrierLaunchTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CUnitCarrierLaunch>(objectStorage);

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitCarrierLaunch>(task);
    return ref;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitCarrierLaunchTypeInfo_413aa3,
  moho::preregister_CUnitCarrierLaunchTypeInfo
)
