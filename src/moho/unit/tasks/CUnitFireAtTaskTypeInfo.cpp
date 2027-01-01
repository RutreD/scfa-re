// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFireAtTaskTypeInfo.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitFireAtTask.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitFireAtTaskTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitFireAtTaskRef(
    moho::CUnitFireAtTask* const object
  )
  {
    return scfa::RRef{object, scfa::RTypeOf<moho::CUnitFireAtTask>()};
  }
} // namespace

namespace moho
{
  CUnitFireAtTaskTypeInfo::CUnitFireAtTaskTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::CUnitFireAtTask), this);
  }

  CUnitFireAtTaskTypeInfo::~CUnitFireAtTaskTypeInfo() = default;

  const char* CUnitFireAtTaskTypeInfo::GetName() const
  {
    return "CUnitFireAtTask";
  }

  void CUnitFireAtTaskTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitFireAtTask);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitFireAtTaskTypeInfo::NewRef,
      &CUnitFireAtTaskTypeInfo::CtrRef,
      &CUnitFireAtTaskTypeInfo::Delete,
      &CUnitFireAtTaskTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    Finish();
  }

  void __stdcall CUnitFireAtTaskTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitFireAtTaskTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitFireAtTask>();
  }

  /**
   * Placement-constructs one fire-at-task runtime lane in caller storage and
   * returns typed reflection reference.
   */
  scfa::RRef CUnitFireAtTaskTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitFireAtTask>(objectStorage);
    return MakeCUnitFireAtTaskRef(object);
  }

  void CUnitFireAtTaskTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitFireAtTask*>(objectStorage);
  }

  void CUnitFireAtTaskTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitFireAtTask*>(objectStorage);
    if (!object) {
      return;
    }

    std::destroy_at(object);
  }

  void register_CUnitFireAtTaskTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitFireAtTaskTypeInfo_3917a7,
  moho::register_CUnitFireAtTaskTypeInfo
)
