// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/HighFidelityTerrain.h"
#include "moho/render/GeometryDebug.h"
#include "moho/render/GrassCover.h"
#include "moho/render/WRenViewport.h"
#include "moho/terrain/SplatChunkRenderer.h"
#include "moho/terrain/SplatBudget.h"
#include "moho/terrain/TerrainIndexBudget.h"
#include "moho/terrain/TerrainTessellation.h"
#include <utility>
#include <cstdio>
#include <optional>

#include <algorithm>
#include "moho/animation/CAnimTexture.h"
#include <set>
#include <map>
#include <cmath>
#include <cstdint>
#include <limits>

#include "scfa/core/containers/Rect2.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/Stats.h"
#include "moho/misc/StatItem.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DIndexSheet.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/CWldTerrainDecal.h"
#include "moho/render/CWldTerrainDecalTYPETypeInfo.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/tess/CTesselator.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/terrain/water/CWaterShaderProperties.h"
#include "moho/terrain/water/WaterShaderVars.h"
#include "moho/terrain/MediumFidelityTerrain.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/StratumMaterial.h"
#include "moho/terrain/TerrainDynamicTextureHelpers.h"
#include "moho/terrain/TerrainShaderVars.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/terrain/water/TerrainWaterLevels.h"
#include "moho/terrain/water/WaterFactory.h"
#include "moho/terrain/water/WaterShaderVars.h"
#include "moho/terrain/water/WaterSurface.h"
#include "moho/render/ShadingRate.h"
#include "moho/render/Shadow.h"
#include "moho/render/shadow/GroundSunOnce.h"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/render/Weather.h"
#include "moho/terrain/TerrainNormalsBlocks.h"
#include "moho/render/lights/LightField.h"

namespace
{
  using TextureSheetHandle = std::shared_ptr<moho::CD3DDynamicTextureSheet>;
  using TextureResourceHandle = std::shared_ptr<moho::RD3DTextureResource>;

  moho::WaterSurface* sHighFidelityWaterSurface = nullptr;
  TextureSheetHandle sHighFidelityNoiseFillTexture{};
  TextureSheetHandle sHighFidelityCubicBlendLookupTexture{};
  moho::CD3DTextureBatcher* sHighFidelityTextureBatcher = nullptr;
  TextureResourceHandle sHighFidelityGridTexture{};

  constexpr float kDisabledWaterElevation = -10000.0f;
  constexpr std::uint32_t kDynamicIndexCount = 15000;
  constexpr std::uint16_t kDynamicVertexLoopStop = 10002u;
  constexpr std::int32_t kTriangleListPrimitiveToken = 4;
  constexpr float kMinDecalAlpha = 0.0039215689f;

  constexpr int kNoiseFillTextureFormat = 2;

  [[nodiscard]] std::int32_t FloorToInt(
    const float value
  ) noexcept
  {
    return static_cast<std::int32_t>(std::floor(value));
  }
  constexpr const char* kNoiseFillName = "NoiseFill";
  constexpr const char* kNoiseFillShaderSource =
    "float4 NoiseFill( float2 vTexCoord : POSITION, float2 vTexelSize : PSIZE) : COLOR{    return (float4( "
    "noise(vTexCoord*20.0f),                    noise(vTexCoord*20.0f),                    0,                    "
    "1)/2.0f + .5f) * (vTexelSize.x * 128.0f);};";

  template <typename T>
  void DeleteOwned(
    T*& lane
  ) noexcept
  {
    if (lane == nullptr) {
      return;
    }

    delete lane;
    lane = nullptr;
  }

  template <typename T>
  void ReplaceOwned(
    T*& lane,
    T* const nextLane
  ) noexcept
  {
    if (lane == nextLane) {
      return;
    }

    DeleteOwned(lane);
    lane = nextLane;
  }

  void FillDynamicQuadIndices(
    moho::CD3DIndexSheet* const indexSheet
  )
  {
    std::int16_t* const indices = indexSheet->Lock(0U, kDynamicIndexCount, true, false);
    if (indices == nullptr) {
      return;
    }

    std::int16_t* write = indices;
    for (std::uint16_t indexToken = 2; indexToken < kDynamicVertexLoopStop;
         indexToken = static_cast<std::uint16_t>(indexToken + 4)) {
      *(write + 0) = static_cast<std::int16_t>(indexToken - 2);
      *(write + 1) = static_cast<std::int16_t>(indexToken - 1);
      *(write + 2) = static_cast<std::int16_t>(indexToken + 0);
      *(write + 3) = static_cast<std::int16_t>(indexToken - 2);
      *(write + 4) = static_cast<std::int16_t>(indexToken + 0);
      *(write + 5) = static_cast<std::int16_t>(indexToken + 1);
      write += 6;
    }

    indexSheet->Unlock();
  }

  /**
   * Fixed-point scale of the 16-bit terrain height grid (1/128).
   */
  constexpr float kHeightWordScale = 0.0078125f;

  /**
   * Vertex colour of the dirty-terrain overlay quads (opaque white; the tint
   * comes from the batch texture). `mov ..., -1`.
   */
  constexpr std::uint32_t kDirtyRectVertexColor = 0xFFFFFFFFu;

  /**
   * Solid-colour batch texture the dirty-terrain overlay is drawn with:
   * half-transparent magenta (0x8000FFFF).
   */
  constexpr std::uint32_t kDirtyRectOverlayColor = 0x8000FFFFu;

  /**
   * Builds one corner vertex of a dirty-rectangle overlay quad: the grid position as-is, the terrain height sampled at
   * the clamped grid cell, and the caller's UV. The two agree for every in-range field.
   */
  [[nodiscard]] moho::CD3DPrimBatcher::Vertex MakeDirtyRectCornerVertex(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z,
    const float u,
    const float v
  ) noexcept
  {
    const std::int32_t sampleX = std::max(std::min(x, field.width - 1), 0);
    const std::int32_t sampleZ = std::max(std::min(z, field.height - 1), 0);

    moho::CD3DPrimBatcher::Vertex vertex{};
    vertex.mX = static_cast<float>(x);
    vertex.mY = static_cast<float>(field.data[(sampleZ * field.width) + sampleX]) * kHeightWordScale;
    vertex.mZ = static_cast<float>(z);
    vertex.mColor = kDirtyRectVertexColor;
    vertex.mU = u;
    vertex.mV = v;
    return vertex;
  }

  /**
   * Dirty-rectangle visibility predicate for the debug overlay: strict interior overlap with the camera footprint first
   * (which is `scfa::Rect2i::Overlaps` inlined verbatim, both positive-area guards included).
   */
  [[nodiscard]] bool DirtyRectVisibleInCameraFootprint(
    const scfa::Rect2i& cameraFootprint,
    const scfa::Rect2i& dirtyRect
  ) noexcept
  {
    if (cameraFootprint.Overlaps(dirtyRect)) {
      return true;
    }

    return dirtyRect.x0 >= cameraFootprint.x0 && cameraFootprint.x1 >= dirtyRect.x1 &&
      dirtyRect.z0 >= cameraFootprint.z0 && cameraFootprint.z1 >= dirtyRect.z1;
  }
} // namespace

namespace moho
{
  extern bool ren_Terrain;
  extern bool ren_Skirt;

  /**
   * Debug toggle read by `HighFidelityTerrain::DrawDirtyTerrain` as the single
   * gate on the dirty-rectangle overlay pass. The address lies in the zero-fill
   * tail of `.data` (raw size 0x60000 ends before it).
   *
   * Defined once in `moho/misc/RuntimeTuningGlobals.cpp` alongside the rest of
   * the `ren_*` toggle table; declared `extern` here (as
   * `MediumFidelityTerrain.cpp` already does for the same global) so the two
   * fidelity backends read the one object rather than each getting a private
   * copy.
   */
  extern bool ren_ShowDirtyTerrain;

  /**
   * The decal passes queue into `mDecalDrawCommands`
   * (`FastVectorN<TerrainDecalDrawCommand, 500>`, 0x10 + 500 * 0x18 == 0x2EF0)
   * and the splat pass copies each `CWldSplat`'s four vertices into
   * `mSplatVertices` (`FastVectorN<CWldSplat::SplatVertex, 10000>`), as low
   * fidelity does.
   */
  extern bool ren_Decals;
  extern bool ren_DecalOverDraw;
  extern bool ren_bicubicnormals;
  extern bool ren_glowingDecals;
  extern bool ren_ShowNormals;
  extern bool ren_GenerateMesh;

  /**
   * Added in our engine implementation: a frame whose only change is the decals keeps the
   * terrain mesh. Live.
   */
  bool ren_TerrainDecalRefresh = true;
  TConVar<bool> gTConVar_ren_TerrainDecalRefresh(
    "ren_TerrainDecalRefresh",
    "When the decals change but the view and the terrain's heights don't, the terrain mesh is kept and only the decals "
    "are added to it again (1); 0 makes the whole mesh again, as the original. The same mesh either way.",
    &ren_TerrainDecalRefresh
  );
  extern bool ren_ForceUpdateMinimapTerrain;
  extern bool ren_NormalDecals;
  extern bool ren_Splats;
  extern bool ren_IgnoreDecalLOD;
  extern int ren_DecalFidelity;
  extern float ren_DecalFadeFraction;

