// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/MediumFidelityTerrain.h"
#include "moho/render/GeometryDebug.h"
#include "moho/render/GrassCover.h"
#include "moho/terrain/SplatChunkRenderer.h"
#include "moho/terrain/SplatBudget.h"
#include "moho/terrain/TerrainIndexBudget.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "moho/math/Vector3.h"
#include "scfa/gal/Matrix.h"
#include "moho/math/Vector4f.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/Stats.h"
#include "moho/misc/StatItem.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/CWldTerrainDecal.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/d3d/CD3DIndexSheet.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/tess/CTesselator.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/StratumMaterial.h"
#include "moho/terrain/TerrainDynamicTextureHelpers.h"
#include "moho/terrain/TerrainShaderVars.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/terrain/water/CWaterShaderProperties.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/terrain/water/TerrainWaterLevels.h"
#include "moho/terrain/water/WaterFactory.h"
#include "moho/terrain/water/WaterShaderVars.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/Shadow.h"
#include "moho/render/lights/LightField.h"

namespace
{
  using TextureSheetHandle = std::shared_ptr<moho::CD3DDynamicTextureSheet>;
  using TextureResourceHandle = std::shared_ptr<moho::RD3DTextureResource>;

  TextureResourceHandle sMediumFidelityGridTexture{};
  moho::WaterSurface* sMediumFidelityWaterSurface = nullptr;
  TextureSheetHandle sMediumFidelityNoiseFillTexture{};
  TextureSheetHandle sMediumFidelityCubicBlendLookupTexture{};
  moho::CD3DTextureBatcher* sMediumFidelityTextureBatcher = nullptr;

  constexpr std::uint32_t kOverlayIndexCount = 15000;
  constexpr std::uint16_t kOverlayVertexLoopStop = 0x2712u;
  constexpr std::int32_t kTriangleListPrimitiveType = 4;
  constexpr float kMinDecalAlpha = 0.0039215689f;

  // ----- ren_ShowDirtyTerrain debug-overlay helpers -----

  /**
   * Solid-colour batch texture the dirty-terrain overlay draws with:
   * half-transparent cyan.
   */
  constexpr std::uint32_t kDirtyTerrainOverlayColor = 0x8000FFFFu;

  /**
   * Per-vertex colour of every dirty-rect quad.
   */
  constexpr std::uint32_t kDirtyRectVertexColor = 0xFFFFFFFFu;

  constexpr float kHeightWordScale = 0.0078125f;

  /**
   * The height-field the active world map is rendering.
   *
   * `REN_GetTerrainRes()` is inlined, the shared height-field handle.
   */
  [[nodiscard]] moho::CHeightField& ActiveTerrainHeightField(
    moho::IWldTerrainRes& terrainRes
  ) noexcept
  {
    return *terrainRes.mMap->GetHeightField();
  }

  /**
   * `view` covers `rect` on all four edges (inclusive). `scfa::Rect2` models the strict-overlap half (`Overlaps`) but
   * has no rect-in-rect predicate, so it lives here.
   */
  [[nodiscard]] bool RectCovers(
    const scfa::Rect2i& view,
    const scfa::Rect2i& rect
  ) noexcept
  {
    return rect.x0 >= view.x0 && view.x1 >= rect.x1 && rect.z0 >= view.z0 && view.z1 >= rect.z1;
  }

  /**
   * Clamp one grid coordinate into `[0, extent - 1]`.
   */
  [[nodiscard]] std::int32_t ClampHeightSampleIndex(
    const std::int32_t coordinate,
    const std::int32_t extent
  ) noexcept
  {
    std::int32_t clamped = extent - 1;
    if (coordinate < clamped) {
      clamped = coordinate;
    }
    if (clamped < 0) {
      clamped = 0;
    }
    return clamped;
  }

  /**
   * Height-field sample at `(x, z)` in world units, edge-clamped.
   */
  [[nodiscard]] float SampleTerrainHeight(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z
  ) noexcept
  {
    const std::int32_t sampleX = ClampHeightSampleIndex(x, field.width);
    const std::int32_t sampleZ = ClampHeightSampleIndex(z, field.height);
    return static_cast<float>(field.data[sampleX + (sampleZ * field.width)]) * kHeightWordScale;
  }

