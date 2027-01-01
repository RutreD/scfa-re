// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CDecalHandleTypeInfo.h"

#include "scfa/core/reflection/StaticInitPhase.h"

#include "moho/render/CDecalHandle.h"
#include "moho/script/CScriptObject.h"
#include "scfa/core/reflection/NewObjectRef.h"

namespace
{
  [[nodiscard]] moho::CDecalHandleTypeInfo& AcquireCDecalHandleTypeInfo()
  {
    static moho::CDecalHandleTypeInfo sInstance;
    return sInstance;
  }

  scfa::RRef NewRef_CDecalHandle()
  {
    return scfa::NewObjectRef<moho::CDecalHandle>();
  }

  scfa::RRef CtrRef_CDecalHandle(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<moho::CDecalHandle>(objectStorage);

    scfa::RRef out{};
    out.mObj = object;
    out.mType = moho::CDecalHandle::StaticGetClass();
    return out;
  }

  void Delete_CDecalHandle(
    void* const objectStorage
  )
  {
    delete static_cast<moho::CDecalHandle*>(objectStorage);
  }

  void Dtr_CDecalHandle(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<moho::CDecalHandle>(objectStorage);
  }

  /**
   * Binds `CDecalHandle` new/construct/delete/destruct callback lanes into
   * the reflected type callback slots.
   */
  moho::CDecalHandleTypeInfo* BindDecalHandleTypeCallbackSlots(
    moho::CDecalHandleTypeInfo* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &NewRef_CDecalHandle;
    typeInfo->ctorRefFunc_ = &CtrRef_CDecalHandle;
    typeInfo->deleteFunc_ = &Delete_CDecalHandle;
    typeInfo->dtrFunc_ = &Dtr_CDecalHandle;
    return typeInfo;
  }
} // namespace

namespace moho
{
  CDecalHandleTypeInfo::CDecalHandleTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CDecalHandle), this);
  }

  CDecalHandleTypeInfo::~CDecalHandleTypeInfo() = default;

  /**
   * Constructs the process-wide `CDecalHandleTypeInfo` singleton, whose constructor pre-registers
   * `typeid(CDecalHandle)`.
   */
  void register_CDecalHandleTypeInfo()
  {
    (void)AcquireCDecalHandleTypeInfo();
  }

  const char* CDecalHandleTypeInfo::GetName() const
  {
    return "CDecalHandle";
  }

  void CDecalHandleTypeInfo::Init()
  {
    size_ = sizeof(CDecalHandle);
    (void)BindDecalHandleTypeCallbackSlots(this);
    AddBase_CScriptObject(this);
    scfa::RType::Init();
    Finish();
  }

  void CDecalHandleTypeInfo::AddBase_CScriptObject(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseType(typeInfo, CScriptObject::StaticGetClass());
  }
} // namespace moho

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CDecalHandleTypeInfo,
  moho::register_CDecalHandleTypeInfo
)