  /**
   * Initializes high-fidelity terrain runtime ownership lanes, shoreline
   * subobject, both inline patch-index vectors, and identity transform state.
   */
  HighFidelityTerrain::HighFidelityTerrain()
  {
    mTerrainTransform.orient_.w = 1.0f;
    mTerrainTransform.orient_.x = 0.0f;
    mTerrainTransform.orient_.y = 0.0f;
    mTerrainTransform.orient_.z = 0.0f;
    mTerrainTransform.pos_.x = 0.0f;
    mTerrainTransform.pos_.y = 0.0f;
    mTerrainTransform.pos_.z = 0.0f;
  }

  /**
   * Declared in the header because these statics are private to this
   * translation unit.
   */
  void ReleaseHighFidelityTerrainSharedResources() noexcept
  {
    DeleteOwned(sHighFidelityTextureBatcher);
    DeleteOwned(sHighFidelityWaterSurface);
    sHighFidelityNoiseFillTexture.reset();
    sHighFidelityCubicBlendLookupTexture.reset();
    sHighFidelityGridTexture.reset();
  }

  /**
   * Reports high fidelity. `IRenTerrain::Create` constructs this class when
   * `graphics_Fidelity` is 2.
   */
  bool HighFidelityTerrain::IsFidelity(
    const std::int32_t fidelity
  ) const
  {
    return fidelity == kHighTerrainFidelity;
  }

  /**
   * Binds the terrain resource, resets shared high-fidelity helper ownership
   * lanes, then dispatches initialization.
   */
  bool HighFidelityTerrain::Create(
    IWldTerrainRes* const terrainResource
  )
  {
    mTerrainResource = terrainResource;

    DeleteOwned(sHighFidelityWaterSurface);
    sHighFidelityNoiseFillTexture.reset();
    sHighFidelityCubicBlendLookupTexture.reset();
    DeleteOwned(sHighFidelityTextureBatcher);

    return Init();
  }

  /**
   * Releases shoreline/tessellator/render-sheet ownership and drops retained
   * decal-mask texture ownership.
   */
  void HighFidelityTerrain::Destroy()
  {
    mShoreline.Destroy();
    DeleteOwned(mTesselator);
    DeleteOwned(mTerrainVertexSheet);
    DeleteOwned(mTerrainIndexSheet);
    DeleteOwned(mDynamicVertexSheet);
    DeleteOwned(mDynamicIndexSheet);
    mDecalMask.reset();
  }

  /**
   * Rebuilds high-fidelity terrain sheets/tessellation, regenerates shoreline
   * cells, and lazily initializes shared terrain texture helpers.
   */
  bool ren_TerrainGpuBuffers = true;
  /**
   * Added in our engine implementation: see TerrainNormalsBlocks.h.
   */
  int ren_WeatherSnowRateNormals = 1;

  namespace
  {
    TConVar<bool> gTConVar_ren_TerrainGpuBuffers(
      "ren_TerrainGpuBuffers",
      "Direct3D 12 / Vulkan: the terrain's vertices and indices stay in GPU memory and upload only after a rebuild (1, "
      "the "
      "default), or are copied each frame (0). Read when a terrain is created.",
      &ren_TerrainGpuBuffers
    );

    TConVar<int> gTConVar_ren_WeatherSnowRateNormals(
      "ren_WeatherSnowRateNormals",
      "With ren_WeatherSnowRate at work: the ground's normals under the snow are worked out for the same pixel of each "
      "block of 2x2 as the snow: 1 on (default), 0 for every pixel.",
      &ren_WeatherSnowRateNormals
    );

    /**
     * Which pixel of a block the ground's normals are worked out for (TerrainNormalsBlocks.h).
     */
    ShaderVar& NormalsPlace()
    {
      static ShaderVar sPlace;
      static const bool sRegistered = [] {
        RegisterShaderVar("ScfaNormalsPlace", &sPlace, "terrain");
        return true;
      }();
      (void)sRegistered;
      return sPlace;
    }
  } // namespace

  bool HighFidelityTerrain::Init()
  {
    if (mTerrainResource == nullptr) {
      return false;
    }

    CHeightField* const heightField = mTerrainResource->mMap->mHeightField.get();
    ReplaceOwned(mTesselator, new CTesselator(heightField));

    mShoreline.Generate(mTerrainResource);

    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();

    CD3DVertexFormat* const terrainVertexFormat = resources->GetVertexFormat(10);
    // Changed in our engine implementation (ren_TerrainGpuBuffers): upload memory is recycled, so a
    // dynamic sheet is copied again each frame though the mesh rarely changes. In GPU memory it uploads
    // only after a rebuild.
    const scfa::gal::DeviceApi deviceApi = scfa::gal::Device::GetInstance()->GetDeviceContext()->mDeviceType;
    const bool gpuSheets = ren_TerrainGpuBuffers &&
      (deviceApi == scfa::gal::DeviceApi::Direct3D12 || deviceApi == scfa::gal::DeviceApi::Vulkan);
    mTerrainSheetState = gpuSheets ? 3u : 0u;
    ReplaceOwned(mTerrainVertexSheet, resources->NewVertexSheet(gpuSheets ? 0U : 1U, 0xFFFF, terrainVertexFormat));
    ReplaceOwned(mTerrainIndexSheet, resources->CreateIndexSheet(!gpuSheets, kInitialTerrainIndexCapacity));
    // Added in our engine implementation: this frame's draws read only what
    // UpdateRenderContext locks and writes.
    {
      scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
      ID3DVertexStream::BufferHandle vertexBuffer;
      if (mTerrainVertexSheet->GetVertStream(0U)->GetBuffer(vertexBuffer) && vertexBuffer) {
        galDevice->CopyLockedRangeOnly(*vertexBuffer);
      }
      MarkTerrainIndexSheetLockedRangeOnly(mTerrainIndexSheet);
    }

    CD3DVertexFormat* const dynamicVertexFormat = resources->GetVertexFormat(4);
    ReplaceOwned(mDynamicVertexSheet, resources->NewVertexSheet(1U, 10000, dynamicVertexFormat));
    ReplaceOwned(mDynamicIndexSheet, resources->CreateIndexSheet(false, static_cast<int>(kDynamicIndexCount)));
    FillDynamicQuadIndices(mDynamicIndexSheet);

    if (sHighFidelityWaterSurface == nullptr) {
      ReplaceOwned(sHighFidelityWaterSurface, CreateWaterFidelity(mTerrainResource));
    }

    const CHeightField* const heightFieldRuntime = mTerrainResource->mMap->mHeightField.get();
    const int widthMinusOne = heightFieldRuntime->width - 1;
    const int heightMinusOne = heightFieldRuntime->height - 1;
    const int quarterWidth = (widthMinusOne / 2) / 2;
    const int quarterHeight = (heightMinusOne / 2) / 2;

    if (!sHighFidelityNoiseFillTexture) {
      (void)resources->NewDynamicTextureSheet(
        sHighFidelityNoiseFillTexture, quarterWidth, quarterHeight, kNoiseFillTextureFormat
      );

      (void)resources->FillDynamicTexture(kNoiseFillName, kNoiseFillShaderSource, sHighFidelityNoiseFillTexture);
    }

    if (!sHighFidelityCubicBlendLookupTexture) {
      sHighFidelityCubicBlendLookupTexture = CreateTerrainCubicBlendLookupTextureTransient();
    }

    if (sHighFidelityTextureBatcher == nullptr) {
      sHighFidelityTextureBatcher = REN_NewSplatTextureBatcher();
    }

    if (!sHighFidelityGridTexture) {
      resources->GetTexture(sHighFidelityGridTexture, "/textures/engine/gridtest.dds", 0, true);
    }

    return true;
  }

