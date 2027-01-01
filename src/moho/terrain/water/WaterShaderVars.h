// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/d3d/ShaderVar.h"

namespace moho
{
  [[nodiscard]] ShaderVar& GetWater2WorldToViewShaderVar();
  [[nodiscard]] ShaderVar& GetWater2ProjectionShaderVar();
  [[nodiscard]] ShaderVar& GetWater2UtilityTextureCShaderVar();
  [[nodiscard]] ShaderVar& GetWater2ViewPositionShaderVar();
  [[nodiscard]] ShaderVar& GetWater2WaterElevationShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SkyMapShaderVar();
  [[nodiscard]] ShaderVar& GetWater2NormalMap0ShaderVar();
  [[nodiscard]] ShaderVar& GetWater2NormalMap1ShaderVar();
  [[nodiscard]] ShaderVar& GetWater2NormalMap2ShaderVar();
  [[nodiscard]] ShaderVar& GetWater2NormalMap3ShaderVar();
  [[nodiscard]] ShaderVar& GetWater2WaterRampShaderVar();
  [[nodiscard]] ShaderVar& GetWater2RefractionMapShaderVar();
  [[nodiscard]] ShaderVar& GetWater2ReflectionMapShaderVar();
  [[nodiscard]] ShaderVar& GetWater2TimeShaderVar();
  [[nodiscard]] ShaderVar& GetWater2FresnelLookupShaderVar();
  [[nodiscard]] ShaderVar& GetWater2WaterColorShaderVar();
  [[nodiscard]] ShaderVar& GetWater2WaterLerpShaderVar();
  [[nodiscard]] ShaderVar& GetWater2RefractionScaleShaderVar();
  [[nodiscard]] ShaderVar& GetWater2FresnelBiasShaderVar();
  [[nodiscard]] ShaderVar& GetWater2FresnelPowerShaderVar();
  [[nodiscard]] ShaderVar& GetWater2UnitReflectionAmountShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SkyReflectionAmountShaderVar();
  [[nodiscard]] ShaderVar& GetWater2NormalRepeatRateShaderVar();
  [[nodiscard]] ShaderVar& GetWater2Normal1MovementShaderVar();
  [[nodiscard]] ShaderVar& GetWater2Normal2MovementShaderVar();
  [[nodiscard]] ShaderVar& GetWater2Normal3MovementShaderVar();
  [[nodiscard]] ShaderVar& GetWater2Normal4MovementShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SunShininessShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SunReflectionAmountShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SunDirectionShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SunColorShaderVar();
  [[nodiscard]] ShaderVar& GetWater2SunGlowShaderVar();
  [[nodiscard]] ShaderVar& GetWater2TerrainScaleShaderVar();
  /**
   * Added in our engine implementation: `water2/scfa_WaterFilter` (float3: reflection taps, refraction taps,
   * shoreline blend), declared by WaterEffectPatch; absent from the shipped effect.
   */
  [[nodiscard]] ShaderVar& GetWater2WaterFilterShaderVar();

  /**
   * Shader var `water2/ViewportScaleOffset`. Carries the 4-float viewport scale/offset the medium and high fidelity
   * terrain water passes derive from the terrain grid dimensions before handing the frame to the water surface.
   */
  [[nodiscard]] ShaderVar& GetWater2ViewportScaleOffsetShaderVar();

  /**
   * Updates the `water2/TerrainScale` shader variable raw pointer lane with a fixed 16-byte payload when the variable
   * exists, then returns that shader variable instance.
   */
  [[nodiscard]] ShaderVar* SetWater2TerrainScaleShaderVarData(const void* terrainScaleData) noexcept;

  [[nodiscard]] ShaderVar& GetWater2WorldToViewShorelineShaderVar();
  [[nodiscard]] ShaderVar& GetWater2ProjectionShorelineShaderVar();
  [[nodiscard]] ShaderVar& GetWater2WaterElevationTShorelineShaderVar();
  /**
   * Added in our engine implementation (ren_WaterDetail): `water2/WaterHdEnabled`, 1 draws water_hd.fx's water
   * (where it is appended).
   */
  [[nodiscard]] ShaderVar& GetWater2WaterHdEnabledShaderVar();
  /**
   * Added in our engine implementation (ren_WaterDetail): `water2/WaterHdNoise`, the random-value texture
   * water_hd.fx reads.
   */
  [[nodiscard]] ShaderVar& GetWater2WaterHdNoiseShaderVar();
} // namespace moho
