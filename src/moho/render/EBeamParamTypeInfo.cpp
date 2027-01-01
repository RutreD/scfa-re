// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/EBeamParamTypeInfo.h"

#include <utility>
#include <cstdint>
#include <typeinfo>

#include "moho/render/EBeamParam.h"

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
  scfa::REnumType* preregister_EBeamParamTypeInfo()
  {
    static moho::EBeamParamTypeInfo sInstance;
    return &sInstance;
  }
} // namespace moho

/**
 * Preregisters the reflected `EBeamParam` enum metadata.
 */
EBeamParamTypeInfo::EBeamParamTypeInfo()
{
  scfa::PreRegisterRType(typeid(EBeamParam), this);
}

EBeamParamTypeInfo::~EBeamParamTypeInfo() = default;

/**
 * Returns the reflection type name literal for EBeamParam.
 */
const char* EBeamParamTypeInfo::GetName() const
{
  return "EBeamParam";
}

/**
 * Registers EBeamParam enum option names/values.
 */
void EBeamParamTypeInfo::AddEnums()
{
  mPrefix = "BEAM_";
  AddEnum(StripPrefix("BEAM_POSITION"), std::to_underlying(BEAM_POSITION));
  AddEnum(StripPrefix("BEAM_POSITION_X"), std::to_underlying(BEAM_POSITION_X));
  AddEnum(StripPrefix("BEAM_POSITION_Y"), std::to_underlying(BEAM_POSITION_Y));
  AddEnum(StripPrefix("BEAM_POSITION_Z"), std::to_underlying(BEAM_POSITION_Z));
  AddEnum(StripPrefix("BEAM_ENDPOSITION"), std::to_underlying(BEAM_ENDPOSITION));
  AddEnum(StripPrefix("BEAM_ENDPOSITION_X"), std::to_underlying(BEAM_ENDPOSITION_X));
  AddEnum(StripPrefix("BEAM_ENDPOSITION_Y"), std::to_underlying(BEAM_ENDPOSITION_Y));
  AddEnum(StripPrefix("BEAM_ENDPOSITION_Z"), std::to_underlying(BEAM_ENDPOSITION_Z));
  AddEnum(StripPrefix("BEAM_LENGTH"), std::to_underlying(BEAM_LENGTH));
  AddEnum(StripPrefix("BEAM_LIFETIME"), std::to_underlying(BEAM_LIFETIME));
  AddEnum(StripPrefix("BEAM_STARTCOLOR"), std::to_underlying(BEAM_STARTCOLOR));
  AddEnum(StripPrefix("BEAM_STARTCOLOR_R"), std::to_underlying(BEAM_STARTCOLOR_R));
  AddEnum(StripPrefix("BEAM_STARTCOLOR_G"), std::to_underlying(BEAM_STARTCOLOR_G));
  AddEnum(StripPrefix("BEAM_STARTCOLOR_B"), std::to_underlying(BEAM_STARTCOLOR_B));
  AddEnum(StripPrefix("BEAM_STARTCOLOR_A"), std::to_underlying(BEAM_STARTCOLOR_A));
  AddEnum(StripPrefix("BEAM_ENDCOLOR"), std::to_underlying(BEAM_ENDCOLOR));
  AddEnum(StripPrefix("BEAM_ENDCOLOR_R"), std::to_underlying(BEAM_ENDCOLOR_R));
  AddEnum(StripPrefix("BEAM_ENDCOLOR_G"), std::to_underlying(BEAM_ENDCOLOR_G));
  AddEnum(StripPrefix("BEAM_ENDCOLOR_B"), std::to_underlying(BEAM_ENDCOLOR_B));
  AddEnum(StripPrefix("BEAM_ENDCOLOR_A"), std::to_underlying(BEAM_ENDCOLOR_A));
  AddEnum(StripPrefix("BEAM_THICKNESS"), std::to_underlying(BEAM_THICKNESS));
  AddEnum(StripPrefix("BEAM_USHIFT"), std::to_underlying(BEAM_USHIFT));
  AddEnum(StripPrefix("BEAM_VSHIFT"), std::to_underlying(BEAM_VSHIFT));
  AddEnum(StripPrefix("BEAM_REPEATRATE"), std::to_underlying(BEAM_REPEATRATE));
  AddEnum(StripPrefix("BEAM_LODCUTOFF"), std::to_underlying(BEAM_LODCUTOFF));
  AddEnum(StripPrefix("BEAM_LASTPARAM"), std::to_underlying(BEAM_LASTPARAM));
}

/**
 * Writes enum width, registers enum values, then finalizes metadata.
 */
void EBeamParamTypeInfo::Init()
{
  size_ = sizeof(EBeamParam);
  scfa::RType::Init();
  AddEnums();
  Finish();
}

/**
 * Phase-1 pre-registration: the beam Lua bindings resolve EBeamParam through
 * scfa::LookupRType (ResolveEBeamParamType) to translate parameter names, so
 * the descriptor must exist before that consumer runs. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  preregister_EBeamParamTypeInfo_770ac0,
  moho::preregister_EBeamParamTypeInfo
)