  /**
   * Binds terrain shader texture lanes from world stratum material + water map, updates terrain-scale and viewport
   * normalization constants, and forwards the optional terrain-normal map texture handle for terrain normal passes.
   */
  void HighFidelityTerrain::LoadShaderVars(
    const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture
  )
  {
    auto& shaderVars = GetTerrainShaderVars();

    auto* const terrainRes = mTerrainResource;
    StratumMaterial& strata = terrainRes->GetStratumMaterial();
    strata.SetSizeTo(terrainRes);

    BindTextureShaderVar(shaderVars.skirtTexture, std::static_pointer_cast<ID3DTextureSheet>(sHighFidelityGridTexture));
    BindTextureShaderVar(shaderVars.utilityTextureA, strata.mStratumMask0);
    BindTextureShaderVar(shaderVars.utilityTextureB, strata.mStratumMask1);
    // Added in our engine implementation (water bodies): the water map, or the level map of the patched terrain
    // effect on a map with bodies
    water::BindTerrainWaterMap(*terrainRes, shaderVars.utilityTextureC);

    BindTextureShaderVar(shaderVars.lowerAlbedoTexture, strata.mLowerAlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum0AlbedoTexture, strata.mStratum0AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum1AlbedoTexture, strata.mStratum1AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum2AlbedoTexture, strata.mStratum2AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum3AlbedoTexture, strata.mStratum3AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum4AlbedoTexture, strata.mStratum4AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum5AlbedoTexture, strata.mStratum5AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum6AlbedoTexture, strata.mStratum6AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum7AlbedoTexture, strata.mStratum7AlbedoTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.upperAlbedoTexture, strata.mUpperAlbedoTexture.mTextureSheet);

    BindTextureShaderVar(shaderVars.lowerNormalTexture, strata.mLowerNormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum0NormalTexture, strata.mStratum0NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum1NormalTexture, strata.mStratum1NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum2NormalTexture, strata.mStratum2NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum3NormalTexture, strata.mStratum3NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum4NormalTexture, strata.mStratum4NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum5NormalTexture, strata.mStratum5NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum6NormalTexture, strata.mStratum6NormalTexture.mTextureSheet);
    BindTextureShaderVar(shaderVars.stratum7NormalTexture, strata.mStratum7NormalTexture.mTextureSheet);

    SetShaderVarMem(shaderVars.lowerAlbedoTile, 4U, &strata.mLowerAlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum0AlbedoTile, 4U, &strata.mStratum0AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum1AlbedoTile, 4U, &strata.mStratum1AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum2AlbedoTile, 4U, &strata.mStratum2AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum3AlbedoTile, 4U, &strata.mStratum3AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum4AlbedoTile, 4U, &strata.mStratum4AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum5AlbedoTile, 4U, &strata.mStratum5AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum6AlbedoTile, 4U, &strata.mStratum6AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum7AlbedoTile, 4U, &strata.mStratum7AlbedoTexture.mScaleX);
    SetShaderVarMem(shaderVars.upperAlbedoTile, 4U, &strata.mUpperAlbedoTexture.mScaleX);

    SetShaderVarMem(shaderVars.lowerNormalTile, 4U, &strata.mLowerNormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum0NormalTile, 4U, &strata.mStratum0NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum1NormalTile, 4U, &strata.mStratum1NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum2NormalTile, 4U, &strata.mStratum2NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum3NormalTile, 4U, &strata.mStratum3NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum4NormalTile, 4U, &strata.mStratum4NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum5NormalTile, 4U, &strata.mStratum5NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum6NormalTile, 4U, &strata.mStratum6NormalTexture.mScaleX);
    SetShaderVarMem(shaderVars.stratum7NormalTile, 4U, &strata.mStratum7NormalTexture.mScaleX);
    TERRAIN_SetTessellationLayers(strata); // Added in our engine implementation (ren_TerrainTessellation)

    shaderVars.normalTexture.SetRenderTargetTexture(terrainNormalTexture);

    const CHeightField* const heightField = REN_GetTerrainRes()->mMap->mHeightField.get();

    const float terrainScale[4] = {
      1.0f / static_cast<float>(heightField->width - 1), 1.0f / static_cast<float>(heightField->height - 1), 0.0f, 1.0f
    };
    SetShaderVarMem(shaderVars.terrainScale, 4U, terrainScale);

    CD3DDevice* const device = D3D_GetDevice();
    (void)device->GetHeadWidth(0U);
    (void)device->GetHeadHeight(0U);

    const float inverseViewportWidth = 1.0f / static_cast<float>(mViewportRenderWidth);
    const float inverseViewportHeight = 1.0f / static_cast<float>(mViewportRenderHeight);
    const float viewportWidthNdc = static_cast<float>(mViewportWidth) * inverseViewportWidth;
    const float viewportHeightNdc = static_cast<float>(mViewportHeight) * inverseViewportHeight;

    const float viewportScale[2] = {viewportWidthNdc * 0.5f, viewportHeightNdc * -0.5f};

    const float viewportOffset[2] = {
      (viewportWidthNdc * 0.5f) + (static_cast<float>(mViewportOriginX) * inverseViewportWidth) +
        (inverseViewportWidth * 0.5f),
      (inverseViewportHeight * 0.5f) +
        ((static_cast<float>(mViewportOriginY) * inverseViewportHeight) + (viewportHeightNdc * 0.5f))
    };

    SetShaderVarMem(shaderVars.viewportScale, 2U, viewportScale);
    SetShaderVarMem(shaderVars.viewportOffset, 2U, viewportOffset);
  }

