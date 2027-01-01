// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/reflection/Reflection.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitUnloadUnitsTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/unit/tasks/CUnitUnloadUnits.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{

  /**
   * Deletes one heap-owned `CUnitUnloadUnits` instance.
   */
  void DeleteCUnitUnloadUnitsOwned(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitUnloadUnits*>(objectStorage);
  }

  /**
   * Executes one in-place `CUnitUnloadUnits` destructor lane.
   */
  void DestroyCUnitUnloadUnitsInPlace(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<moho::CUnitUnloadUnits>(objectStorage);
  }
} // namespace

namespace moho
{
  /**
   * Registers `CCommandTask` as this type's reflected base at offset 0.
   */
  void CUnitUnloadUnitsTypeInfo::AddBase_CCommandTask(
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
   * Constructs/preregisters the startup `CUnitUnloadUnitsTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CUnitUnloadUnitsTypeInfo()
  {
    static CUnitUnloadUnitsTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CUnitUnloadUnits), &sInstance);
    return &sInstance;
  }

  const char* CUnitUnloadUnitsTypeInfo::GetName() const
  {
    return "CUnitUnloadUnits";
  }

  void CUnitUnloadUnitsTypeInfo::Init()
  {
    size_ = sizeof(CUnitUnloadUnits);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitUnloadUnitsTypeInfo::NewRef,
      &CUnitUnloadUnitsTypeInfo::CtrRef,
      &DeleteCUnitUnloadUnitsOwned,
      &DestroyCUnitUnloadUnitsInPlace
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  /**
   * Allocates one `CUnitUnloadUnits` and returns a typed reflection ref.
   */
  scfa::RRef CUnitUnloadUnitsTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CUnitUnloadUnits>();
  }

  /**
   * Constructs one `CUnitUnloadUnits` in caller-provided storage and returns a
   * typed reflection ref.
   */
  scfa::RRef CUnitUnloadUnitsTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    CUnitUnloadUnits* task = nullptr;
    if (objectStorage != nullptr) {
      task = new (objectStorage) CUnitUnloadUnits();
    }

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitUnloadUnits>(task);
    return ref;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CUnitUnloadUnitsTypeInfo_b5308d,
  moho::preregister_CUnitUnloadUnitsTypeInfo
)
