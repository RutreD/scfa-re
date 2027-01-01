// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EAiTransportEventTypeInfo.h"

#include <utility>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiTransport.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] EAiTransportEventTypeInfo* AcquireEAiTransportEventTypeInfo()
  {
    static EAiTransportEventTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EAiTransportEvent, int> gEAiTransportEventPrimitiveSerializer;

  // It is a real, distinct 117-byte SEH-wrapped function -- the only place in
  // src/** that ever cited this address was this file's own fabricated
  // attribution. Left un-reattributed pending a dedicated orphan-function
  // investigation.
} // namespace

EAiTransportEventTypeInfo::EAiTransportEventTypeInfo()
{
  scfa::PreRegisterRType(typeid(EAiTransportEvent), this);
}

EAiTransportEventTypeInfo::~EAiTransportEventTypeInfo() = default;

/**
 * Returns the reflection type name literal for EAiTransportEvent.
 */
const char* EAiTransportEventTypeInfo::GetName() const
{
  return "EAiTransportEvent";
}

/**
 * Registers EAiTransportEvent enum option names/values.
 */
void EAiTransportEventTypeInfo::AddEnums()
{
  mPrefix = "AITRANSPORTEVENT_";
  AddEnum(StripPrefix("AITRANSPORTEVENT_LoadFailed"), std::to_underlying(AITRANSPORTEVENT_LoadFailed));
  AddEnum(StripPrefix("AITRANSPORTEVENT_Load"), std::to_underlying(AITRANSPORTEVENT_Load));
  AddEnum(StripPrefix("AITRANSPORTEVENT_Unload"), std::to_underlying(AITRANSPORTEVENT_Unload));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EAiTransportEventTypeInfo::Init()
{
  size_ = sizeof(EAiTransportEvent);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Registers `EAiTransportEvent` enum type-info.
 */
void moho::register_EAiTransportEventTypeInfo()
{
  (void)AcquireEAiTransportEventTypeInfo();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_EAiTransportEventTypeInfo_b34ccd,
  moho::register_EAiTransportEventTypeInfo
)
