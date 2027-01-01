// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitPodAssistTypeInfo.h"

#include <cstddef>
#include <memory>
#include <typeinfo>

#include "moho/task/CCommandTask.h"
#include "moho/unit/tasks/CUnitPodAssist.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::CUnitPodAssistTypeInfo;

  [[nodiscard]] TypeInfo& AcquireTypeInfo()
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCUnitPodAssistRef(
    moho::CUnitPodAssist* const object
  )
  {
    return scfa::RRef{object, scfa::RTypeOf<moho::CUnitPodAssist>()};
  }
} // namespace

namespace moho
{
  CUnitPodAssistTypeInfo::CUnitPodAssistTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(moho::CUnitPodAssist), this);
  }

  CUnitPodAssistTypeInfo::~CUnitPodAssistTypeInfo() = default;

  const char* CUnitPodAssistTypeInfo::GetName() const
  {
    return "CUnitPodAssist";
  }

  void CUnitPodAssistTypeInfo::Init()
  {
    size_ = sizeof(moho::CUnitPodAssist);
    scfa::RType::Init();
    AddBase_CCommandTask(this);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CUnitPodAssistTypeInfo::NewRef,
      &CUnitPodAssistTypeInfo::CtrRef,
      &CUnitPodAssistTypeInfo::Delete,
      &CUnitPodAssistTypeInfo::Destruct
    );
    Finish();
  }

  void __stdcall CUnitPodAssistTypeInfo::AddBase_CCommandTask(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CCommandTask>(typeInfo);
  }

  scfa::RRef CUnitPodAssistTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<moho::CUnitPodAssist>();
  }

  scfa::RRef CUnitPodAssistTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CUnitPodAssist>(objectStorage);

    return MakeCUnitPodAssistRef(object);
  }

  void CUnitPodAssistTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CUnitPodAssist*>(objectStorage);
  }

  void CUnitPodAssistTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CUnitPodAssist*>(objectStorage);
    if (!object) {
      return;
    }

    std::destroy_at(object);
  }

  void register_CUnitPodAssistTypeInfo()
  {
    (void)AcquireTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CUnitPodAssistTypeInfo_77e443,
  moho::register_CUnitPodAssistTypeInfo
)
