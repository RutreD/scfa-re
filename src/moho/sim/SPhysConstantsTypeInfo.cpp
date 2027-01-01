// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SPhysConstantsTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/SPhysConstants.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  using TypeInfo = moho::SPhysConstantsTypeInfo;

  [[nodiscard]] TypeInfo& GetSPhysConstantsTypeInfo() noexcept
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeSPhysConstantsRef(
    moho::SPhysConstants* const object
  )
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = scfa::RTypeOf<moho::SPhysConstants>();
    return ref;
  }

} // namespace

namespace moho
{
  /**
   * Initializes gravity constants to `(0.0f, -4.9f, 0.0f)`.
   */
  SPhysConstants::SPhysConstants() noexcept
    : mGravity(0.0f, -4.9f, 0.0f)
  {}

  SPhysConstantsTypeInfo::SPhysConstantsTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SPhysConstants), this);
  }

  /**
   * Clears reflected base/field vector lanes for one `SPhysConstantsTypeInfo`
   * instance while preserving outer storage ownership.
   */
  void DestroySPhysConstantsTypeInfoBody(
    SPhysConstantsTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  SPhysConstantsTypeInfo::~SPhysConstantsTypeInfo()
  {
    DestroySPhysConstantsTypeInfoBody(this);
  }

  const char* SPhysConstantsTypeInfo::GetName() const
  {
    return "SPhysConstants";
  }

  void SPhysConstantsTypeInfo::Init()
  {
    size_ = sizeof(SPhysConstants);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &SPhysConstantsTypeInfo::NewRef,
      &SPhysConstantsTypeInfo::CtrRef,
      &SPhysConstantsTypeInfo::Delete,
      &SPhysConstantsTypeInfo::Destruct
    );
    scfa::RType::Init();
    Finish();
  }

  scfa::RRef SPhysConstantsTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<SPhysConstants>();
  }

  scfa::RRef SPhysConstantsTypeInfo::CtrRef(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<SPhysConstants*>(objectPtr);
    if (object) {
      ::new (object) SPhysConstants();
    }

    return MakeSPhysConstantsRef(object);
  }

  void SPhysConstantsTypeInfo::Delete(
    void* const objectPtr
  )
  {
    ::operator delete(objectPtr);
  }

  void SPhysConstantsTypeInfo::Destruct(
    void*
  )
  {}

  void register_SPhysConstantsTypeInfo()
  {
    (void)GetSPhysConstantsTypeInfo();
  }
} // namespace moho

namespace
{
  struct SPhysConstantsTypeInfoBootstrap
  {
    SPhysConstantsTypeInfoBootstrap()
    {
      moho::register_SPhysConstantsTypeInfo();
    }
  };

  [[maybe_unused]] SPhysConstantsTypeInfoBootstrap gSPhysConstantsTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SPhysConstantsTypeInfo_4a719c,
  moho::register_SPhysConstantsTypeInfo
)
