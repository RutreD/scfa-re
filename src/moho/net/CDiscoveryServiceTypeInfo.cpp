// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/CDiscoveryServiceTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/net/CDiscoveryService.h"
#include "moho/script/CScriptObject.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  /**
   * Registers `CScriptObject` as one reflected `CDiscoveryService` base lane.
   */
  void AddCScriptObjectBaseToCDiscoveryServiceType(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<CScriptObject>(typeInfo);
  }

  [[nodiscard]] CDiscoveryServiceTypeInfo& Acquire()
  {
    static CDiscoveryServiceTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      moho::register_CDiscoveryServiceTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

CDiscoveryServiceTypeInfo::CDiscoveryServiceTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CDiscoveryService), this);
}

CDiscoveryServiceTypeInfo::~CDiscoveryServiceTypeInfo() = default;

const char* CDiscoveryServiceTypeInfo::GetName() const
{
  return "CDiscoveryService";
}

void CDiscoveryServiceTypeInfo::Init()
{
  size_ = sizeof(moho::CDiscoveryService);
  AddCScriptObjectBaseToCDiscoveryServiceType(this);
  scfa::RType::Init();
  Finish();
}

void moho::register_CDiscoveryServiceTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CDiscoveryServiceTypeInfoStartup_4bf64c,
  moho::register_CDiscoveryServiceTypeInfoStartup
)