  /**
   * Selects the `terrain` effect and binds every terrain-lighting shader var for one pass. Camera lanes come from
   * `mCamera`: view, projection, the half-angle between the sun direction and the camera forward axis.
   */
  void HighFidelityTerrain::LoadTerrainLighting(
    Shadow* const shadowContext
  )
  {
    auto& shaderVars = GetTerrainShaderVars();

    D3D_GetDevice()->SelectFxFile("terrain");

    const GeomCamera3& camera = *mCamera;

    if (shaderVars.viewMatrix.Exists()) {
      shaderVars.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (shaderVars.projMatrix.Exists()) {
      shaderVars.projMatrix.SetMatrix4x4(&camera.projection);
    }

    auto* const terrainRes = mTerrainResource;

    const float lightingMultiplier = terrainRes->GetLightingMultiplier();
    if (shaderVars.lightingMultiplier.Exists()) {
      shaderVars.lightingMultiplier.SetFloat(lightingMultiplier);
    }

    const moho::math::Vector3f sunDirection = terrainRes->GetSunDirection();
    SetShaderVarMem(shaderVars.sunDirection, 3U, &sunDirection.x);

    const moho::math::Vector3f sunAmbience = terrainRes->GetSunAmbience();
    SetShaderVarMem(shaderVars.sunAmbience, 3U, &sunAmbience.x);

    const moho::math::Vector3f sunColor = terrainRes->GetSunColor();
    SetShaderVarMem(shaderVars.sunColor, 3U, &sunColor.x);

    // Half-angle vector: normalize(sunDirection + inverseView.r[2]).
    const Vector4f& cameraBasisZ = camera.inverseView.r[2];
    float halfAngle[3] = {
      sunDirection.x + cameraBasisZ.x, sunDirection.y + cameraBasisZ.y, sunDirection.z + cameraBasisZ.z
    };
    const float halfAngleLength =
      std::sqrt((halfAngle[0] * halfAngle[0]) + (halfAngle[1] * halfAngle[1]) + (halfAngle[2] * halfAngle[2]));
    if (halfAngleLength > 0.0f) {
      const float inverseLength = 1.0f / halfAngleLength;
      halfAngle[0] *= inverseLength;
      halfAngle[1] *= inverseLength;
      halfAngle[2] *= inverseLength;
    } else {
      halfAngle[0] = 0.0f;
      halfAngle[1] = 0.0f;
      halfAngle[2] = 0.0f;
    }
    SetShaderVarMem(shaderVars.halfAngle, 3U, halfAngle);

    // Camera forward direction: -inverseView.r[2].
    const float cameraDirection[3] = {-cameraBasisZ.x, -cameraBasisZ.y, -cameraBasisZ.z};
    SetShaderVarMem(shaderVars.cameraDirection, 3U, cameraDirection);

    // Camera world position: inverseView.r[3] (translation row).
    const Vector4f& cameraTranslation = camera.inverseView.r[3];
    const float cameraPosition[3] = {cameraTranslation.x, cameraTranslation.y, cameraTranslation.z};
    SetShaderVarMem(shaderVars.cameraPosition, 3U, cameraPosition);

    const Vector4f specularColor = terrainRes->GetSpecularColor();
    SetShaderVarMem(shaderVars.specularColor, 4U, &specularColor.x);

    const moho::math::Vector3f shadowFillColor = terrainRes->GetShadowFillColor();
    SetShaderVarMem(shaderVars.shadowFillColor, 3U, &shadowFillColor.x);

    if (shadowContext != nullptr) {
      // FAF: also on while the terrain takes the light field's sun shadow (ren_DynLightsTerrainSunShadow; the shadow
      // map is then cleared to lit when it has no casters)
      const std::uint32_t shadowsEnabledBlob =
        (shadowContext->mShadowCameraValid ||
         (lights::TerrainSunShadowActive() && shadowContext->GetShadowTexture() != nullptr))
        ? 1U
        : 0U;
      SetShaderVarPtr(shaderVars.shadowsEnabled, &shadowsEnabledBlob, 4U);

      if (shaderVars.shadowMatrix.Exists()) {
        shaderVars.shadowMatrix.SetMatrix4x4(&shadowContext->mCamera.viewProjection);
      }

      const std::shared_ptr<CD3DRenderTarget> shadowTexture = shadowContext->GetShadowTexture();
      shaderVars.shadowTexture.SetRenderTargetTexture(shadowTexture);

    } else {
      BindTerrainWithoutShadows(shaderVars);
    }

    shaderVars.noiseTexture.GetTexture(sHighFidelityNoiseFillTexture);
    shaderVars.decalMaskTexture.GetTexture(mDecalMask);
    shaderVars.biCubicLookup.GetTexture(sHighFidelityCubicBlendLookupTexture);
  }

  /**
   * Primary vtable slot 5 (TerrainCommon slot 5). Per-frame render-context update; see the header declaration for the
   * full behavioral summary.
   */
  void HighFidelityTerrain::UpdateRenderContext(
    const std::int32_t gameTick,
    const float deltaSeconds,
    GeomCamera3* const camera,
    const std::int32_t* const viewportBlock,
    const bool minimapPass,
    const std::int32_t forceRegenerate
  )
  {
    if (mTerrainResource == nullptr) {
      return;
    }

    // Added in our engine implementation (water bodies): the session installs the bodies after
    // this terrain was created, so the shoreline is generated again when the map's bodies are not
    // the ones it has.
    static std::uint32_t sShorelineWaterBodies = 0;
    const std::uint32_t waterBodies = WaterBodiesGeneration(*mTerrainResource->mMap);
    if (forceRegenerate != 0 || waterBodies != sShorelineWaterBodies) {
      mShoreline.Generate(mTerrainResource);
      sShorelineWaterBodies = waterBodies;
    }

    mCamera = camera;
    mViewportOriginX = viewportBlock[0];
    mViewportOriginY = viewportBlock[1];
    mViewportWidth = viewportBlock[2];
    mViewportHeight = viewportBlock[3];
    mViewportRenderWidth = viewportBlock[4];
    mViewportRenderHeight = viewportBlock[5];

    auto* const terrainRes = mTerrainResource;

    // Added in our engine implementation: in edit mode only when the heights moved
    // (TerrainHeightsMoved), not every frame.
    bool dirty = terrainRes->IsInEditMode() && TerrainHeightsMoved(this);
    if (!dirty) {
      dirty = mCamera->tranform.Compare(mTerrainTransform) || mTesselator->ShadowGroundChanged() ||
        mTesselator->DetailChanged();
    }

    if (!minimapPass || ren_ForceUpdateMinimapTerrain || dirty) {
      mTerrainTransform = mCamera->tranform;

      bool decalsDirty = false;
      if (!minimapPass) {
        auto* const decalManager = static_cast<CDecalManager*>(terrainRes->GetDecalManager());
        decalsDirty = decalManager->HasPendingChanges();
      }

      mShoreline.Update(*mCamera);

      const bool rebuildMesh = ren_GenerateMesh && (dirty || decalsDirty);
      if (rebuildMesh) {
        // Added in our engine implementation (ren_TerrainDecalRefresh): when only the decals changed (the view and
        // the heights are the ones the mesh was made for), the terrain mesh is kept and only the decals are added
        // to it again.
        const std::uint64_t heightsRevision = HeightFieldRevision(terrainRes->GetHeightField());
        const bool keepMesh = ren_TerrainDecalRefresh && !dirty && mTesselator->ReturnToTerrainEnd(heightsRevision);
        if (!keepMesh) {
          mTesselator->Rebuild(mCamera, terrainRes);
          if (ren_TerrainDecalRefresh) {
            mTesselator->MarkTerrainEnd(heightsRevision);
          }
        }

        if (shaderVarTerrainHeightScale.Exists()) {
          shaderVarTerrainHeightScale.SetFloat(mTesselator->GetHeightScale());
        }
        if (shaderVarTerrainTime.Exists()) {
          shaderVarTerrainTime.SetFloat(static_cast<float>(gameTick) + deltaSeconds);
        }

        mSkirtStartIndex = static_cast<std::uint32_t>(mTesselator->GetSkirtIndexStart());
        mSurfaceEndVertex = static_cast<std::uint32_t>(mTesselator->GetSkirtVertexStart() - 1);
        mSkirtEndIndex = static_cast<std::uint32_t>(mTesselator->GetCollisionIndexCount());
        mSkirtEndVertex = mTesselator->GetRectCacheCount() - 1;

        mSkirtBaseVertex = std::numeric_limits<std::int32_t>::max();
        const std::uint16_t* const collisionIndexData = mTesselator->GetCollisionIndexData();
        for (std::uint32_t i = mSkirtStartIndex; i < mSkirtEndIndex; ++i) {
          mSkirtBaseVertex = std::min(mSkirtBaseVertex, static_cast<std::int32_t>(collisionIndexData[i]));
        }

        mDecalDrawCommands.ResetStorageToInline();

        if (!minimapPass && ren_Decals) {
          auto* const decalManager = static_cast<CDecalManager*>(terrainRes->GetDecalManager());

          scfa::fastvector<CWldTerrainDecal*> visibleDecals;
          (void)decalManager->EntitiesInView(mCamera, visibleDecals, ren_IgnoreDecalLOD);
          const float lodAreaThreshold = decalManager->GetLodThreshold(ren_DecalFidelity);

          static StatItem* sEngineStatRenderFlatDecals = nullptr;
          static StatItem* sEngineStatRenderDecals = nullptr;

          auto& decalCommands = mDecalDrawCommands;

          for (CWldTerrainDecal* const decal : visibleDecals) {

            if (
              !ren_NormalDecals &&
              (decal->mType == WldTerrainDecalType_NormalsAlpha || decal->mType == WldTerrainDecalType_Normals)
            ) {
              continue;
            }
            // Fidelity 0 always passes: the LOD-area threshold only gates
            // decals with fidelity != 0.
            if (decal->mFidelity != 0 && lodAreaThreshold > (decal->mScale.z * decal->mScale.x)) {
              continue;
            }

            const float midX = (decal->mBoundsMaxX + decal->mBoundsMinX) * 0.5f;
            const float midZ = (decal->mBoundsMaxZ + decal->mBoundsMinZ) * 0.5f;

            auto* const heightField = mTerrainResource->mMap->mHeightField.get();
            const float elevation = heightField->GetElevation(midX, midZ);

            const Vector4f& row1 = mCamera->viewport.r[1];
            const float worldDistance = (midZ * row1.z) + (elevation * row1.y) + (midX * row1.x) + row1.w;

            float alpha;
            if (ren_IgnoreDecalLOD) {
              alpha = 1.0f;
            } else {
              alpha = decal->GetLODAlpha(worldDistance) * decal->mCurrentAlpha;
              if (alpha < kMinDecalAlpha) {
                continue;
              }
            }

            CWldTerrainDecal::Quad flatnessQuad{};
            const bool isFlat = decal->ComputeFlatness(flatnessQuad);

            TerrainDecalDrawCommand command{};
            command.alpha = alpha;
            command.decal = decal;

            if (isFlat) {
              std::uint32_t addedIndexCount = 0;
              (void)mTesselator->EmitCollisionQuad(
                static_cast<const moho::math::Vector3f*>(&flatnessQuad.mCorner0),
                &command.startIndex,
                &addedIndexCount,
                &command.startVertex,
                &command.endVertex
              );
              command.indexCount = static_cast<std::int32_t>(addedIndexCount);

              if (TerrainIndexRangeFits(command.startIndex, command.indexCount)) {
                decalCommands.PushBack(command);

                if (sEngineStatRenderFlatDecals == nullptr) {
                  EngineStats* const engineStats = GetEngineStats();
                  sEngineStatRenderFlatDecals = engineStats->GetItem("Render_FlatDecals", true);
                  (void)sEngineStatRenderFlatDecals->Release(0);
                }
                sEngineStatRenderFlatDecals->AddPrimaryBits(1);
              }
            } else {
              std::int32_t baselineIndexCount = 0;
              std::uint32_t addedIndexCount = 0;
              std::int32_t minRectIndex = 0;
              std::int32_t maxRectIndex = 0;
              (void)mTesselator->CollectClippedCollisionIndicesInRect(
                FloorToInt(decal->mBoundsMinX),
                FloorToInt(decal->mBoundsMinZ),
                FloorToInt(decal->mBoundsMaxX),
                FloorToInt(decal->mBoundsMaxZ),
                &baselineIndexCount,
                &addedIndexCount,
                &minRectIndex,
                &maxRectIndex
              );
              addedIndexCount = mTesselator->DropTrianglesOutsideDecal(
                baselineIndexCount, decal->mTexMatrix, decal->mType == WldTerrainDecalType_WaterAlbedo
              );
              if (addedIndexCount == 0U) {
                continue;
              }

              if (TerrainIndexRangeFits(baselineIndexCount, static_cast<std::int32_t>(addedIndexCount))) {
                command.startIndex = baselineIndexCount;
                command.indexCount = static_cast<std::int32_t>(addedIndexCount);
                command.startVertex = minRectIndex;
                command.endVertex = maxRectIndex;
                decalCommands.PushBack(command);

                if (sEngineStatRenderDecals == nullptr) {
                  EngineStats* const engineStats = GetEngineStats();
                  sEngineStatRenderDecals = engineStats->GetItem("Render_Decals", true);
                  (void)sEngineStatRenderDecals->Release(0);
                }
                sEngineStatRenderDecals->AddPrimaryBits(1);
              }
            }
          }
        }
      }

      auto splatOutputBudget = PrepareSplatOutput(mSplatVertices, ren_SplatBudgetTier);

      if (!minimapPass && ren_Splats) {
        auto* const decalManager = static_cast<CDecalManager*>(terrainRes->GetDecalManager());

        scfa::fastvector<CWldTerrainDecal*> visibleSplats;
        (void)decalManager->PropsInView(mCamera, visibleSplats, ren_IgnoreDecalLOD);

        auto& splatVertices = mSplatVertices;

        // Fixed in our engine implementation (ren_SplatAtlasFix): when the atlas has no room for a
        // splat, it is cleared and the walk runs once more, so only this frame's textures hold
        // places.
        for (bool mayRestart = true;; mayRestart = false) {
          bool restart = false;
          std::size_t splatBudget = 0;
          for (CWldTerrainDecal* const decalEntry : visibleSplats) {
            auto* const splat = static_cast<CWldSplat*>(decalEntry);

            const CWldSplat::SplatVertex& firstVertex = splat->mSplatVertices[0];
            const Vector4f& row1 = mCamera->viewport.r[1];
            const float worldDistance = (firstVertex.mPosition.z * row1.z) + (firstVertex.mPosition.y * row1.y) +
              (firstVertex.mPosition.x * row1.x) + row1.w;

            if (worldDistance > splat->mCutoffLOD) {
              continue;
            }
            if (
              splatBudget++ >= splatOutputBudget.available && !TryGrowSplatOutput(mSplatVertices, splatOutputBudget)
            ) {
              break;
            }

            float fadeAlpha;
            if (splat->mNearCutoff <= 0.0f) {
              const float farFadeStart = splat->mCutoffLOD * ren_DecalFadeFraction;
              const float clampedDistance = std::min(worldDistance, splat->mCutoffLOD);
              const float fadeFloor = std::max(farFadeStart, std::min(clampedDistance, farFadeStart));
              fadeAlpha = 1.0f - ((clampedDistance - fadeFloor) / (splat->mCutoffLOD - fadeFloor));
            } else {
              const float nearFadeStart = splat->mNearCutoff * ren_DecalFadeFraction;
              const float clampedDistance = std::min(worldDistance, splat->mNearCutoff);
              const float fadeCeiling = std::max(clampedDistance, nearFadeStart);
              fadeAlpha = (fadeCeiling - nearFadeStart) / (splat->mNearCutoff - nearFadeStart);
            }
            const float bakedAlpha = fadeAlpha * splat->mCurrentAlpha;

            const CWldSplat::AtlasMiss atlas =
              splat->OnAtlasResult(splat->UpdateBatchTexture(sHighFidelityTextureBatcher), mayRestart);
            if (atlas == CWldSplat::AtlasMiss::Restart) {
              restart = true;
              break;
            }
            splat->UpdateVertices();
            if (atlas == CWldSplat::AtlasMiss::Skip) {
              continue;
            }

            const std::size_t countBeforeAppend = splatVertices.Size();
            for (const CWldSplat::SplatVertex& sourceVertex : splat->mSplatVertices) {
              splatVertices.PushBack(sourceVertex);
            }

            for (std::size_t v = countBeforeAppend; v < splatVertices.Size(); ++v) {
              splatVertices[v].mAlpha = bakedAlpha;
            }
          }
          if (!restart) {
            break;
          }
          REN_ResetSplatTextureBatcher(sHighFidelityTextureBatcher);
          // Rebuild every UV after the atlas reset, retaining capacity and the
          // per-view budget so restart does not bypass guarded growth.
          splatVertices.Clear();
        }
      }

      const std::int32_t rectCacheCount = mTesselator->GetRectCacheCount();
      const std::int32_t collisionIndexCount = mTesselator->GetCollisionIndexCount();

      // GPU sheets keep their contents until the mesh is rebuilt; decals are appended in that rebuild too.
      const bool uploadMesh = (mTerrainSheetState == 0u) || rebuildMesh || (mTerrainSheetState & 2u) != 0u;
      if (uploadMesh) {
        mTerrainSheetState &= ~2u;
      }

      if (uploadMesh && rectCacheCount > 0) {
        void* const lockedVertices = mTerrainVertexSheet->GetVertStream(0U)->Lock(0, rectCacheCount, false, true);
        // Raw GPU upload: tessellator rect blob into the locked stream.
        std::copy_n(mTesselator->GetRectCacheData(), rectCacheCount, static_cast<CTesselator::Rect16*>(lockedVertices));
        mTerrainVertexSheet->GetVertStream(0U)->Unlock();
      }

      if (uploadMesh) {
        (void)UploadTerrainIndices(mTerrainIndexSheet, mTesselator->GetCollisionIndexData(), collisionIndexCount);
      }
    }
  }

  /**
   * Draws the normal-mapped terrain decals. Walks the decal command lane once, drawing every `Normals` and
   * `NormalsAlpha` command, and re-selects the technique only when the run switches between the two types.
   */
  void HighFidelityTerrain::OverDrawDecals(
    const std::int32_t gameTick,
    const float deltaSeconds
  )
  {
    if (!ren_Decals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    D3D_GetDevice()->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : "TDecalsNormals");

    const GeomCamera3& camera = *mCamera;

    // Every render-state bind + indexed draw for one decal command. Shared by
    // both the normals run and the alpha run.
    const auto drawDecalCommand = [&](const TerrainDecalDrawCommand& command) {
      CWldTerrainDecal& decal = *command.decal;

      if (shaderVars.viewMatrix.Exists()) {
        shaderVars.viewMatrix.SetMatrix4x4(&camera.view);
      }
      if (shaderVars.projMatrix.Exists()) {
        shaderVars.projMatrix.SetMatrix4x4(&camera.projection);
      }
      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }
      if (shaderVars.tangentMatrix.Exists()) {
        shaderVars.tangentMatrix.SetMatrix4x4(&decal.mTangentMatrix);
      }
      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      // GetTexture(slot, phaseOffset, frameSeed): the float is the frame delta
      // and the int seed is the game tick, which is the only type-consistent
      // reading of the two values the caller threads through.
      const std::shared_ptr<ID3DTextureSheet> texture = decal.GetTexture(0, deltaSeconds, gameTick);
      shaderVars.decalNormalTexture.GetTexture(texture);

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    };

    bool alphaTechniqueActive = false;
    const auto& decalCommands = mDecalDrawCommands;

    for (const TerrainDecalDrawCommand& command : decalCommands) {
      const EWldTerrainDecalType type = command.decal->mType;

      if (type == WldTerrainDecalType_NormalsAlpha) {
        if (!alphaTechniqueActive) {
          alphaTechniqueActive = true;
          D3D_GetDevice()->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : "TDecalsNormalsAlpha");
        }
        drawDecalCommand(command);
        continue;
      }

      if (type == WldTerrainDecalType_Normals) {
        if (alphaTechniqueActive) {
          alphaTechniqueActive = false;
          D3D_GetDevice()->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : "TDecalsNormals");
        }
        drawDecalCommand(command);
      }
    }
  }

  /**
   * Primary vtable slot 9. Fills the off-screen terrain-normal buffer that `WRenViewport::TransformTerrainNormals`
   * samples one call later for its `TCreateBasis` pass.
   */
  void HighFidelityTerrain::DrawTerrainNormal(
    const std::int32_t gameTick,
    const float deltaSeconds
  )
  {
    if (!ren_Terrain) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();
    auto* const terrainRes = mTerrainResource;

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("terrain");

    // The technique name is an annotation on the stratum material's shader
    // rather than a literal, so a map can override the normal pass.
    CD3DEffect* const effect = device->GetCurEffect();
    const fa::string technique = effect->GetStringAnnotation(
      terrainRes->GetStratumMaterial().mShaderName, fa::string{"normals"}, fa::string{"TTerrainNormals"}
    );
    device->SelectTechnique(technique.c_str());

    LoadTerrainLighting(nullptr);
    LoadShaderVars({});
    {
      const scfa::gal::RenderProfileScope profileTriangles("TNormalsGround"); // render profile: the ground's normals
      // Added in our engine implementation (ren_WeatherSnowRateNormals): under the snow a normal for the pixel of each
      // block whose snow is worked out.
      std::optional<ShadingRateScope> coarse;
      if (
        ShaderVar& place = NormalsPlace(); ren_WeatherSnowRateNormals != 0 &&
        terrain::NormalsTechniqueTakesBlocks(technique.c_str()) && place.Exists() && SnowInBlocks()
      ) {
        const snowblocks::Place pixel = ShadingRate::Get().SnowPlace();
        const float from[] = {snowblocks::FromMiddle(pixel.x), snowblocks::FromMiddle(pixel.y), 0.0f, 0.0f};
        place.mEffectVariable->SetFloatArray(4U, from);
        coarse.emplace(true);
      }
      DrawTriangles();
    }
    if (!ren_DecalOverDraw) {
      const scfa::gal::RenderProfileScope profileDecals("TNormalsDecals"); // render profile: normal decals
      OverDrawDecals(gameTick, deltaSeconds);
    }

    // render profile: the heightmap normals, one draw per normal-map tile
    const scfa::gal::RenderProfileScope profileTiles("TNormalsTiles");
    device->SelectTechnique(ren_bicubicnormals ? "TTerrainBasisBiCubic" : "TTerrainBasis");

    // frame.fx's BasisPS reads all four channels of the normals target: raw.xy
    // is the screen normal, written by the TTerrainNormals pass above, and
    // raw.zw is the heightmap normal, written only by the tile loop below. A
    // zero count here leaves B/A at zero and BasisPS reconstructs
    // baseNormal.y = sqrt(1 - x*x - z*z) from them, shading terrain near-black.
    // The count is zero until IWldTerrainRes::Finalize has run; WRenViewport::
    // Render dispatches that on the first frame after a map load.
    const std::int32_t normalMapCount = terrainRes->GetNormalMapCount();

    for (std::int32_t tile = 0; tile < normalMapCount; ++tile) {
      const SNormalMapInfo info = terrainRes->GetNormalMapInfo(tile);

      shaderVars.utilityTextureA.GetTexture(info.mTexture);

      SetShaderVarMem(shaderVars.normalMapScale, 4U, &info.mXResolution);
      SetShaderVarMem(shaderVars.normalMapOffset, 4U, &info.mOffsetScaleX);

      const float basisEX[2] = {1.0F / info.mWidth, 0.0F};
      SetShaderVarMem(shaderVars.normalBasisEX, 2U, basisEX);
      const float basisEY[2] = {0.0F, 1.0F / info.mHeight};
      SetShaderVarMem(shaderVars.normalBasisEY, 2U, basisEY);
      SetShaderVarMem(shaderVars.normalBasisSizeSource, 2U, &info.mWidth);

      const std::int32_t querySize = (static_cast<std::int32_t>(info.mWidth) < static_cast<std::int32_t>(info.mHeight))
        ? static_cast<std::int32_t>(info.mHeight)
        : static_cast<std::int32_t>(info.mWidth);

      std::int32_t rangeStart = 0;
      std::uint32_t rangeCount = 0;
      std::int32_t minValue = 0;
      std::int32_t maxValue = 0;
      (void)mTesselator->Tesselate(
        static_cast<std::int32_t>(info.mTileOriginX),
        static_cast<std::int32_t>(info.mTileOriginY),
        querySize,
        &rangeStart,
        &rangeCount,
        &minValue,
        &maxValue
      );

      DrawTerrainIndexedRange(
        mTerrainVertexSheet, mTerrainIndexSheet, rangeStart, static_cast<std::int32_t>(rangeCount), minValue, maxValue
      );
    }
  }

  /**
   * Draws every queued decal command whose type equals `decalType`, under the caller's technique (or `TDecalOverDraw`
   * when `ren_DecalOverDraw` is set), binding each decal's texture matrix, albedo + specular sheets and alpha.
   */
  void HighFidelityTerrain::DrawDecalPass(
    const std::int32_t gameTick,
    const float deltaSeconds,
    const std::int32_t decalType,
    const char* const techniqueName
  )
  {
    if (!ren_Decals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    D3D_GetDevice()->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : techniqueName);

    const auto& decalCommands = mDecalDrawCommands;
    for (const TerrainDecalDrawCommand& command : decalCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (std::to_underlying(decal.mType) != decalType) {
        continue;
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      const std::shared_ptr<ID3DTextureSheet> albedoSheet = decal.GetTexture(0, deltaSeconds, gameTick);
      const std::shared_ptr<ID3DTextureSheet> specSheet = decal.GetTexture(1, deltaSeconds, gameTick);
      shaderVars.decalAlbedoTexture.GetTexture(albedoSheet);
      shaderVars.decalSpecTexture.GetTexture(specSheet);

      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    }
  }

  /**
   * Copies the whole splat vertex lane into the dynamic vertex sheet's stream and draws it as one `TSplats` quad list
   * against the texture batcher's composite texture. Four vertices per quad, six indices per quad.
   */
  void HighFidelityTerrain::DrawSplatComposite()
  {
    const auto& splatVertices = mSplatVertices;
    const std::size_t splatVertexCount = splatVertices.size();
    if (splatVertexCount == 0) {
      return;
    }

    // Keep the original single-draw path for ordinary views. Only overflow
    // uses pass-major chunks, so every existing sheet/index stays in bounds.
    if (splatVertexCount > 10000U) {
      D3D_GetDevice()->SelectTechnique("TSplats");
      GetTerrainShaderVars().decalAlbedoTexture.GetTexture(sHighFidelityTextureBatcher->GetCompositeTexture());
      DrawSplatChunksPassMajor(
        D3D_GetDevice(), mDynamicVertexSheet, mDynamicIndexSheet, mSplatVertices.data(), splatVertexCount, 2500
      );
      return;
    }

    void* const lockedVertices =
      mDynamicVertexSheet->GetVertStream(0U)->Lock(0, static_cast<std::int32_t>(splatVertexCount), false, true);
    std::copy_n(splatVertices.data(), splatVertexCount, static_cast<CWldSplat::SplatVertex*>(lockedVertices));
    mDynamicVertexSheet->GetVertStream(0U)->Unlock();

    D3D_GetDevice()->SelectTechnique("TSplats");

    auto& shaderVars = GetTerrainShaderVars();
    shaderVars.decalAlbedoTexture.GetTexture(sHighFidelityTextureBatcher->GetCompositeTexture());

    std::int32_t primitiveType = kTriangleListPrimitiveToken;

    SD3DIndexRange indexView{};
    indexView.sheet = mDynamicIndexSheet;
    indexView.startIndex = 0;
    indexView.indexCount = 6 * (static_cast<std::int32_t>(splatVertexCount) / 4);

    SD3DVertexRange vertexView{};
    vertexView.sheet = mDynamicVertexSheet;
    vertexView.startVertex = 0;
    vertexView.baseVertex = 0;
    vertexView.endVertex = static_cast<std::int32_t>(splatVertexCount) - 1;

    (void)D3D_GetDevice()->DrawTriangleList(&vertexView, &indexView, &primitiveType);
  }

  /**
   * Draws every glowing decal command (`mType == WldTerrainDecalType_Glow`) with the `TDecalsGlow` technique. Gated on
   * `ren_Decals` and `ren_glowingDecals` together.
   */
  void HighFidelityTerrain::DrawGlowingDecals(
    const std::int32_t gameTick,
    const float deltaSeconds
  )
  {
    if (!ren_Decals || !ren_glowingDecals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    D3D_GetDevice()->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : "TDecalsGlow");

    const auto& decalCommands = mDecalDrawCommands;
    for (const TerrainDecalDrawCommand& command : decalCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (decal.mType != WldTerrainDecalType_Glow) {
        continue;
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      shaderVars.decalAlbedoTexture.GetTexture(decal.GetTexture(0, deltaSeconds, gameTick));

      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    }
  }

  /**
   * Primary vtable slot 8. The high-fidelity terrain normal/decal render pass. Binds terrain lighting for the shadow
   * context.
   */
  bool HighFidelityTerrain::DrawNormals(
    const std::int32_t gameTick,
    const float deltaSeconds,
    const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
    Shadow* const shadowContext
  )
  {
    if (!ren_Terrain) {
      return false;
    }

    LoadTerrainLighting(shadowContext);

    if (ren_ShowNormals) {
      DrawTerrainNormal(gameTick, deltaSeconds);
      return true;
    }

    auto& shaderVars = GetTerrainShaderVars();
    auto* const terrainRes = mTerrainResource;

    // Water ramp texture from the terrain's water shader properties.
    CWaterShaderProperties* const waterProperties = terrainRes->GetWaterShaderProperties();
    shaderVars.waterRamp.GetTexture(waterProperties->GetWaterRamp());

    StratumMaterial& strata = terrainRes->GetStratumMaterial();

    D3D_GetDevice()->SelectTechnique(strata.mShaderName.c_str());

    // Absent water puts every elevation below the terrain so the shader's
    // depth tests never trigger.
    constexpr float kNoWaterElevation = -10000.0F;
    const STIMap& map = *mTerrainResource->mMap;

    // Added in our engine implementation (water bodies): the highest level, so every lake bed
    // is shaded as under water (WaterBodyTerrainShaderLevel); exactly the sea's level on a
    // map without bodies.
    if (shaderVars.waterElevation.Exists()) {
      shaderVars.waterElevation.SetFloat(
        map.HasWaterBodies() ? WaterBodyTerrainShaderLevel(map)
                             : (map.mWaterEnabled ? map.mWaterElevation : kNoWaterElevation)
      );
    }
    if (shaderVars.waterElevationDeep.Exists()) {
      shaderVars.waterElevationDeep.SetFloat(map.mWaterEnabled ? map.mWaterElevationDeep : kNoWaterElevation);
    }
    if (shaderVars.waterElevationAbyss.Exists()) {
      shaderVars.waterElevationAbyss.SetFloat(map.mWaterEnabled ? map.mWaterElevationAbyss : kNoWaterElevation);
    }

    (void)terrainRes->IsInEditMode();

    LoadShaderVars(terrainNormalTexture);
    // Added in our engine implementation (ren_GroundSunOnce): from here the lookups take the ground's stored sun term,
    // when this frame has one.
    groundsun::Reuse(true);
    {
      const scfa::gal::RenderProfileScope profileStrata("TerrainStrata"); // render profile: the stratum layers
      const ShadingRateScope coarse;
      DrawTriangles();
    }

    // Added in our engine implementation (ren_Grass): the ground before its decals, so the grass can keep off them.
    {
      const scfa::gal::RenderProfileScope profileGrass("TerrainGrassCopy"); // render profile: the grass's copy
      const bool decals = ren_DecalOverDraw || !mSplatVertices.empty() ||
        (ren_Decals && std::ranges::any_of(mDecalDrawCommands, [](const TerrainDecalDrawCommand& command) {
        return command.decal->mType != WldTerrainDecalType_Normals &&
          command.decal->mType != WldTerrainDecalType_NormalsAlpha;
      }));
      GrassCover::Get().CaptureBeforeDecals(decals);
    }
    {
      const scfa::gal::RenderProfileScope profileDecals("TerrainDecals"); // render profile: albedo decals
      const ShadingRateScope coarse;
      DrawDecalPass(gameTick, deltaSeconds, WldTerrainDecalType_GlowMask, "TDecalGlowMask");
      DrawDecalPass(gameTick, deltaSeconds, WldTerrainDecalType_Albedo, "TDecals");
      DrawDecalPass(gameTick, deltaSeconds, WldTerrainDecalType_AlbedoXp, "TDecalsXP");
    }
    if (ShadingRate::Get().Ready() && !groundsun::StoredFine()) {
      // the term was stored as coarsely as the ground's colour is shaded; the splats and glowing decals shade every
      // pixel and look it up as before
      groundsun::Reuse(false);
    }
    {
      const scfa::gal::RenderProfileScope profileSplat("TerrainSplat"); // render profile: splats
      DrawSplatComposite();
    }
    {
      const scfa::gal::RenderProfileScope profileGlow("TerrainGlowDecals"); // render profile: glowing decals
      DrawGlowingDecals(gameTick, deltaSeconds);
    }
    groundsun::Reuse(false); // the skirt and the passes that follow lie on other points than the ground's pixels

    if (ren_DecalOverDraw) {
      OverDrawDecals(gameTick, deltaSeconds);
    }

    return true;
  }

  /**
   * Added in our engine implementation (ren_GroundSunOnce): the ground's sun term for every pixel of the ground. The
   * caller bound the target whose alpha takes it and the ground's depth.
   */
  bool HighFidelityTerrain::DrawGroundSun(
    Shadow* const shadowContext
  )
  {
    if (!ren_Terrain || ren_ShowNormals || shadowContext == nullptr) {
      return false;
    }
    LoadTerrainLighting(shadowContext);
    D3D_GetDevice()->SelectTechnique("TScfaGroundSun");
    LoadShaderVars({}); // no picture of the normals: it is the target
    groundsun::Reuse(false);
    // as coarsely as the ground's colour is shaded, unless the snow, which shades every pixel, takes the term too
    std::optional<ShadingRateScope> coarse;
    if (!groundsun::StoredFine()) {
      coarse.emplace();
    }
    DrawTriangles();
    return true;
  }

  /**
   * The water-albedo decal pass. Re-selects the `terrain` effect and the `TDecalsWaterAlbedo` technique (or
   * `TDecalOverDraw`), rebinds the camera matrices and the base shader vars.
   */
  void HighFidelityTerrain::DrawWaterAlbedoDecals(
    const std::int32_t gameTick,
    const float deltaSeconds
  )
  {
    if (!ren_Decals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("terrain");
    device->SelectTechnique(ren_DecalOverDraw ? "TDecalOverDraw" : "TDecalsWaterAlbedo");

    const GeomCamera3& camera = *mCamera;
    if (shaderVars.viewMatrix.Exists()) {
      shaderVars.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (shaderVars.projMatrix.Exists()) {
      shaderVars.projMatrix.SetMatrix4x4(&camera.projection);
    }

    LoadShaderVars({});

    const auto& decalCommands = mDecalDrawCommands;
    for (const TerrainDecalDrawCommand& command : decalCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (decal.mType != WldTerrainDecalType_WaterAlbedo) {
        continue;
      }

      // Added in our engine implementation (water bodies): the shader lifts a water decal to
      // `WaterElevation`, so a decal takes the level of the water at its centre rather than the
      // terrain pass's highest.
      if (const STIMap& map = *mTerrainResource->mMap; map.HasWaterBodies() && shaderVars.waterElevation.Exists()) {
        shaderVars.waterElevation.SetFloat(map.GetWaterElevationAt(
          (decal.mBoundsMinX + decal.mBoundsMaxX) * 0.5F, (decal.mBoundsMinZ + decal.mBoundsMaxZ) * 0.5F
        ));
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      shaderVars.decalAlbedoTexture.GetTexture(decal.GetTexture(0, deltaSeconds, gameTick));

      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    }
  }

  /**
   * Primary vtable slot 11. Derives the `water2/ViewportScaleOffset` constant from the terrain grid dimensions, hands
   * the frame to the active WaterSurface fidelity, then composites the water-albedo decals over the result.
   */
  void HighFidelityTerrain::DrawWaterTerrain(
    const std::int32_t tick,
    const float tickLerp,
    const std::shared_ptr<ID3DRenderTarget> refractionTexture,
    const std::shared_ptr<ID3DRenderTarget> reflectionTexture
  )
  {
    const float inverseRenderWidth = 1.0F / static_cast<float>(mViewportRenderWidth);
    const float inverseRenderHeight = 1.0F / static_cast<float>(mViewportRenderHeight);

    const float halfWidthScale = (inverseRenderWidth * static_cast<float>(mViewportWidth)) * 0.5F;
    const float heightScale = inverseRenderHeight * static_cast<float>(mViewportHeight);

    const float viewportScaleOffset[4] = {
      halfWidthScale,
      heightScale * -0.5F,
      (halfWidthScale + (inverseRenderWidth * static_cast<float>(mViewportOriginX))) + (inverseRenderWidth * 0.5F),
      (inverseRenderHeight * 0.5F) +
        ((inverseRenderHeight * static_cast<float>(mViewportOriginY)) + (heightScale * 0.5F))
    };
    SetShaderVarMem(GetWater2ViewportScaleOffsetShaderVar(), 4U, viewportScaleOffset);

    auto* const terrainRes = mTerrainResource;
    (void)sHighFidelityWaterSurface->RenderWaterSurface(
      tick, tickLerp, mCamera, terrainRes->GetWaterShaderProperties(), refractionTexture, reflectionTexture
    );

    DrawWaterAlbedoDecals(tick, tickLerp);
  }

  /**
   * Dispatches high-fidelity water utility-mask rendering and then draws the
   * current shoreline sheet using the active camera.
   */
  void HighFidelityTerrain::DrawWaterLine(
    const std::int32_t /*gameTick*/,
    const float /*deltaSeconds*/
  )
  {
    (void)sHighFidelityWaterSurface->RenderWaterLayerAlphaMask(mCamera);
    DrawShoreline(&mShoreline, mCamera);
  }

  /**
   * Primary vtable slot 6. Depth-only terrain pass. Selects the `terrain` effect's `TTerrainDepth` technique, binds the
   * camera view/projection and the tesselator height scale, then issues the one prebuilt terrain batch.
   */
  void HighFidelityTerrain::DrawTerrainDepth(
    const GeomCamera3& camera
  )
  {
    if (!ren_Terrain) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("terrain");
    device->SelectTechnique("TTerrainDepth");

    auto& shaderVars = GetTerrainShaderVars();
    if (shaderVars.viewMatrix.Exists()) {
      shaderVars.viewMatrix.SetMatrix4x4(&camera.view);
    }
    if (shaderVars.projMatrix.Exists()) {
      shaderVars.projMatrix.SetMatrix4x4(&camera.projection);
    }
    if (shaderVars.heightScale.Exists()) {
      shaderVars.heightScale.SetFloat(mTesselator->GetHeightScale());
    }

    DrawTriangles();
  }

  /**
   * Selects the terrain-skirt technique and emits one indexed triangle-list draw using high-fidelity skirt lanes when
   * terrain/skirt flags are enabled and index-count constraints pass.
   */
  void HighFidelityTerrain::DrawTerrainSkirt()
  {
    if (!ren_Terrain || !ren_Skirt) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectTechnique("TTerrainSkirt");

    // The view's start lane is the lowest vertex the skirt indices touch
    // (`mSkirtBaseVertex`, the D3D MinIndex hint) and the base-vertex offset
    // stays 0 - the skirt indices already address the terrain sheet directly.
    // Offsetting every index by that minimum instead drew random terrain-grid
    // triangles in the skirt's flat grey.
    DrawTerrainIndexedRange(
      mTerrainVertexSheet,
      mTerrainIndexSheet,
      static_cast<std::int32_t>(mSkirtStartIndex),
      static_cast<std::int32_t>(mSkirtEndIndex - mSkirtStartIndex),
      mSkirtBaseVertex,
      mSkirtEndVertex
    );
  }

  /**
   * Draws one terrain triangle-list pass using `mTerrainIndexSheet` and
   * `mTerrainVertexSheet` with `(start=0, base=0)` and clamped index count.
   */
  void HighFidelityTerrain::DrawTriangles()
  {
    SCFA_PROFILE_COUNT("terrain.triangles", static_cast<std::int64_t>(mSkirtStartIndex) / 3);
    geomdebug::NoteGroundDraw(static_cast<std::uint32_t>(mSkirtStartIndex) / 3U);
    DrawTerrainIndexedRange(
      mTerrainVertexSheet,
      mTerrainIndexSheet,
      0,
      static_cast<std::int32_t>(mSkirtStartIndex),
      0,
      static_cast<std::int32_t>(mSurfaceEndVertex)
    );
  }

  /**
   * Primary vtable slot 7. Draws one terrain pass under a caller-chosen technique. Gated on `ren_Terrain` like the rest
   * of the class: selects the `terrain` effect and the technique named.
   */
  void HighFidelityTerrain::CondDrawTerrainTechnique(
    const STerrainTechniqueDrawParams& params
  )
  {
    if (!ren_Terrain) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("terrain");
    device->SelectTechnique(params.mTechniqueName.c_str());

    auto& shaderVars = GetTerrainShaderVars();
    if (shaderVars.viewMatrix.Exists()) {
      shaderVars.viewMatrix.SetMatrix4x4(&params.mView);
    }
    if (shaderVars.projMatrix.Exists()) {
      shaderVars.projMatrix.SetMatrix4x4(&params.mProjection);
    }

    const float heightScale = mTesselator->GetHeightScale();
    if (shaderVars.heightScale.Exists()) {
      shaderVars.heightScale.SetFloat(heightScale);
    }

    DrawTriangles();
  }

  /**
   * Primary vtable slot 13. Runs one full opaque terrain pass. The retained overlay handle is released as the by-value
   * `shared_ptr` parameter goes out of scope.
   */
  void HighFidelityTerrain::DrawTerrain(
    std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture,
    const fa::string* const techniqueName
  )
  {
    LoadTerrainLighting(nullptr);

    D3D_GetDevice()->SelectFxFile("terrain");
    D3D_GetDevice()->SelectTechnique(techniqueName->c_str());

    GetTerrainShaderVars().overlayTexture.GetTexture(overlayTexture);

    LoadShaderVars({});

    DrawTriangles();
  }

  /**
   * Primary vtable slot 14. The dirty-rectangle debug overlay, gated on `ren_ShowDirtyTerrain`. Sets the prim batcher
   * up for the `primbatcher` effect's `TAlphaBlendLinearSampleNoDepth` technique.
   */
  void HighFidelityTerrain::DrawDirtyTerrain(
    CD3DPrimBatcher* const batcher
  )
  {
    if (!ren_ShowDirtyTerrain) {
      return;
    }

    (void)batcher->Setup("TAlphaBlendLinearSampleNoDepth");

    const GeomCamera3& camera = *mCamera;
    batcher->SetProjectionMatrix(camera.projection);
    batcher->SetViewMatrix(camera.view);

    IWldTerrainRes* const heightFieldSource = REN_GetTerrainRes();

    const CHeightField* const heightField = heightFieldSource->mMap->mHeightField.get();

    // Terrain footprint of the camera frustum, truncated to grid indices.
    const moho::math::AxisAlignedBox3f cameraBounds = heightField->ConvexIntersection(camera.solid2);
    const scfa::Rect2i cameraFootprint{
      static_cast<std::int32_t>(cameraBounds.Min.X()),
      static_cast<std::int32_t>(cameraBounds.Min.Z()),
      static_cast<std::int32_t>(cameraBounds.Max.X()),
      static_cast<std::int32_t>(cameraBounds.Max.Z())
    };

    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(kDirtyRectOverlayColor));

    IWldTerrainRes* const dirtyRectSource = REN_GetTerrainRes();

    for (const scfa::Rect2i& dirtyRect : dirtyRectSource->GetDebugDirtyRects()) {
      if (!DirtyRectVisibleInCameraFootprint(cameraFootprint, dirtyRect)) {
        continue;
      }

      const CD3DPrimBatcher::Vertex nearLeft =
        MakeDirtyRectCornerVertex(*heightField, dirtyRect.x0, dirtyRect.z0, 0.0f, 0.0f);
      const CD3DPrimBatcher::Vertex nearRight =
        MakeDirtyRectCornerVertex(*heightField, dirtyRect.x1, dirtyRect.z0, 1.0f, 0.0f);
      const CD3DPrimBatcher::Vertex farRight =
        MakeDirtyRectCornerVertex(*heightField, dirtyRect.x1, dirtyRect.z1, 1.0f, 1.0f);
      const CD3DPrimBatcher::Vertex farLeft =
        MakeDirtyRectCornerVertex(*heightField, dirtyRect.x0, dirtyRect.z1, 0.0f, 1.0f);

      batcher->DrawQuad(farLeft, farRight, nearRight, nearLeft);
    }

    batcher->Flush();
  }

  /**
   * Binds shoreline shader state, writes camera + water elevation uniforms,
   * and submits the shoreline vertex-sheet primitive list.
   */
  void HighFidelityTerrain::DrawShoreline(
    const Shoreline* const shoreline,
    const GeomCamera3* const camera
  )
  {
    if (!ren_Shoreline || shoreline->mShorelineTris == 0) {
      return;
    }

    // `sWldMap`, as DrawDirtyTerrain above notes.
    IWldTerrainRes* const terrainRes = REN_GetTerrainRes();

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("water2");
    device->SelectTechnique("TShoreline");

    GetWater2WorldToViewShorelineShaderVar().SetMatrix4x4(&camera->view);
    GetWater2ProjectionShorelineShaderVar().SetMatrix4x4(&camera->projection);

    const STIMap* const map = terrainRes->mMap;
    std::int32_t primitiveType = kTriangleListPrimitiveToken;

    // Added in our engine implementation (water bodies): each group of cells at its
    // own water's level.
    if (const std::vector<SShorelineLevelRun>* const runs = shoreline->LevelRuns(); runs != nullptr) {
      for (const SShorelineLevelRun& run : *runs) {
        if (run.vertexCount <= 0) {
          continue;
        }
        GetWater2WaterElevationTShorelineShaderVar().SetFloat(run.level);
        SD3DVertexRange runView{};
        runView.sheet = shoreline->mVertexSheet.get();
        // DrawPrimitiveList draws `endVertex - startVertex + 1` vertices from `baseVertex`.
        runView.startVertex = 0;
        runView.baseVertex = run.firstVertex;
        runView.endVertex = run.vertexCount - 1;
        (void)device->DrawPrimitiveList(&runView, &primitiveType);
      }
      return;
    }

    const float waterElevation = (map->mWaterEnabled != 0) ? map->mWaterElevation : kDisabledWaterElevation;
    GetWater2WaterElevationTShorelineShaderVar().SetFloat(waterElevation);

    SD3DVertexRange shorelineView{};
    shorelineView.sheet = shoreline->mVertexSheet.get();
    shorelineView.startVertex = 0;
    shorelineView.baseVertex = 0;
    shorelineView.endVertex = shoreline->mShorelineTris * 3 - 1;

    (void)device->DrawPrimitiveList(&shorelineView, &primitiveType);
  }

  /**
   * Tears down high-fidelity terrain resources, restores both inline patch
   * vector storage lanes, and then unwinds shoreline + base terrain state.
   */
  HighFidelityTerrain::~HighFidelityTerrain()
  {
    Destroy();

    DeleteOwned(mDynamicIndexSheet);
    DeleteOwned(mDynamicVertexSheet);
    mSplatVertices.ResetStorageToInline();

    DeleteOwned(mTerrainIndexSheet);
    DeleteOwned(mTerrainVertexSheet);

    DeleteOwned(mTesselator);
    mDecalDrawCommands.ResetStorageToInline();
  }

  /**
   * Runs the high-fidelity terrain destructor lane and conditionally frees
   * the object storage when the delete flag requests heap release.
   */
  HighFidelityTerrain* HighFidelityTerrain::DeleteWithFlag(
    HighFidelityTerrain* const object,
    const std::uint8_t deleteFlags
  ) noexcept
  {
    object->~HighFidelityTerrain();
    if ((deleteFlags & 0x1u) != 0u) {
      ::operator delete(object);
    }
    return object;
  }
} // namespace moho
