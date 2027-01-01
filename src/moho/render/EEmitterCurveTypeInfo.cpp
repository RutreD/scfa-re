// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/EEmitterCurveTypeInfo.h"

#include <utility>
#include <cstdint>
#include <typeinfo>

#include "moho/render/EEmitterCurve.h"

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
  scfa::REnumType* preregister_EEmitterCurveTypeInfo()
  {
    static moho::EEmitterCurveTypeInfo sInstance;
    return &sInstance;
  }
} // namespace moho

/**
 * Preregisters the reflected `EEmitterCurve` enum metadata.
 */
EEmitterCurveTypeInfo::EEmitterCurveTypeInfo()
{
  scfa::PreRegisterRType(typeid(EEmitterCurve), this);
}

EEmitterCurveTypeInfo::~EEmitterCurveTypeInfo() = default;

/**
 * Returns the reflection type name literal for EEmitterCurve.
 */
const char* EEmitterCurveTypeInfo::GetName() const
{
  return "EEmitterCurve";
}

/**
 * Registers EEmitterCurve enum option names/values.
 */
void EEmitterCurveTypeInfo::AddEnums()
{
  mPrefix = "EMITTER_";
  AddEnum(StripPrefix("EMITTER_XDIR_CURVE"), std::to_underlying(EMITTER_XDIR_CURVE));
  AddEnum(StripPrefix("EMITTER_YDIR_CURVE"), std::to_underlying(EMITTER_YDIR_CURVE));
  AddEnum(StripPrefix("EMITTER_ZDIR_CURVE"), std::to_underlying(EMITTER_ZDIR_CURVE));
  AddEnum(StripPrefix("EMITTER_EMITRATE_CURVE"), std::to_underlying(EMITTER_EMITRATE_CURVE));
  AddEnum(StripPrefix("EMITTER_LIFETIME_CURVE"), std::to_underlying(EMITTER_LIFETIME_CURVE));
  AddEnum(StripPrefix("EMITTER_VELOCITY_CURVE"), std::to_underlying(EMITTER_VELOCITY_CURVE));
  AddEnum(StripPrefix("EMITTER_X_ACCEL_CURVE"), std::to_underlying(EMITTER_X_ACCEL_CURVE));
  AddEnum(StripPrefix("EMITTER_Y_ACCEL_CURVE"), std::to_underlying(EMITTER_Y_ACCEL_CURVE));
  AddEnum(StripPrefix("EMITTER_Z_ACCEL_CURVE"), std::to_underlying(EMITTER_Z_ACCEL_CURVE));
  AddEnum(StripPrefix("EMITTER_RESISTANCE_CURVE"), std::to_underlying(EMITTER_RESISTANCE_CURVE));
  AddEnum(StripPrefix("EMITTER_SIZE_CURVE"), std::to_underlying(EMITTER_SIZE_CURVE));
  AddEnum(StripPrefix("EMITTER_X_POSITION_CURVE"), std::to_underlying(EMITTER_X_POSITION_CURVE));
  AddEnum(StripPrefix("EMITTER_Y_POSITION_CURVE"), std::to_underlying(EMITTER_Y_POSITION_CURVE));
  AddEnum(StripPrefix("EMITTER_Z_POSITION_CURVE"), std::to_underlying(EMITTER_Z_POSITION_CURVE));
  AddEnum(StripPrefix("EMITTER_BEGINSIZE_CURVE"), std::to_underlying(EMITTER_BEGINSIZE_CURVE));
  AddEnum(StripPrefix("EMITTER_ENDSIZE_CURVE"), std::to_underlying(EMITTER_ENDSIZE_CURVE));
  AddEnum(StripPrefix("EMITTER_ROTATION_CURVE"), std::to_underlying(EMITTER_ROTATION_CURVE));
  AddEnum(StripPrefix("EMITTER_ROTATION_RATE_CURVE"), std::to_underlying(EMITTER_ROTATION_RATE_CURVE));
  AddEnum(StripPrefix("EMITTER_FRAMERATE_CURVE"), std::to_underlying(EMITTER_FRAMERATE_CURVE));
  AddEnum(StripPrefix("EMITTER_TEXTURESELECTION_CURVE"), std::to_underlying(EMITTER_TEXTURESELECTION_CURVE));
  AddEnum(StripPrefix("EMITTER_RAMPSELECTION_CURVE"), std::to_underlying(EMITTER_RAMPSELECTION_CURVE));
  AddEnum(StripPrefix("EMITTER_LAST_CURVE"), std::to_underlying(EMITTER_LAST_CURVE));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EEmitterCurveTypeInfo::Init()
{
  size_ = sizeof(EEmitterCurve);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Phase-1 pre-registration: the emitter Lua bindings resolve EEmitterCurve
 * through scfa::LookupRType (ResolveEEmitterCurveType) to translate curve
 * names, so the descriptor must exist before that consumer runs. See
 * StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_EEmitterCurveTypeInfo_7704e0,
  moho::preregister_EEmitterCurveTypeInfo
)
