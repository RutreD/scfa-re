// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/CEfxBeamTypeInfo.h"

#include <cstdlib>
#include <typeinfo>

#include "moho/effects/rendering/CEfxBeam.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  bool gCEfxBeamTypeInfoRegistered = false;

  [[nodiscard]] moho::CEfxBeamTypeInfo* AcquireCEfxBeamTypeInfo()
  {
    static moho::CEfxBeamTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCEfxBeamRef(
    moho::CEfxBeam* const object
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = moho::CEfxBeam::StaticGetClass();
    return out;
  }

  struct CEfxBeamTypeInfoBootstrap
  {
    CEfxBeamTypeInfoBootstrap()
    {
      (void)moho::register_CEfxBeamTypeInfo();
    }
  };

  [[maybe_unused]] CEfxBeamTypeInfoBootstrap gCEfxBeamTypeInfoBootstrap;
} // namespace

namespace moho
{
  CEfxBeamTypeInfo::~CEfxBeamTypeInfo() = default;

  const char* CEfxBeamTypeInfo::GetName() const
  {
    return "CEfxBeam";
  }

  void CEfxBeamTypeInfo::Init()
  {
    size_ = sizeof(CEfxBeam);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this, &CEfxBeamTypeInfo::NewRef, &CEfxBeamTypeInfo::CtrRef, &CEfxBeamTypeInfo::Delete, &CEfxBeamTypeInfo::Destruct
    );
    scfa::RType::Init();
    AddBase_CEffectImpl(this);
    Finish();
  }

  scfa::RRef CEfxBeamTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CEfxBeam>();
  }

  scfa::RRef CEfxBeamTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    auto* const object = scfa::ConstructInStorage<CEfxBeam>(objectStorage);
    return MakeCEfxBeamRef(object);
  }

  void CEfxBeamTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CEfxBeam*>(objectStorage);
  }

  void CEfxBeamTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    scfa::DestructInStorage<CEfxBeam>(objectStorage);
  }

  void CEfxBeamTypeInfo::AddBase_CEffectImpl(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseType(typeInfo, CEffectImpl::StaticGetClass());
  }

  /**
   * Constructs/preregisters startup RTTI metadata for `moho::CEfxBeam`.
   */
  scfa::RType* register_CEfxBeamTypeInfo_00()
  {
    CEfxBeamTypeInfo* const typeInfo = AcquireCEfxBeamTypeInfo();
    scfa::PreRegisterRType(typeid(CEfxBeam), typeInfo);
    return typeInfo;
  }

  /**
   * Registers `CEfxBeam` RTTI bootstrap and installs process-exit cleanup.
   */
  void register_CEfxBeamTypeInfo()
  {
    if (gCEfxBeamTypeInfoRegistered) {
      return;
    }

    (void)register_CEfxBeamTypeInfo_00();
    gCEfxBeamTypeInfoRegistered = true;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CEfxBeamTypeInfo_00_20cb21,
  moho::register_CEfxBeamTypeInfo_00
)
