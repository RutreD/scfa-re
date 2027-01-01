// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/STransportPickUpInfoTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/CAiTransportImpl.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] STransportPickUpInfoTypeInfo* AcquireSTransportPickUpInfoTypeInfo()
  {
    static STransportPickUpInfoTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

/**
 * Preregisters `STransportPickUpInfo` RTTI so lookup resolves to this type
 * helper.
 */
STransportPickUpInfoTypeInfo::STransportPickUpInfoTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(STransportPickUpInfo), this);
}

STransportPickUpInfoTypeInfo::~STransportPickUpInfoTypeInfo() = default;

const char* STransportPickUpInfoTypeInfo::GetName() const
{
  return "STransportPickUpInfo";
}

void STransportPickUpInfoTypeInfo::Init()
{
  size_ = sizeof(STransportPickUpInfo);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers `STransportPickUpInfo` type-info and installs process-exit
 * cleanup.
 */
void moho::register_STransportPickUpInfoTypeInfo()
{
  (void)AcquireSTransportPickUpInfoTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_STransportPickUpInfoTypeInfo_d15a1d,
  moho::register_STransportPickUpInfoTypeInfo
)
