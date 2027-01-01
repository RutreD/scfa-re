// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/intel/CIntelTypeInfo.h"

#include <new>
#include <typeinfo>

#include "moho/entity/intel/CIntel.h"
#include "moho/entity/intel/CIntelPosHandle.h"
#include "scfa/core/reflection/NewObjectRef.h"

#include "scfa/core/reflection/StaticInitPhase.h"
namespace
{
  [[nodiscard]] moho::CIntelTypeInfo& GetCIntelTypeInfo()
  {
    static moho::CIntelTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RRef MakeCIntelRef(
    moho::CIntel* const object
  )
  {
    scfa::RRef out{};
    out.mObj = object;
    out.mType = moho::CIntel::StaticGetClass();
    return out;
  }
} // namespace

namespace moho
{
  CIntelTypeInfo::CIntelTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CIntel), this);
  }

  CIntelTypeInfo::~CIntelTypeInfo() = default;

  const char* CIntelTypeInfo::GetName() const
  {
    return "CIntel";
  }

  void CIntelTypeInfo::Init()
  {
    size_ = sizeof(CIntel);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this, &CIntelTypeInfo::NewRef, &CIntelTypeInfo::CtrRef, &CIntelTypeInfo::Delete, &CIntelTypeInfo::Destruct
    );
    scfa::RType::Init();
    Finish();
  }

  scfa::RRef CIntelTypeInfo::NewRef()
  {
    return scfa::NewObjectRef<CIntel>();
  }

  scfa::RRef CIntelTypeInfo::CtrRef(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<CIntel*>(objectPtr);
    if (object) {
      new (object) CIntel();
    }
    return MakeCIntelRef(object);
  }

  void CIntelTypeInfo::Delete(
    void* const objectPtr
  )
  {
    auto* const object = static_cast<CIntel*>(objectPtr);
    if (!object) {
      return;
    }

    delete object;
  }

  void CIntelTypeInfo::Destruct(
    void* const objectPtr
  )
  {
    if (auto* const object = static_cast<CIntel*>(objectPtr)) {
      object->~CIntel();
    }
  }

  /**
   * Builds the startup `CIntelTypeInfo` object.
   */
  void register_CIntelTypeInfo()
  {
    (void)GetCIntelTypeInfo();
  }
} // namespace moho

namespace
{
  struct CIntelTypeInfoBootstrap
  {
    CIntelTypeInfoBootstrap()
    {
      moho::register_CIntelTypeInfo();
    }
  };

  [[maybe_unused]] CIntelTypeInfoBootstrap gCIntelTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CIntelTypeInfo_c83258,
  moho::register_CIntelTypeInfo
)
