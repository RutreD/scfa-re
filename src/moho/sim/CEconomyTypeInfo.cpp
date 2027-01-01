// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CEconomyTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/CEconomy.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CEconomyTypeInfo& AcquireCEconomyTypeInfo()
  {
    static CEconomyTypeInfo sInstance;
    return sInstance;
  }

  struct CEconomyTypeInfoBootstrap
  {
    CEconomyTypeInfoBootstrap()
    {
      moho::register_CEconomyTypeInfoStartup();
    }
  };
  CEconomyTypeInfoBootstrap gCEconomyTypeInfoBootstrap;
} // namespace

CEconomyTypeInfo::CEconomyTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CEconomy), this);
}

CEconomyTypeInfo::~CEconomyTypeInfo() = default;

const char* CEconomyTypeInfo::GetName() const
{
  return "CEconomy";
}

void CEconomyTypeInfo::Init()
{
  size_ = sizeof(moho::CEconomy);
  scfa::RType::Init();
  Finish();
}

void moho::register_CEconomyTypeInfoStartup()
{
  (void)AcquireCEconomyTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CEconomyTypeInfoStartup_e9f26e,
  moho::register_CEconomyTypeInfoStartup
)
