// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CEconRequestTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/misc/CEconomyEvent.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] CEconRequestTypeInfo& AcquireCEconRequestTypeInfo()
  {
    static CEconRequestTypeInfo sInstance;
    return sInstance;
  }

  struct CEconRequestTypeInfoBootstrap
  {
    CEconRequestTypeInfoBootstrap()
    {
      moho::register_CEconRequestTypeInfoStartup();
    }
  };
  CEconRequestTypeInfoBootstrap gCEconRequestTypeInfoBootstrap;
} // namespace

CEconRequestTypeInfo::CEconRequestTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(CEconRequest), this);
}

CEconRequestTypeInfo::~CEconRequestTypeInfo() = default;

const char* CEconRequestTypeInfo::GetName() const
{
  return "CEconRequest";
}

void CEconRequestTypeInfo::Init()
{
  size_ = sizeof(moho::CEconRequest);
  scfa::RType::Init();
  Finish();
}

void moho::register_CEconRequestTypeInfoStartup()
{
  (void)AcquireCEconRequestTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CEconRequestTypeInfoStartup_c49737,
  moho::register_CEconRequestTypeInfoStartup
)
