// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/CEfxTrailEmitterTypeInfo.h"

#include <cstdlib>
#include <typeinfo>

#include "moho/effects/rendering/CEfxTrailEmitter.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "scfa/core/reflection/NewObjectRef.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  bool gCEfxTrailEmitterTypeInfoRegistered = false;

  [[nodiscard]] moho::CEfxTrailEmitterTypeInfo* AcquireCEfxTrailEmitterTypeInfo()
  {
    static moho::CEfxTrailEmitterTypeInfo sInstance;
    return &sInstance;
  }

  struct CEfxTrailEmitterTypeInfoBootstrap
  {
    CEfxTrailEmitterTypeInfoBootstrap()
    {
      (void)moho::register_CEfxTrailEmitterTypeInfo();
    }
  };

  [[maybe_unused]] CEfxTrailEmitterTypeInfoBootstrap gCEfxTrailEmitterTypeInfoBootstrap;
} // namespace

namespace moho
{
  CEfxTrailEmitterTypeInfo::~CEfxTrailEmitterTypeInfo() = default;

  const char* CEfxTrailEmitterTypeInfo::GetName() const
  {
    return "CEfxTrailEmitter";
  }

  void CEfxTrailEmitterTypeInfo::Init()
  {
    size_ = sizeof(CEfxTrailEmitter);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CEfxTrailEmitterTypeInfo::NewRef,
      &CEfxTrailEmitterTypeInfo::CtrRef,
      &CEfxTrailEmitterTypeInfo::Delete,
      &CEfxTrailEmitterTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CEffectImpl(this);
    Finish();
  }

  scfa::RRef CEfxTrailEmitterTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CEfxTrailEmitter>();
  }

  scfa::RRef CEfxTrailEmitterTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<CEfxTrailEmitter>(objectStorage);
    scfa::RRef out{};
    scfa::RRef_CEfxTrailEmitter(&out, object);
    return out;
  }

  void CEfxTrailEmitterTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CEfxTrailEmitter*>(objectStorage);
  }

  void CEfxTrailEmitterTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<CEfxTrailEmitter>(objectStorage);
  }

  void CEfxTrailEmitterTypeInfo::AddBase_CEffectImpl(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = CEffectImpl::StaticGetClass();

    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  /**
   * Constructs/preregisters startup RTTI metadata for `moho::CEfxTrailEmitter`.
   */
  scfa::RType* register_CEfxTrailEmitterTypeInfo_00()
  {
    CEfxTrailEmitterTypeInfo* const typeInfo = AcquireCEfxTrailEmitterTypeInfo();
    scfa::PreRegisterRType(typeid(CEfxTrailEmitter), typeInfo);
    return typeInfo;
  }

  /**
   * Registers `CEfxTrailEmitter` RTTI bootstrap and installs process-exit
   * cleanup.
   */
  void register_CEfxTrailEmitterTypeInfo()
  {
    if (gCEfxTrailEmitterTypeInfoRegistered) {
      return;
    }

    (void)register_CEfxTrailEmitterTypeInfo_00();
    gCEfxTrailEmitterTypeInfoRegistered = true;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CEfxTrailEmitterTypeInfo_00_a17c2d,
  moho::register_CEfxTrailEmitterTypeInfo_00
)
