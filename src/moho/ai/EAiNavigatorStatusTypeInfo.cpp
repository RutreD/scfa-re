// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EAiNavigatorStatusTypeInfo.h"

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
  [[nodiscard]] EAiNavigatorStatusTypeInfo* AcquireEAiNavigatorStatusTypeInfo()
  {
    static EAiNavigatorStatusTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * singleton (self-registering via `__xc_a`; see EAiNavigatorStatusTypeInfo.h
   * for the real-ctor/atexit-target evidence).
   */
  scfa::PrimitiveSerHelper<moho::EAiNavigatorStatus, int> gEAiNavigatorStatusPrimitiveSerializer;
} // namespace

/**
 * Constructs the `EAiNavigatorStatus` enum reflection descriptor and hands it
 * to `scfa::PreRegisterRType` so the enum resolves through `scfa::LookupRType`.
 */
EAiNavigatorStatusTypeInfo::EAiNavigatorStatusTypeInfo()
  : scfa::REnumType()
{
  scfa::PreRegisterRType(typeid(EAiNavigatorStatus), this);
}

EAiNavigatorStatusTypeInfo::~EAiNavigatorStatusTypeInfo() = default;

/**
 * Returns the reflection type name literal for EAiNavigatorStatus.
 */
const char* EAiNavigatorStatusTypeInfo::GetName() const
{
  return "EAiNavigatorStatus";
}

/**
 * Registers EAiNavigatorStatus enum option names/values.
 */
void EAiNavigatorStatusTypeInfo::AddEnums()
{
  mPrefix = "AINAVSTATUS_";
  AddEnum(StripPrefix("AINAVSTATUS_Idle"), std::to_underlying(AINAVSTATUS_Idle));
  AddEnum(StripPrefix("AINAVSTATUS_Thinking"), std::to_underlying(AINAVSTATUS_Thinking));
  AddEnum(StripPrefix("AINAVSTATUS_Steering"), std::to_underlying(AINAVSTATUS_Steering));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EAiNavigatorStatusTypeInfo::Init()
{
  size_ = sizeof(EAiNavigatorStatus);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Preregisters startup construction for the `EAiNavigatorStatus` enum RTTI
 * descriptor and installs exit-time teardown.
 */
void moho::register_EAiNavigatorStatusTypeInfo()
{
  (void)AcquireEAiNavigatorStatusTypeInfo();
}

namespace
{
  struct EAiNavigatorStatusTypeInfoBootstrap
  {
    EAiNavigatorStatusTypeInfoBootstrap()
    {
      (void)moho::register_EAiNavigatorStatusTypeInfo();
    }
  };

  [[maybe_unused]] EAiNavigatorStatusTypeInfoBootstrap gEAiNavigatorStatusTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EAiNavigatorStatusTypeInfo_cb0714,
  moho::register_EAiNavigatorStatusTypeInfo
)
