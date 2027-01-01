// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SMassInfoTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/sim/SMassInfo.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] SMassInfoTypeInfo& AcquireSMassInfoTypeInfo()
  {
    static SMassInfoTypeInfo sInstance;
    return sInstance;
  }

  struct SMassInfoTypeInfoStartupBootstrap
  {
    SMassInfoTypeInfoStartupBootstrap()
    {
      moho::register_SMassInfoTypeInfoStartup();
    }
  };

  SMassInfoTypeInfoStartupBootstrap gSMassInfoTypeInfoStartupBootstrap;
} // namespace

/**
 * Preregisters `SMassInfo` RTTI for this type-info helper.
 */
SMassInfoTypeInfo::SMassInfoTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(SMassInfo), this);
}

SMassInfoTypeInfo::~SMassInfoTypeInfo() = default;

const char* SMassInfoTypeInfo::GetName() const
{
  return "SMassInfo";
}

/**
 * Sets size = 0x0C and finalizes.
 */
void SMassInfoTypeInfo::Init()
{
  size_ = sizeof(SMassInfo);
  scfa::RType::Init();
  Finish();
}

void moho::register_SMassInfoTypeInfoStartup()
{
  (void)AcquireSMassInfoTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_SMassInfoTypeInfoStartup_53a161,
  moho::register_SMassInfoTypeInfoStartup
)
