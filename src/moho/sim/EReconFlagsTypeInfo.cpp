// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/EReconFlagsTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiReconDB.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] EReconFlagsTypeInfo& Acquire()
  {
    static EReconFlagsTypeInfo sInstance;
    return sInstance;
  }

  struct Bootstrap
  {
    Bootstrap()
    {
      moho::register_EReconFlagsTypeInfoStartup();
    }
  };
  Bootstrap gBootstrap;
} // namespace

EReconFlagsTypeInfo::EReconFlagsTypeInfo()
  : scfa::REnumType()
{
  scfa::PreRegisterRType(typeid(EReconFlags), this);
}

EReconFlagsTypeInfo::~EReconFlagsTypeInfo() = default;

const char* EReconFlagsTypeInfo::GetName() const
{
  return "EReconFlags";
}

void EReconFlagsTypeInfo::Init()
{
  size_ = sizeof(EReconFlags);
  scfa::RType::Init();
  AddEnums(this);
  Finish();
}

/**
 * Sets prefix `RECON_` and registers all 12 EReconFlags bitmask values: None, Radar, Sonar, Omni, LOSNow, LOSEver,
 * KnownFake, MaybeDead, plus combinations Exposed (28), AnyPing (7), RadarSonar (3), AnySense (15).
 */
void EReconFlagsTypeInfo::AddEnums(
  scfa::REnumType* const enumType
)
{
  enumType->mPrefix = "RECON_";
  enumType->AddEnum(enumType->StripPrefix("RECON_None"), RECON_None);
  enumType->AddEnum(enumType->StripPrefix("RECON_Radar"), RECON_Radar);
  enumType->AddEnum(enumType->StripPrefix("RECON_Sonar"), RECON_Sonar);
  enumType->AddEnum(enumType->StripPrefix("RECON_Omni"), RECON_Omni);
  enumType->AddEnum(enumType->StripPrefix("RECON_LOSNow"), RECON_LOSNow);
  enumType->AddEnum(enumType->StripPrefix("RECON_LOSEver"), RECON_LOSEver);
  enumType->AddEnum(enumType->StripPrefix("RECON_KnownFake"), RECON_KnownFake);
  enumType->AddEnum(enumType->StripPrefix("RECON_MaybeDead"), RECON_MaybeDead);
  enumType->AddEnum(enumType->StripPrefix("RECON_Exposed"), RECON_Exposed);
  enumType->AddEnum(enumType->StripPrefix("RECON_AnyPing"), RECON_AnyPing);
  enumType->AddEnum(enumType->StripPrefix("RECON_RadarSonar"), RECON_RadarSonar);
  enumType->AddEnum(enumType->StripPrefix("RECON_AnySense"), RECON_AnySense);
}

void moho::register_EReconFlagsTypeInfoStartup()
{
  (void)Acquire();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_EReconFlagsTypeInfoStartup_dc2936,
  moho::register_EReconFlagsTypeInfoStartup
)
