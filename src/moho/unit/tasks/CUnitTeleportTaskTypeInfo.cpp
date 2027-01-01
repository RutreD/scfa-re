// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitTeleportTaskTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitCallTeleport.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitTeleportTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitTeleportTaskRef(
    moho::CUnitTeleportTask* const object
  )
  {
    scfa::RRef ref{};
    ref = scfa::MakeRRef<moho::CUnitTeleportTask>(object);
    return ref;
  }
} // namespace

namespace moho
{
  CUnitTeleportTaskTypeInfo::CUnitTeleportTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::CUnitTeleportTask), this);
  }

  CUnitTeleportTaskTypeInfo::~CUnitTeleportTaskTypeInfo() = default;

  const char* CUnitTeleportTaskTypeInfo::GetName() const
  {
    return "CUnitTeleportTask";
  }

  void CUnitTeleportTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitTeleportTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitTeleportTaskTypeInfo::NewRef,
      &CUnitTeleportTaskTypeInfo::CtrRef,
      &CUnitTeleportTaskTypeInfo::Delete,
      &CUnitTeleportTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitTeleportTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitTeleportTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitTeleportTask>();
  }

  /**
   * Placement-constructs one teleport-task runtime lane in caller storage and
   * returns typed reflection reference.
   */
  scfa::RRef CUnitTeleportTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitTeleportTask>(objectStorage);
    return MakeCUnitTeleportTaskRef(object);
  }

  void CUnitTeleportTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitTeleportTask*>(objectStorage);
  }

  void CUnitTeleportTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitTeleportTask*>(objectStorage);
    if (!object) {
      return;
    }

    std::destroy_at(object);
  }

  void register_CUnitTeleportTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitTeleportTaskTypeInfo_1b405b,
  moho::register_CUnitTeleportTaskTypeInfo
)
