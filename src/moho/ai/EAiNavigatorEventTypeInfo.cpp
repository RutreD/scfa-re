// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EAiNavigatorEventTypeInfo.h"

#include <utility>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiNavigator.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] EAiNavigatorEventTypeInfo* AcquireEAiNavigatorEventTypeInfo()
  {
    static EAiNavigatorEventTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EAiNavigatorEvent, int> gEAiNavigatorEventPrimitiveSerializer;
} // namespace

/**
 * Runs the REnumType base constructor, and pre-registers the descriptor under
 * `typeid(EAiNavigatorEvent)`.
 */
EAiNavigatorEventTypeInfo::EAiNavigatorEventTypeInfo()
  : scfa::REnumType()
{
  scfa::PreRegisterRType(typeid(EAiNavigatorEvent), this);
}

EAiNavigatorEventTypeInfo::~EAiNavigatorEventTypeInfo() = default;

/**
 * Returns the reflection type name literal for EAiNavigatorEvent.
 */
const char* EAiNavigatorEventTypeInfo::GetName() const
{
  return "EAiNavigatorEvent";
}

/**
 * Registers EAiNavigatorEvent enum option names/values.
 */
void EAiNavigatorEventTypeInfo::AddEnums()
{
  mPrefix = "AINAVEVENT_";
  AddEnum(StripPrefix("AINAVEVENT_Failed"), std::to_underlying(AINAVEVENT_Failed));
  AddEnum(StripPrefix("AINAVEVENT_Aborted"), std::to_underlying(AINAVEVENT_Aborted));
  AddEnum(StripPrefix("AINAVEVENT_Succeeded"), std::to_underlying(AINAVEVENT_Succeeded));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EAiNavigatorEventTypeInfo::Init()
{
  size_ = sizeof(EAiNavigatorEvent);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Preregisters startup construction for the `EAiNavigatorEvent` enum RTTI
 * descriptor and installs exit-time teardown.
 */
void moho::register_EAiNavigatorEventTypeInfo()
{
  (void)AcquireEAiNavigatorEventTypeInfo();
}

namespace
{
  struct EAiNavigatorEventTypeInfoBootstrap
  {
    EAiNavigatorEventTypeInfoBootstrap()
    {
      (void)moho::register_EAiNavigatorEventTypeInfo();
    }
  };

  [[maybe_unused]] EAiNavigatorEventTypeInfoBootstrap gEAiNavigatorEventTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EAiNavigatorEventTypeInfo_0c1335,
  moho::register_EAiNavigatorEventTypeInfo
)
