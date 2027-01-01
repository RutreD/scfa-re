// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiSteeringTypeInfo.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/IAiSteering.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] IAiSteeringTypeInfo* AcquireIAiSteeringTypeInfo()
  {
    static IAiSteeringTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Initializes the startup-owned `IAiSteeringTypeInfo` instance and
   * preregisters RTTI for `IAiSteering`.
   */
  [[nodiscard]] scfa::RType* preregister_IAiSteeringTypeInfoStartup()
  {
    auto* const typeInfo = AcquireIAiSteeringTypeInfo();
    scfa::PreRegisterRType(typeid(IAiSteering), typeInfo);
    return typeInfo;
  }

  struct IAiSteeringTypeInfoBootstrap
  {
    IAiSteeringTypeInfoBootstrap()
    {
      (void)moho::register_IAiSteeringTypeInfo();
    }
  };

  [[maybe_unused]] IAiSteeringTypeInfoBootstrap gIAiSteeringTypeInfoBootstrap;
} // namespace

IAiSteeringTypeInfo::~IAiSteeringTypeInfo() = default;

const char* IAiSteeringTypeInfo::GetName() const
{
  return "IAiSteering";
}

void IAiSteeringTypeInfo::Init()
{
  size_ = sizeof(IAiSteering);
  scfa::RType::Init();
  Finish();
}

/**
 * Registers the `IAiSteering` RTTI type-info object and installs process-exit
 * cleanup.
 */
void moho::register_IAiSteeringTypeInfo()
{
  auto* const typeInfo = static_cast<IAiSteeringTypeInfo*>(preregister_IAiSteeringTypeInfoStartup());
  IAiSteering::sType = typeInfo;
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_IAiSteeringTypeInfo_5a1c4a,
  moho::register_IAiSteeringTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_IAiSteeringTypeInfoStartup_5a1c4a,
  preregister_IAiSteeringTypeInfoStartup
)
