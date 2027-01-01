// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/EAiTargetTypeTypeInfo.h"

#include <utility>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "moho/ai/EAiTargetType.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
  [[nodiscard]] EAiTargetTypeTypeInfo* AcquireEAiTargetTypeTypeInfo()
  {
    static EAiTargetTypeTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Constructs and preregisters the static `EAiTargetTypeTypeInfo` instance.
   */
  [[nodiscard]] scfa::REnumType* preregister_EAiTargetTypeTypeInfo()
  {
    EAiTargetTypeTypeInfo* const typeInfo = AcquireEAiTargetTypeTypeInfo();
    scfa::PreRegisterRType(typeid(EAiTargetType), typeInfo);
    return typeInfo;
  }

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EAiTargetType, int> gEAiTargetTypePrimitiveSerializer;
} // namespace

EAiTargetTypeTypeInfo::~EAiTargetTypeTypeInfo() = default;

/**
 * Returns the reflection type name literal for EAiTargetType.
 */
const char* EAiTargetTypeTypeInfo::GetName() const
{
  return "EAiTargetType";
}

/**
 * Registers `EAiTargetType` enum option names/values.
 */
void EAiTargetTypeTypeInfo::AddEnums()
{
  mPrefix = "AITARGET_";
  AddEnum(StripPrefix("AITARGET_None"), std::to_underlying(EAiTargetType::AITARGET_None));
  AddEnum(StripPrefix("AITARGET_Entity"), std::to_underlying(EAiTargetType::AITARGET_Entity));
  AddEnum(StripPrefix("AITARGET_Ground"), std::to_underlying(EAiTargetType::AITARGET_Ground));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EAiTargetTypeTypeInfo::Init()
{
  size_ = sizeof(EAiTargetType);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Registers `EAiTargetType` enum type-info.
 */
void moho::register_EAiTargetTypeTypeInfo()
{
  (void)preregister_EAiTargetTypeTypeInfo();
}

namespace
{
  struct EAiTargetTypeTypeInfoBootstrap
  {
    EAiTargetTypeTypeInfoBootstrap()
    {
      moho::register_EAiTargetTypeTypeInfo();
    }
  };

  [[maybe_unused]] EAiTargetTypeTypeInfoBootstrap gEAiTargetTypeTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EAiTargetTypeTypeInfo_f31c38,
  moho::register_EAiTargetTypeTypeInfo
)

SCFA_PREREGISTER_INIT(
  AcquireEAiTargetTypeTypeInfo_f31c38,
  AcquireEAiTargetTypeTypeInfo
)