  /**
   * One dirty-rect quad corner: grid position lifted onto the terrain surface,
   * opaque white, with the caller's unit UV.
   */
  [[nodiscard]] moho::CD3DPrimBatcher::Vertex MakeDirtyRectCorner(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z,
    const float u,
    const float v
  ) noexcept
  {
    moho::CD3DPrimBatcher::Vertex corner{};
    corner.mX = static_cast<float>(x);
    corner.mY = SampleTerrainHeight(field, x, z);
    corner.mZ = static_cast<float>(z);
    corner.mColor = kDirtyRectVertexColor;
    corner.mU = u;
    corner.mV = v;
    return corner;
  }

  [[nodiscard]] std::int32_t FloorToInt(
    const float value
  ) noexcept
  {
    return static_cast<std::int32_t>(std::floor(value));
  }
  /**
   * Sentinel water-elevation value bound when the active map has no water
   * enabled.
   */
  constexpr float kWaterElevationSentinel = -10000.0f;
  constexpr int kNoiseFillTextureFormat = 2;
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

  void FillOverlayQuadIndices(
    moho::CD3DIndexSheet* const indexSheet
  )
  {
    std::int16_t* const indices = indexSheet->Lock(0U, kOverlayIndexCount, true, false);
    if (indices == nullptr) {
      return;
    }

    std::int16_t* write = indices;
    for (std::uint16_t indexToken = 2; indexToken < kOverlayVertexLoopStop;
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

} // namespace

namespace moho
{
  /**
   * Defined in moho/app/WxRuntimeTypes.cpp; folds in both the map and terrain
   * null checks.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  extern bool ren_Terrain;
  extern bool ren_Skirt;
  extern bool ren_Decals;
  extern bool ren_ShowNormals;
  /**
   * Zero-initialised. Gates the dirty-terrain debug overlay.
   */
  extern bool ren_ShowDirtyTerrain;
  extern bool ren_DecalOverDraw;
  extern bool ren_glowingDecals;
  extern bool ren_bicubicnormals;
  extern bool ren_GenerateMesh;
  extern bool ren_ForceUpdateMinimapTerrain;
  extern bool ren_NormalDecals;
  extern bool ren_Splats;
  extern bool ren_IgnoreDecalLOD;
  extern int ren_DecalFidelity;
  extern float ren_DecalFadeFraction;

  /**
   * Initializes medium-fidelity terrain ownership lanes and both inline
   * patch-index vector stores.
   */
  MediumFidelityTerrain::MediumFidelityTerrain()
  {
    mTerrainResource = nullptr;
    mCamera = nullptr;

    mTesselator = nullptr;
    mTerrainVertexSheet = nullptr;
    mTerrainIndexSheet = nullptr;

    mOverlayVertexSheet = nullptr;
    mOverlayIndexSheet = nullptr;

    mOverlayTransform.orient_.w = 1.0f;
    mOverlayTransform.orient_.x = 0.0f;
    mOverlayTransform.orient_.y = 0.0f;
    mOverlayTransform.orient_.z = 0.0f;
    mOverlayTransform.pos_.x = 0.0f;
    mOverlayTransform.pos_.y = 0.0f;
    mOverlayTransform.pos_.z = 0.0f;
  }

  /**
   * Declared in the header because these statics are private to this
   * translation unit.
   */
  void ReleaseMediumFidelityTerrainSharedResources() noexcept
  {
    DeleteOwned(sMediumFidelityTextureBatcher);
    DeleteOwned(sMediumFidelityWaterSurface);
    sMediumFidelityNoiseFillTexture.reset();
    sMediumFidelityCubicBlendLookupTexture.reset();
    sMediumFidelityGridTexture.reset();
  }

  /**
   * Reports medium fidelity. `IRenTerrain::Create` constructs this class when
   * `graphics_Fidelity` is 1.
   */
  bool MediumFidelityTerrain::IsFidelity(
    const std::int32_t fidelity
  ) const
  {
    return fidelity == kMediumTerrainFidelity;
  }

  /**
   * Binds the terrain resource, resets shared medium-fidelity helper
   * ownership lanes, then dispatches initialization.
   */
  bool MediumFidelityTerrain::Create(
    IWldTerrainRes* const terrainResource
  )
  {
    mTerrainResource = terrainResource;

    DeleteOwned(sMediumFidelityWaterSurface);
    sMediumFidelityNoiseFillTexture.reset();
    sMediumFidelityCubicBlendLookupTexture.reset();
    DeleteOwned(sMediumFidelityTextureBatcher);

    return Init();
  }

  /**
   * Releases all owned tesselator/sheet lanes and clears the shared decal
   * mask ownership handle.
   */
  void MediumFidelityTerrain::Destroy()
  {
    DeleteOwned(mTesselator);
    DeleteOwned(mTerrainVertexSheet);
    DeleteOwned(mTerrainIndexSheet);
    DeleteOwned(mOverlayVertexSheet);
    DeleteOwned(mOverlayIndexSheet);
    mDecalMask.reset();
  }

  /**
   * Rebuilds medium-fidelity terrain tessellation/sheet lanes, fills dynamic
   * quad index buffers, and lazily initializes runtime texture helpers.
   */
  bool MediumFidelityTerrain::Init()
  {
    if (mTerrainResource == nullptr) {
      return false;
    }

    CHeightField* const heightField = mTerrainResource->mMap->mHeightField.get();
    ReplaceOwned(mTesselator, new CTesselator(heightField));

    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();

    CD3DVertexFormat* const terrainVertexFormat = resources->GetVertexFormat(10);
    ReplaceOwned(mTerrainVertexSheet, resources->NewVertexSheet(1U, 0xFFFF, terrainVertexFormat));
    ReplaceOwned(mTerrainIndexSheet, resources->CreateIndexSheet(true, kInitialTerrainIndexCapacity));
    MarkTerrainIndexSheetLockedRangeOnly(mTerrainIndexSheet);

    CD3DVertexFormat* const overlayVertexFormat = resources->GetVertexFormat(4);
    ReplaceOwned(mOverlayVertexSheet, resources->NewVertexSheet(1U, 10000, overlayVertexFormat));
    ReplaceOwned(mOverlayIndexSheet, resources->CreateIndexSheet(false, static_cast<int>(kOverlayIndexCount)));
    FillOverlayQuadIndices(mOverlayIndexSheet);

    if (sMediumFidelityWaterSurface == nullptr) {
      ReplaceOwned(sMediumFidelityWaterSurface, CreateWaterFidelity(mTerrainResource));
    }

    const CHeightField* const heightFieldRuntime = mTerrainResource->mMap->mHeightField.get();
    const int widthMinusOne = heightFieldRuntime->width - 1;
    const int heightMinusOne = heightFieldRuntime->height - 1;
    const int quarterWidth = (widthMinusOne / 2) / 2;
    const int quarterHeight = (heightMinusOne / 2) / 2;

    if (!sMediumFidelityNoiseFillTexture) {
      (void)resources->CreateDynamicTextureSheet2(
        sMediumFidelityNoiseFillTexture, quarterWidth, quarterHeight, kNoiseFillTextureFormat
      );

      (void)resources->FillDynamicTexture(kNoiseFillName, kNoiseFillShaderSource, sMediumFidelityNoiseFillTexture);
    }

    if (!sMediumFidelityCubicBlendLookupTexture) {
      sMediumFidelityCubicBlendLookupTexture = CreateTerrainCubicBlendLookupTexture();
    }

    if (sMediumFidelityTextureBatcher == nullptr) {
      sMediumFidelityTextureBatcher = REN_NewSplatTextureBatcher();
    }

    if (!sMediumFidelityGridTexture) {
      resources->GetTexture(sMediumFidelityGridTexture, "/textures/engine/gridtest.dds", 0, true);
    }

    return true;
  }

  /**
   * Binds terrain shader texture lanes from world stratum material + water map, updates terrain-scale and viewport
   * normalization constants, and forwards the optional terrain-normal map texture handle for terrain normal passes.
   */
  void MediumFidelityTerrain::LoadShaderVars(
    const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture
  )
  {
    auto& shaderVars = GetTerrainShaderVars();

    auto* const terrainRes = mTerrainResource;
    StratumMaterial& strata = terrainRes->GetStratumMaterial();
    strata.SetSizeTo(terrainRes);

    BindTextureShaderVar(
      shaderVars.skirtTexture, std::static_pointer_cast<ID3DTextureSheet>(sMediumFidelityGridTexture)
    );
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
   * Selects the `terrain` effect, then binds every terrain-lighting shader var. Matrix / camera lanes come from
   * `mCamera` (GeomCamera3): `view`, `projection`.
   */
  void MediumFidelityTerrain::LoadTerrainLighting(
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

    // The noise-fill and bi-cubic-lookup sheets are the shared medium-fidelity
    // sheet globals; the decal mask is the base-class terrain decal texture.
    shaderVars.noiseTexture.GetTexture(sMediumFidelityNoiseFillTexture);
    shaderVars.decalMaskTexture.GetTexture(mDecalMask);
    shaderVars.biCubicLookup.GetTexture(sMediumFidelityCubicBlendLookupTexture);
  }

  /**
   * Draws one terrain pass under a caller-chosen technique. Gated on `ren_Terrain` like the rest of the class: selects
   * the `terrain` effect and the named technique.
   */
  void MediumFidelityTerrain::CondDrawTerrainTechnique(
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
   * Draws one terrain triangle-list pass from `mTerrainIndexSheet` / `mTerrainVertexSheet` with
   * `(startIndex=0, baseVertex=0)` and `endVertex=mSurfaceEndVertex`.
   */
  void MediumFidelityTerrain::DrawTriangles()
  {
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
   * Runs one full opaque terrain pass. Rebinds all lighting shader vars with no shadow source, re-selects the `terrain`
   * effect, selects the caller-provided technique, binds the overlay texture, loads the base terrain shader vars.
   */
  void MediumFidelityTerrain::DrawTerrain(
    std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture,
    const fa::string* const techniqueName
  )
  {
    auto& shaderVars = GetTerrainShaderVars();

    LoadTerrainLighting(nullptr);

    D3D_GetDevice()->SelectFxFile("terrain");
    D3D_GetDevice()->SelectTechnique(techniqueName->c_str());

    shaderVars.overlayTexture.GetTexture(overlayTexture);

    LoadShaderVars({});

    DrawTriangles();
  }

  /**
   * Primary vtable slot 14. Draws the `ren_ShowDirtyTerrain` debug overlay. Sets the prim batcher up on the
   * `primbatcher` effect's `TAlphaBlendLinearSampleNoDepth` technique.
   */
  void MediumFidelityTerrain::DrawDirtyTerrain(
    CD3DPrimBatcher* const primBatcher
  )
  {
    if (!ren_ShowDirtyTerrain) {
      return;
    }

    primBatcher->Setup("TAlphaBlendLinearSampleNoDepth");
    primBatcher->SetProjectionMatrix(mCamera->projection);
    primBatcher->SetViewMatrix(mCamera->view);

    const CHeightField& heightField = ActiveTerrainHeightField(*REN_GetTerrainRes());
    const moho::math::AxisAlignedBox3f cameraFootprint = heightField.ConvexIntersection(mCamera->solid2);

    const scfa::Rect2i visibleRect{
      static_cast<std::int32_t>(cameraFootprint.Min.x),
      static_cast<std::int32_t>(cameraFootprint.Min.z),
      static_cast<std::int32_t>(cameraFootprint.Max.x),
      static_cast<std::int32_t>(cameraFootprint.Max.z)
    };

    // The temporary is released at the end of the full expression.
    primBatcher->SetTexture(CD3DBatchTexture::FromSolidColor(kDirtyTerrainOverlayColor));

    for (const scfa::Rect2i& dirtyRect : REN_GetTerrainRes()->GetDebugDirtyRects()) {
      if (!visibleRect.Overlaps(dirtyRect) && !RectCovers(visibleRect, dirtyRect)) {
        continue;
      }

      const CD3DPrimBatcher::Vertex nearLeft = MakeDirtyRectCorner(heightField, dirtyRect.x0, dirtyRect.z0, 0.0f, 0.0f);
      const CD3DPrimBatcher::Vertex nearRight =
        MakeDirtyRectCorner(heightField, dirtyRect.x1, dirtyRect.z0, 1.0f, 0.0f);
      const CD3DPrimBatcher::Vertex farRight = MakeDirtyRectCorner(heightField, dirtyRect.x1, dirtyRect.z1, 1.0f, 1.0f);
      const CD3DPrimBatcher::Vertex farLeft = MakeDirtyRectCorner(heightField, dirtyRect.x0, dirtyRect.z1, 0.0f, 1.0f);

      primBatcher->DrawQuad(farLeft, farRight, nearRight, nearLeft);
    }

    primBatcher->Flush();
  }

  /**
   * Dispatches the shared medium-fidelity water alpha-mask render lane for the
   * active terrain camera.
   */
  void MediumFidelityTerrain::DrawWaterLine(
    const std::int32_t /*gameTick*/,
    const float /*deltaSeconds*/
  )
  {
    (void)sMediumFidelityWaterSurface->RenderWaterLayerAlphaMask(mCamera);
  }

  /**
   * Primary vtable slot 6. Depth-only terrain pass. Selects the `terrain` effect's `TTerrainDepth` technique, binds the
   * camera view/projection and the tesselator height scale, then issues the one prebuilt terrain batch.
   */
  void MediumFidelityTerrain::DrawTerrainDepth(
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
   * Selects the terrain-skirt technique and emits one indexed triangle-list draw using medium-fidelity skirt lanes when
   * terrain/skirt flags are enabled and index-count constraints pass.
   */
  void MediumFidelityTerrain::DrawTerrainSkirt()
  {
    if (!ren_Terrain || !ren_Skirt) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectTechnique("TTerrainSkirt");

    DrawTerrainIndexedRange(
      mTerrainVertexSheet,
      mTerrainIndexSheet,
      static_cast<std::int32_t>(mSkirtStartIndex),
      static_cast<std::int32_t>(mSkirtEndIndex - mSkirtStartIndex),
      mSkirtBaseVertex,
      mSkirtEndVertex
    );
  }

  namespace
  {
    /**
     * Resolves one animated decal texture slot and binds it into `target`. The
     * frame seed is the raw game tick.
     */
    void BindDecalTexture(
      ShaderVar& target,
      CWldTerrainDecal& decal,
      const int slot,
      const float lod,
      const std::int32_t gameTick
    )
    {
      const std::shared_ptr<ID3DTextureSheet> texture = decal.GetTexture(slot, lod, gameTick);
      target.GetTexture(texture);
    }
  } // namespace

  /**
   * Draws each queued decal command whose decal type equals `decalType`. Selects the caller technique (or
   * `TDecalOverDraw` when `ren_DecalOverDraw` is on), binds the decal texture matrix.
   */
  void MediumFidelityTerrain::DrawDecalPass(
    const std::int32_t gameTick,
    const float lod,
    const std::int32_t decalType,
    const char* const techniqueName
  )
  {
    if (!ren_Decals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    if (ren_DecalOverDraw) {
      D3D_GetDevice()->SelectTechnique("TDecalOverDraw");
    } else {
      D3D_GetDevice()->SelectTechnique(techniqueName);
    }

    for (const TerrainDecalDrawCommand& command : mDecalDrawCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (std::to_underlying(decal.mType) != decalType) {
        continue;
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      BindDecalTexture(shaderVars.decalAlbedoTexture, decal, 0, lod, gameTick);
      BindDecalTexture(shaderVars.decalSpecTexture, decal, 1, lod, gameTick);

      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    }
  }

  /**
   * Uploads the composited splat-vertex lane into the overlay vertex sheet, selects the `TSplats` technique, binds the
   * shared texture-batcher composite texture into the decal albedo lane.
   */
  void MediumFidelityTerrain::DrawSplatComposite()
  {
    const std::size_t splatVertexCount = mSplatVertices.size();
    if (splatVertexCount == 0) {
      return;
    }

    // Copy the whole splat lane into the overlay vertex sheet's stream buffer.
    // Keep the original single-draw path for ordinary views. Only overflow
    // uses pass-major chunks, so every existing sheet/index stays in bounds.
    if (splatVertexCount > 10000U) {
      D3D_GetDevice()->SelectTechnique("TSplats");
      GetTerrainShaderVars().decalAlbedoTexture.GetTexture(sMediumFidelityTextureBatcher->GetCompositeTexture());
      DrawSplatChunksPassMajor(
        D3D_GetDevice(), mOverlayVertexSheet, mOverlayIndexSheet, mSplatVertices.data(), splatVertexCount, 2500
      );
      return;
    }

    void* const lockedVertices =
      mOverlayVertexSheet->GetVertStream(0U)->Lock(0, static_cast<std::int32_t>(splatVertexCount), false, true);
    // Raw GPU upload: splat vertex blob into the locked stream.
    std::copy_n(mSplatVertices.data(), splatVertexCount, static_cast<CWldSplat::SplatVertex*>(lockedVertices));
    mOverlayVertexSheet->GetVertStream(0U)->Unlock();

    D3D_GetDevice()->SelectTechnique("TSplats");

    auto& shaderVars = GetTerrainShaderVars();
    shaderVars.decalAlbedoTexture.GetTexture(sMediumFidelityTextureBatcher->GetCompositeTexture());

    std::int32_t primitiveType = kTriangleListPrimitiveType;

    SD3DIndexRange indexView{};
    indexView.sheet = mOverlayIndexSheet;
    indexView.startIndex = 0;
    indexView.indexCount = 6 * (static_cast<std::int32_t>(splatVertexCount) / 4);

    SD3DVertexRange vertexView{};
    vertexView.sheet = mOverlayVertexSheet;
    vertexView.startVertex = 0;
    vertexView.baseVertex = 0;
    vertexView.endVertex = static_cast<std::int32_t>(splatVertexCount) - 1;

    (void)D3D_GetDevice()->DrawTriangleList(&vertexView, &indexView, &primitiveType);
  }

  /**
   * Draws each glowing decal command (`mType == 6`) with the `TDecalsGlow` technique (or `TDecalOverDraw` under
   * `ren_DecalOverDraw`): binds the decal matrix, slot-0 albedo texture, and decal alpha.
   */
  void MediumFidelityTerrain::DrawGlowingDecals(
    const std::int32_t gameTick,
    const float lod
  )
  {
    if (!ren_Decals || !ren_glowingDecals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    if (ren_DecalOverDraw) {
      D3D_GetDevice()->SelectTechnique("TDecalOverDraw");
    } else {
      D3D_GetDevice()->SelectTechnique("TDecalsGlow");
    }

    for (const TerrainDecalDrawCommand& command : mDecalDrawCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (decal.mType != WldTerrainDecalType_Glow) {
        continue;
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      BindDecalTexture(shaderVars.decalAlbedoTexture, decal, 0, lod, gameTick);

      if (shaderVars.decalAlpha.Exists()) {
        shaderVars.decalAlpha.SetFloat(command.alpha);
      }

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    }
  }

  /**
   * Draws the normal-mapped decal commands (`mType == WldTerrainDecalType_Normals`) with `TDecalsNormals` (or
   * `TDecalOverDraw` under `ren_DecalOverDraw`).
   */
  void MediumFidelityTerrain::DrawNormalMappedDecals(
    const std::int32_t gameTick,
    const float lod
  )
  {
    if (!ren_Decals) {
      return;
    }

    auto& shaderVars = GetTerrainShaderVars();

    if (ren_DecalOverDraw) {
      D3D_GetDevice()->SelectTechnique("TDecalOverDraw");
    } else {
      D3D_GetDevice()->SelectTechnique("TDecalsNormals");
    }

    const GeomCamera3& camera = *mCamera;

    // Emits every render-state bind + indexed draw for a single decal command.
    // Shared by the normal-mapped commands and the terminal alpha sentinel.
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

      BindDecalTexture(shaderVars.decalNormalTexture, decal, 0, lod, gameTick);

      SubmitTerrainDecalDraw(mTerrainVertexSheet, mTerrainIndexSheet, command);
    };

    for (const TerrainDecalDrawCommand& command : mDecalDrawCommands) {
      const EWldTerrainDecalType type = command.decal->mType;

      if (type == WldTerrainDecalType_NormalsAlpha) {
        // Terminal sentinel: draw one alpha pass and stop.
        if (ren_DecalOverDraw) {
          D3D_GetDevice()->SelectTechnique("TDecalOverDraw");
        } else {
          D3D_GetDevice()->SelectTechnique("TDecalsNormalsAlpha");
        }
        drawDecalCommand(command);
        return;
      }

      if (type == WldTerrainDecalType_Normals) {
        drawDecalCommand(command);
      }
    }
  }

  /**
   * Primary vtable slot 9. Fills the off-screen terrain-normal buffer that `WRenViewport::TransformTerrainNormals`
   * samples one call later for its `TCreateBasis` pass.
   */
  void MediumFidelityTerrain::DrawTerrainNormal(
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
    DrawTriangles();
    if (!ren_DecalOverDraw) {
      DrawNormalMappedDecals(gameTick, deltaSeconds);
    }

    device->SelectTechnique(ren_bicubicnormals ? "TTerrainBasisBiCubic" : "TTerrainBasis");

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
   * The water-albedo decal pass. Re-selects the `terrain` effect and the `TDecalsWaterAlbedo` technique (or
   * `TDecalOverDraw`), rebinds the camera matrices and the base shader vars.
   */
  void MediumFidelityTerrain::DrawWaterAlbedoDecals(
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

    for (const TerrainDecalDrawCommand& command : mDecalDrawCommands) {
      CWldTerrainDecal& decal = *command.decal;
      if (decal.mType != WldTerrainDecalType_WaterAlbedo) {
        continue;
      }

      if (shaderVars.decalMatrix.Exists()) {
        shaderVars.decalMatrix.SetMatrix4x4(&decal.mTexMatrix);
      }

      BindDecalTexture(shaderVars.decalAlbedoTexture, decal, 0, deltaSeconds, gameTick);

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
  void MediumFidelityTerrain::DrawWaterTerrain(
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
    (void)sMediumFidelityWaterSurface->RenderWaterSurface(
      tick, tickLerp, mCamera, terrainRes->GetWaterShaderProperties(), refractionTexture, reflectionTexture
    );

    DrawWaterAlbedoDecals(tick, tickLerp);
  }

  /**
   * Primary vtable slot 8. The terrain normal/decal render pass. When terrain rendering is disabled, releases the
   * by-value weak scratch handle and returns 0.
   */
  bool MediumFidelityTerrain::DrawNormals(
    const std::int32_t gameTick,
    const float deltaSeconds,
    const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
    Shadow* const shadowContext
  )
  {
    if (!ren_Terrain) {
      return false;
    }

    auto& shaderVars = GetTerrainShaderVars();

    LoadTerrainLighting(shadowContext);

    if (ren_ShowNormals) {
      DrawTerrainNormal(gameTick, deltaSeconds);
      return true;
    }

    auto* const terrainRes = mTerrainResource;

    // Water ramp texture from the terrain's water shader properties.
    CWaterShaderProperties* const waterProperties = terrainRes->GetWaterShaderProperties();
    shaderVars.waterRamp.GetTexture(waterProperties->GetWaterRamp());

    // Select the active stratum-material technique.
    const StratumMaterial& stratumMaterial = terrainRes->GetStratumMaterial();
    D3D_GetDevice()->SelectTechnique(stratumMaterial.mShaderName.c_str());

    // Water elevation constants (defaulting to the -10000.0 sentinel when the map
    // has no water enabled).
    const STIMap& map = *mTerrainResource->mMap;
    // Added in our engine implementation (water bodies): the highest level, as
    // HighFidelityTerrain::DrawNormals.
    const float waterElevation = map.HasWaterBodies()
      ? WaterBodyTerrainShaderLevel(map)
      : (map.mWaterEnabled ? map.mWaterElevation : kWaterElevationSentinel);
    if (shaderVars.waterElevation.Exists()) {
      shaderVars.waterElevation.SetFloat(waterElevation);
    }

    const float waterElevationDeep = map.mWaterEnabled ? map.mWaterElevationDeep : kWaterElevationSentinel;
    if (shaderVars.waterElevationDeep.Exists()) {
      shaderVars.waterElevationDeep.SetFloat(waterElevationDeep);
    }

    const float waterElevationAbyss = map.mWaterEnabled ? map.mWaterElevationAbyss : kWaterElevationSentinel;
    if (shaderVars.waterElevationAbyss.Exists()) {
      shaderVars.waterElevationAbyss.SetFloat(waterElevationAbyss);
    }

    (void)terrainRes->IsInEditMode();

    // Load the base terrain shader vars.
    LoadShaderVars(terrainNormalTexture);

    DrawTriangles();

    // Added in our engine implementation (ren_Grass): the ground before its decals, so the grass can keep off them.
    GrassCover::Get().CaptureBeforeDecals();
    DrawDecalPass(gameTick, deltaSeconds, WldTerrainDecalType_GlowMask, "TDecalGlowMask");
    DrawDecalPass(gameTick, deltaSeconds, WldTerrainDecalType_Albedo, "TDecals");
    DrawSplatComposite();
    DrawGlowingDecals(gameTick, deltaSeconds);

    if (ren_DecalOverDraw) {
      DrawNormalMappedDecals(gameTick, deltaSeconds);
    }

    return true;
  }

  /**
   * Primary vtable slot 5 (TerrainCommon slot 5). Per-frame render-context update; see the header declaration for the
   * full behavioral summary.
   */
  void MediumFidelityTerrain::UpdateRenderContext(
    const std::int32_t gameTick,
    const float deltaSeconds,
    GeomCamera3* const camera,
    const std::int32_t* const viewportBlock,
    const bool minimapPass,
    const std::int32_t /*forceRegenerate*/
  )
  {
    if (mTerrainResource == nullptr) {
      return;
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
      dirty = mCamera->tranform.Compare(mOverlayTransform) || mTesselator->ShadowGroundChanged() ||
        mTesselator->DetailChanged();
    }

    if (!minimapPass || ren_ForceUpdateMinimapTerrain || dirty) {
      mOverlayTransform = mCamera->tranform;

      bool decalsDirty = false;
      if (!minimapPass) {
        auto* const decalManager = static_cast<CDecalManager*>(terrainRes->GetDecalManager());
        decalsDirty = decalManager->HasPendingChanges();
      }

      if (ren_GenerateMesh && (dirty || decalsDirty)) {
        mTesselator->Rebuild(mCamera, terrainRes);

        auto& shaderVars = GetTerrainShaderVars();
        if (shaderVars.heightScale.Exists()) {
          shaderVars.heightScale.SetFloat(mTesselator->GetHeightScale());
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

          for (CWldTerrainDecal* const decal : visibleDecals) {

            if (
              !ren_NormalDecals &&
              (decal->mType == WldTerrainDecalType_NormalsAlpha || decal->mType == WldTerrainDecalType_Normals)
            ) {
              continue;
            }
            // Unlike the low-fidelity class, fidelity 0 always passes: the
            // LOD-area threshold only gates decals with fidelity != 0.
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
                mDecalDrawCommands.PushBack(command);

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
                mDecalDrawCommands.PushBack(command);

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
              splat->OnAtlasResult(splat->UpdateBatchTexture(sMediumFidelityTextureBatcher), mayRestart);
            if (atlas == CWldSplat::AtlasMiss::Restart) {
              restart = true;
              break;
            }
            if (atlas == CWldSplat::AtlasMiss::Skip) {
              continue;
            }

            const std::size_t countBeforeAppend = mSplatVertices.Size();
            for (const CWldSplat::SplatVertex& sourceVertex : splat->mSplatVertices) {
              mSplatVertices.PushBack(sourceVertex);
            }

            for (std::size_t v = countBeforeAppend; v < mSplatVertices.Size(); ++v) {
              mSplatVertices[v].mAlpha = bakedAlpha;
            }
          }
          if (!restart) {
            break;
          }
          REN_ResetSplatTextureBatcher(sMediumFidelityTextureBatcher);
          // Rebuild every UV after the atlas reset, retaining capacity and the
          // per-view budget so restart does not bypass guarded growth.
          mSplatVertices.Clear();
        }
      }

      const std::int32_t rectCacheCount = mTesselator->GetRectCacheCount();
      const std::int32_t collisionIndexCount = mTesselator->GetCollisionIndexCount();

      if (rectCacheCount > 0) {
        void* const lockedVertices = mTerrainVertexSheet->GetVertStream(0U)->Lock(0, rectCacheCount, false, true);
        // Raw GPU upload: tessellator rect blob into the locked stream.
        std::copy_n(mTesselator->GetRectCacheData(), rectCacheCount, static_cast<CTesselator::Rect16*>(lockedVertices));
        mTerrainVertexSheet->GetVertStream(0U)->Unlock();
      }

      (void)UploadTerrainIndices(mTerrainIndexSheet, mTesselator->GetCollisionIndexData(), collisionIndexCount);
    }
  }

  /**
   * Tears down medium-fidelity terrain resources, restores inline vector
   * storage ownership, and then dispatches base teardown.
   */
  MediumFidelityTerrain::~MediumFidelityTerrain()
  {
    Destroy();

    DeleteOwned(mOverlayIndexSheet);
    DeleteOwned(mOverlayVertexSheet);
    mSplatVertices.ResetStorageToInline();

    DeleteOwned(mTerrainIndexSheet);
    DeleteOwned(mTerrainVertexSheet);
    DeleteOwned(mTesselator);
    mDecalDrawCommands.ResetStorageToInline();
  }

  /**
   * Runs the medium-fidelity terrain destructor lane and conditionally frees
   * the object storage when the delete flag requests heap release.
   */
  MediumFidelityTerrain* MediumFidelityTerrain::DeleteWithFlag(
    MediumFidelityTerrain* const object,
    const std::uint8_t deleteFlags
  ) noexcept
  {
    object->~MediumFidelityTerrain();
    if ((deleteFlags & 0x1u) != 0u) {
      ::operator delete(object);
    }
    return object;
  }
} // namespace moho
