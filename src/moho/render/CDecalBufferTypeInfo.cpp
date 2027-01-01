// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/CDecalBufferTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/render/CDecalBuffer.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  scfa::RRef NewRef_CDecalBuffer()
  {
    return scfa::NewObjectRef<moho::CDecalBuffer>(nullptr);
  }

  scfa::RRef CtrRef_CDecalBuffer(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CDecalBuffer*>(objectStorage);
    if (object != nullptr) {
      new (object) moho::CDecalBuffer(nullptr);
    }

    scfa::RRef out{};
    out.mObj = object;
    out.mType = moho::CDecalBuffer::StaticGetClass();
    return out;
  }

  void Delete_CDecalBuffer(
    void* const objectStorage
  )
  {
    auto* const object = static_cast<moho::CDecalBuffer*>(objectStorage);
    if (object != nullptr) {
      object->~CDecalBuffer();
      ::operator delete(object);
    }
  }

  void Dtr_CDecalBuffer(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<moho::CDecalBuffer>(objectStorage);
  }

  /**
   * Binds `CDecalBuffer` new/construct/delete/destruct callback lanes into
   * the reflected type callback slots.
   */
  moho::CDecalBufferTypeInfo* BindDecalBufferTypeCallbackSlotsPrimary(
    moho::CDecalBufferTypeInfo* const typeInfo
  )
  {
    typeInfo->newRefFunc_ = &NewRef_CDecalBuffer;
    typeInfo->ctorRefFunc_ = &CtrRef_CDecalBuffer;
    typeInfo->deleteFunc_ = &Delete_CDecalBuffer;
    typeInfo->dtrFunc_ = &Dtr_CDecalBuffer;
    return typeInfo;
  }

} // namespace

namespace moho
{
  CDecalBufferTypeInfo::~CDecalBufferTypeInfo() = default;

  const char* CDecalBufferTypeInfo::GetName() const
  {
    return "CDecalBuffer";
  }

  void CDecalBufferTypeInfo::Init()
  {
    size_ = sizeof(CDecalBuffer);
    scfa::RType::Init();
    (void)BindDecalBufferTypeCallbackSlotsPrimary(this);
    Finish();
  }

  /**
   * Constructs/preregisters RTTI metadata for `moho::CDecalBuffer`.
   */
  [[nodiscard]] scfa::RType* preregister_CDecalBufferTypeInfo()
  {
    static CDecalBufferTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(CDecalBuffer), &typeInfo);
    return &typeInfo;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CDecalBufferTypeInfo_5f3209,
  moho::preregister_CDecalBufferTypeInfo
)
