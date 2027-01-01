// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/ETrailParamTypeInfo.h"

#include <utility>
#include <cstdint>
#include <typeinfo>

#include "moho/render/ETrailParam.h"

#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{
} // namespace

namespace moho
{
  /**
   * Constructs the static descriptor on first call; the constructor is what performs the `PreRegisterRType`, so one
   * construction is the whole registration.
   */
  scfa::REnumType* preregister_ETrailParamTypeInfo()
  {
    static moho::ETrailParamTypeInfo sInstance;
    return &sInstance;
  }
} // namespace moho

/**
 * Preregisters the reflected `ETrailParam` enum metadata.
 */
ETrailParamTypeInfo::ETrailParamTypeInfo()
{
  scfa::PreRegisterRType(typeid(ETrailParam), this);
}

ETrailParamTypeInfo::~ETrailParamTypeInfo() = default;

/**
 * Returns the reflection type name literal for ETrailParam.
 */
const char* ETrailParamTypeInfo::GetName() const
{
  return "ETrailParam";
}

/**
 * Registers ETrailParam enum option names/values.
 */
void ETrailParamTypeInfo::AddEnums()
{
  mPrefix = "TRAIL_";
  AddEnum(StripPrefix("TRAIL_POSITION"), std::to_underlying(TRAIL_POSITION));
  AddEnum(StripPrefix("TRAIL_POSITION_X"), std::to_underlying(TRAIL_POSITION_X));
  AddEnum(StripPrefix("TRAIL_POSITION_Y"), std::to_underlying(TRAIL_POSITION_Y));
  AddEnum(StripPrefix("TRAIL_POSITION_Z"), std::to_underlying(TRAIL_POSITION_Z));
  AddEnum(StripPrefix("TRAIL_LIFETIME"), std::to_underlying(TRAIL_LIFETIME));
  AddEnum(StripPrefix("TRAIL_LENGTH"), std::to_underlying(TRAIL_LENGTH));
  AddEnum(StripPrefix("TRAIL_SCALE"), std::to_underlying(TRAIL_SCALE));
  AddEnum(StripPrefix("TRAIL_LASTPARAM"), std::to_underlying(TRAIL_LASTPARAM));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void ETrailParamTypeInfo::Init()
{
  size_ = sizeof(ETrailParam);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Phase-1 pre-registration: no consumer resolves ETrailParam through
 * scfa::LookupRType yet. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_ETrailParamTypeInfo_770dd0,
  moho::preregister_ETrailParamTypeInfo
)
