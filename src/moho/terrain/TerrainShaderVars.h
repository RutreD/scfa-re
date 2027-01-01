// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include <memory>
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/render/d3d/ShaderVar.h"

namespace moho
{
  class ID3DTextureSheet;
  class RD3DTextureResource;

  struct TerrainShaderVarSet
  {
    ShaderVar skirtTexture;
    ShaderVar utilityTextureA;
    ShaderVar utilityTextureB;
    ShaderVar utilityTextureC;

    ShaderVar lowerAlbedoTexture;
    ShaderVar stratum0AlbedoTexture;
    ShaderVar stratum1AlbedoTexture;
    ShaderVar stratum2AlbedoTexture;
    ShaderVar stratum3AlbedoTexture;
    ShaderVar stratum4AlbedoTexture;
    ShaderVar stratum5AlbedoTexture;
    ShaderVar stratum6AlbedoTexture;
    ShaderVar stratum7AlbedoTexture;
    ShaderVar upperAlbedoTexture;

    ShaderVar lowerNormalTexture;
    ShaderVar stratum0NormalTexture;
    ShaderVar stratum1NormalTexture;
    ShaderVar stratum2NormalTexture;
    ShaderVar stratum3NormalTexture;
    ShaderVar stratum4NormalTexture;
    ShaderVar stratum5NormalTexture;
    ShaderVar stratum6NormalTexture;
    ShaderVar stratum7NormalTexture;

    ShaderVar lowerAlbedoTile;
    ShaderVar stratum0AlbedoTile;
    ShaderVar stratum1AlbedoTile;
    ShaderVar stratum2AlbedoTile;
    ShaderVar stratum3AlbedoTile;
    ShaderVar stratum4AlbedoTile;
    ShaderVar stratum5AlbedoTile;
    ShaderVar stratum6AlbedoTile;
    ShaderVar stratum7AlbedoTile;
    ShaderVar upperAlbedoTile;

    ShaderVar lowerNormalTile;
    ShaderVar stratum0NormalTile;
    ShaderVar stratum1NormalTile;
    ShaderVar stratum2NormalTile;
    ShaderVar stratum3NormalTile;
    ShaderVar stratum4NormalTile;
    ShaderVar stratum5NormalTile;
    ShaderVar stratum6NormalTile;
    ShaderVar stratum7NormalTile;

    ShaderVar normalTexture;
    ShaderVar terrainScale;
    ShaderVar viewportScale;
    ShaderVar viewportOffset;

    /**
     * Terrain lighting/shadow lane (bound by MediumFidelityTerrain::LoadTerrainLighting).
     */
    ShaderVar viewMatrix;
    ShaderVar projMatrix;
    ShaderVar lightingMultiplier;
    ShaderVar sunDirection;
    ShaderVar sunAmbience;
    ShaderVar sunColor;
    ShaderVar halfAngle;
    ShaderVar cameraDirection;
    ShaderVar cameraPosition;
    ShaderVar specularColor;
    ShaderVar shadowFillColor;
    ShaderVar shadowsEnabled;
    ShaderVar shadowMatrix;
    ShaderVar shadowTexture;

    /**
     * A second, independently-bound `ShaderVar` for the exact same HLSL name
     * ("ShadowTexture") and effect scope ("terrain") as `shadowTexture` above.
     * The two are genuinely distinct binary globals -- this thunk's target
     * storage differs from `shadowTexture`'s.
     */
    ShaderVar shadowTexture2;

    ShaderVar shadowSize;
    ShaderVar noiseTexture;

    /**
     * Registers the `VizTexture` terrain effect variable (visualization
     * overlay texture), installed alongside the rest of this lane's
     * shadow/decal shader-vars.
     */
    ShaderVar vizTexture;

    ShaderVar decalMaskTexture;
    ShaderVar biCubicLookup;
    ShaderVar overlayTexture;

    /**
     * Terrain height + normal-visualization lane.
     */
    ShaderVar heightScale;           // "HeightScale"
    ShaderVar normalMapScale;        // "NormalMapScale"
    ShaderVar normalMapOffset;       // "NormalMapOffset"
    ShaderVar normalBasisEX;         // "e_x"
    ShaderVar normalBasisEY;         // "e_y"
    ShaderVar normalBasisSizeSource; // "size_source"

    // Terrain normal/decal draw lane.
    ShaderVar waterRamp;           // "WaterRamp"
    ShaderVar waterElevation;      // "WaterElevation"
    ShaderVar waterElevationDeep;  // "WaterElevationDeep"
    ShaderVar waterElevationAbyss; // "WaterElevationAbyss"
    ShaderVar decalMatrix;         // "DecalMatrix"
    ShaderVar tangentMatrix;       // "TangentMatrix"
    ShaderVar decalAlbedoTexture;  // "DecalAlbedoTexture"
    ShaderVar decalNormalTexture;  // "DecalNormalTexture"
    ShaderVar decalSpecTexture;    // "DecalSpecTexture"
    ShaderVar decalAlpha;          // "DecalAlpha"

    TerrainShaderVarSet();
  };

  [[nodiscard]] TerrainShaderVarSet& GetTerrainShaderVars();

  /**
   * Added in our engine implementation: turns shadows off in the ground's shaders and gives them a shadow texture that
   * is lit everywhere, as the Expansion maps' shader and its decals read it without asking whether shadows are on.
   */
  void BindTerrainWithoutShadows(TerrainShaderVarSet& shaderVars);

  void BindTextureShaderVar(ShaderVar& shaderVar, const std::shared_ptr<ID3DTextureSheet>& textureSheet);
  void SetShaderVarMem(ShaderVar& shaderVar, std::uint32_t floatCount, const float* values);
  void SetShaderVarPtr(ShaderVar& shaderVar, const void* data, std::uint32_t byteCount);
} // namespace moho
