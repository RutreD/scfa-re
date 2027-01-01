// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaterShaderVars.h"
#include "scfa/gal/EffectVariable.hpp"

namespace
{
#define DEFINE_WATER2_SHADER_VAR_GETTER(FUNC_NAME, VARIABLE_NAME)                                                      \
  [[nodiscard]] moho::ShaderVar& FUNC_NAME()                                                                           \
  {                                                                                                                    \
    static moho::ShaderVar shaderVar{};                                                                                \
    static const bool registered = (moho::RegisterShaderVar(VARIABLE_NAME, &shaderVar, "water2"), true);               \
    (void)registered;                                                                                                  \
    return shaderVar;                                                                                                  \
  }
} // namespace

namespace moho
{
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WorldToViewShaderVar,
    "WorldToView"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2ProjectionShaderVar,
    "Projection"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2UtilityTextureCShaderVar,
    "UtilityTextureC"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2ViewPositionShaderVar,
    "ViewPosition"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterElevationShaderVar,
    "WaterElevation"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SkyMapShaderVar,
    "SkyMap"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2NormalMap0ShaderVar,
    "NormalMap0"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2NormalMap1ShaderVar,
    "NormalMap1"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2NormalMap2ShaderVar,
    "NormalMap2"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2NormalMap3ShaderVar,
    "NormalMap3"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterRampShaderVar,
    "WaterRamp"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2RefractionMapShaderVar,
    "RefractionMap"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2ReflectionMapShaderVar,
    "ReflectionMap"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2TimeShaderVar,
    "Time"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2FresnelLookupShaderVar,
    "FresnelLookup"
  )
  /*
   * Effect parameter lookup is case-sensitive, so the capitalised forms a
   * previous pass guessed never bound and every one of these read the shader's
   * compiled-in default. SunShininess and SunGlow really are capitalised.
   */
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterColorShaderVar,
    "waterColor"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterLerpShaderVar,
    "waterLerp"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2RefractionScaleShaderVar,
    "refractionScale"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2FresnelBiasShaderVar,
    "fresnelBias"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2FresnelPowerShaderVar,
    "fresnelPower"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2UnitReflectionAmountShaderVar,
    "unitreflectionAmount"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SkyReflectionAmountShaderVar,
    "skyreflectionAmount"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2NormalRepeatRateShaderVar,
    "normalRepeatRate"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2Normal1MovementShaderVar,
    "normal1Movement"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2Normal2MovementShaderVar,
    "normal2Movement"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2Normal3MovementShaderVar,
    "normal3Movement"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2Normal4MovementShaderVar,
    "normal4Movement"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SunShininessShaderVar,
    "SunShininess"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SunReflectionAmountShaderVar,
    "sunReflectionAmount"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SunDirectionShaderVar,
    "SunDirection"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SunColorShaderVar,
    "SunColor"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2SunGlowShaderVar,
    "SunGlow"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2TerrainScaleShaderVar,
    "TerrainScale"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterFilterShaderVar,
    "scfa_WaterFilter"
  )

  /**
   * Writes one 16-byte raw payload into `water2/TerrainScale` when that
   * shader variable exists, then returns the variable lane.
   */
  ShaderVar* SetWater2TerrainScaleShaderVarData(
    const void* const terrainScaleData
  ) noexcept
  {
    ShaderVar& shaderVar = GetWater2TerrainScaleShaderVar();
    if (shaderVar.Exists()) {
      shaderVar.mEffectVariable->SetValue(terrainScaleData, 16U);
    }
    return &shaderVar;
  }

  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2ViewportScaleOffsetShaderVar,
    "ViewportScaleOffset"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WorldToViewShorelineShaderVar,
    "WorldToView"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2ProjectionShorelineShaderVar,
    "Projection"
  )
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterElevationTShorelineShaderVar,
    "WaterElevation"
  )
  /**
   * Added in our engine implementation (ren_WaterDetail): water_hd.fx's switch between FAF's water
   * and the detailed one.
   */
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterHdEnabledShaderVar,
    "WaterHdEnabled"
  )
  /**
   * Added in our engine implementation (ren_WaterDetail): water_hd.fx's noise
   * texture.
   */
  DEFINE_WATER2_SHADER_VAR_GETTER(
    GetWater2WaterHdNoiseShaderVar,
    "WaterHdNoise"
  )
} // namespace moho

#undef DEFINE_WATER2_SHADER_VAR_GETTER
