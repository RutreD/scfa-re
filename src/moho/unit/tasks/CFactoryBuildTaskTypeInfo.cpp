// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CFactoryBuildTaskTypeInfo.h"

#include <typeinfo>

#include "moho/unit/tasks/CFactoryBuildTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  /**
   * Deletes one heap-owned `CFactoryBuildTask` instance.
   */
  void DeleteCFactoryBuildTaskOwned(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CFactoryBuildTask*>(objectStorage);
  }

  /**
   * Executes one in-place `CFactoryBuildTask` destructor lane.
   */
  void DestroyCFactoryBuildTaskInPlace(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<moho::CFactoryBuildTask>(objectStorage);
  }

  /**
   * Registers `CCommandTask` as the zero-offset reflected base, looking its type up once into
   * `CCommandTask::sType`. `Init` is its only caller.
   */
  void AddBaseCCommandTask(
    scfa::RType* const typeInfo
  )
  {
    if (moho::CCommandTask::sType == nullptr) {
      moho::CCommandTask::sType = scfa::LookupRType(typeid(moho::CCommandTask));
    }

    scfa::RType* const baseType = moho::CCommandTask::sType;
    typeInfo->AddBase(scfa::RField{baseType->GetName(), baseType, 0, 0, nullptr});
  }
} // namespace

namespace moho
{
  /**
   * Constructs/preregisters the startup `CFactoryBuildTaskTypeInfo`
   * reflection lane.
   */
  scfa::RType* preregister_CFactoryBuildTaskTypeInfo()
  {
    static CFactoryBuildTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CFactoryBuildTask), &sInstance);
    return &sInstance;
  }

  const char* CFactoryBuildTaskTypeInfo::GetName() const
  {
    return "CFactoryBuildTask";
  }

  /**
   * Size and lifecycle callbacks, base init, the `CCommandTask` base, then `Finish`. Without the base, saving a
   * factory's build task failed `isDer` (it is written through `CTask*`).
   */
  void CFactoryBuildTaskTypeInfo::Init()
  {
    size_ = sizeof(CFactoryBuildTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CFactoryBuildTaskTypeInfo::NewRef,
      &CFactoryBuildTaskTypeInfo::CtrRef,
      &DeleteCFactoryBuildTaskOwned,
      &DestroyCFactoryBuildTaskInPlace
    );
    scfa::RType::Init();
    AddBaseCCommandTask(this);
    Finish();
  }

  /**
   * Allocates one `CFactoryBuildTask` and returns a typed reflection ref.
   */
  scfa::RRef CFactoryBuildTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CFactoryBuildTask>();
  }

  /**
   * Placement-constructs one `CFactoryBuildTask` in caller storage and
   * returns a typed reflection ref.
   */
  scfa::RRef CFactoryBuildTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const task = scfa::ConstructInStorage<CFactoryBuildTask>(objectStorage);

    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CFactoryBuildTask>(task);
    return ref;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CFactoryBuildTaskTypeInfo_c07ac7,
  moho::preregister_CFactoryBuildTaskTypeInfo
)
