// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/String.h"
#include "moho/render/camera/VTransform.h"
#include "moho/terrain/MediumFidelityTerrain.h"
#include "moho/terrain/TerrainCommon.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/terrain/water/Shoreline.h"

namespace scfa::gal
{
  class Texture;
}

namespace moho
{
  class ID3DRenderTarget;
  class CD3DDynamicTextureSheet;
  class CD3DIndexSheet;
  class CD3DPrimBatcher;
  class CD3DVertexSheet;
  class CTesselator;
  struct GeomCamera3;
  class IWldTerrainRes;
  class Shadow;

  /**
   * High-fidelity terrain renderer and shoreline-sheet owner runtime.
   */
  class HighFidelityTerrain : public TerrainCommon
  {
  public:
    /**
     * Initializes high-fidelity terrain runtime ownership lanes, shoreline
     * subobject, both inline patch-index vectors, and identity transform state.
     */
    HighFidelityTerrain();

    /**
     * Tears down high-fidelity terrain resources, restores both inline patch
     * vector storage lanes, and then unwinds shoreline + base terrain state.
     */
    ~HighFidelityTerrain() override;

    /**
     * Runs the high-fidelity terrain destructor lane and conditionally frees
     * the object storage when the delete flag requests heap release.
     */
    static HighFidelityTerrain* DeleteWithFlag(HighFidelityTerrain* object, std::uint8_t deleteFlags) noexcept;

    /**
     * Primary vtable slot 1.
     *
     * Reports high fidelity, which `IRenTerrain::Create` encodes as level 2.
     */
    [[nodiscard]] bool IsFidelity(std::int32_t fidelity) const override;

    /**
     * Binds the terrain resource, clears shared high-fidelity water/texture
     * helper lanes, then dispatches initialization.
     */
    bool Create(IWldTerrainRes* terrainResource) override;

    /**
     * Releases shoreline/tessellator/render-sheet ownership and drops retained
     * decal-mask texture ownership.
     */
    void Destroy() override;

    /**
     * Rebuilds high-fidelity terrain sheets/tessellation, regenerates shoreline
     * cells, and lazily initializes shared terrain texture helpers.
     */
    [[nodiscard]] bool Init() override;

    /**
     * Binds terrain shader texture lanes, writes terrain scale + viewport normalization constants, and forwards the
     * optional terrain-normal texture weak handle into the active terrain effect.
     */
    void LoadShaderVars(const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture);

    /**
     * Binds every terrain-lighting shader var for one pass: camera matrices, sun direction/ambience/colour, half-angle,
     * camera direction and position, specular and shadow-fill colour, the optional shadow context.
     */
    void LoadTerrainLighting(Shadow* shadowContext);

    /**
     * Primary vtable slot 5 (TerrainCommon slot 5). Per-frame render-context update. No-ops when `mTerrainResource` is
     * null.
     */
    void UpdateRenderContext(
      std::int32_t gameTick,
      float deltaSeconds,
      GeomCamera3* camera,
      const std::int32_t* viewportBlock,
      bool minimapPass,
      std::int32_t forceRegenerate
    ) override;

    /**
     * Draws the normal-mapped terrain decals, re-selecting the technique
     * only when the walk switches between Normals and NormalsAlpha runs.
     */
    void OverDrawDecals(std::int32_t gameTick, float deltaSeconds);

    /**
     * Draws every queued decal command whose type equals `decalType`.
     */
    void DrawDecalPass(std::int32_t gameTick, float deltaSeconds, std::int32_t decalType, const char* techniqueName);

    /**
     * Draws the splat vertex lane as one `TSplats` quad list.
     */
    void DrawSplatComposite();

    /**
     * Draws every glowing decal command with the `TDecalsGlow` technique.
     */
    void DrawGlowingDecals(std::int32_t gameTick, float deltaSeconds);

    /**
     * Composites the water-albedo decals over the water surface.
     */
    void DrawWaterAlbedoDecals(std::int32_t gameTick, float deltaSeconds);

    /**
     * Primary vtable slot 11. Binds the water2 viewport scale/offset, issues the water surface pass, then composites
     * the water-albedo decals.
     */
    void DrawWaterTerrain(
      std::int32_t tick,
      float tickLerp,
      std::shared_ptr<ID3DRenderTarget> refractionTexture,
      std::shared_ptr<ID3DRenderTarget> reflectionTexture
    ) override;

    /**
     * Primary vtable slot 8.
     *
     * The high-fidelity terrain normal/decal render pass.
     */
    bool DrawNormals(
      std::int32_t gameTick,
      float deltaSeconds,
      const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
      Shadow* shadowContext
    ) override;

    /**
     * Primary vtable slot 9. Fills the off-screen terrain-normal buffer sampled by
     * WRenViewport::TransformTerrainNormals for its TCreateBasis pass.
     */
    void DrawTerrainNormal(std::int32_t gameTick, float deltaSeconds) override;

    /**
     * Dispatches the shared high-fidelity water alpha-mask lane, then draws
     * shoreline overlays for the active terrain camera.
     */
    void DrawWaterLine(std::int32_t gameTick, float deltaSeconds) override;

    /**
     * Primary vtable slot 6.
     *
     * Depth-only terrain pass through the `TTerrainDepth` technique.
     */
    void DrawTerrainDepth(const GeomCamera3& camera) override;

    /**
     * Issues one terrain-skirt indexed draw for the high-fidelity terrain
     * path when terrain/skirt flags are enabled and skirt index lanes are
     * valid for triangle-list submission.
     */
    void DrawTerrainSkirt() override;

    /**
     * Added in our engine implementation (ren_GroundSunOnce): the ground's triangles with `TScfaGroundSun`.
     */
    bool DrawGroundSun(Shadow* shadowContext) override;

    /**
     * Draws one triangle-list pass using high-fidelity terrain index/vertex sheets with the index count clamped to
     * active sheet capacity, aligned down to whole triangles.
     */
    void DrawTriangles();

    /**
     * Primary vtable slot 7. Draws one terrain pass under a caller-chosen technique, gated on `ren_Terrain`. Selects
     * the `terrain` effect and the technique named in the params block.
     */
    void CondDrawTerrainTechnique(const STerrainTechniqueDrawParams& params) override;

    /**
     * Primary vtable slot 13. Runs one full opaque terrain pass: rebinds every terrain-lighting shader var with no
     * shadow source, re-selects the `terrain` effect, selects the caller-provided technique.
     */
    void DrawTerrain(std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture, const fa::string* techniqueName) override;

    /**
     * Primary vtable slot 14. Debug overlay, gated on `ren_ShowDirtyTerrain`. Sets the prim batcher up for the
     * `primbatcher` effect's `TAlphaBlendLinearSampleNoDepth` technique.
     */
    void DrawDirtyTerrain(CD3DPrimBatcher* batcher) override;

    /**
     * Draws shoreline vertex-sheet geometry through `water2/TShoreline`,
     * binding camera matrices and current terrain water elevation.
     */
    static void DrawShoreline(const Shoreline* shoreline, const GeomCamera3* camera);

    IWldTerrainRes* mTerrainResource = nullptr;
    std::int32_t mViewportOriginX = 0;
    std::int32_t mViewportOriginY = 0;
    std::int32_t mViewportWidth = 0;
    std::int32_t mViewportHeight = 0;
    std::int32_t mViewportRenderWidth = 0;
    std::int32_t mViewportRenderHeight = 0;
    GeomCamera3* mCamera = nullptr;
    std::uint32_t mSkirtStartIndex = 0u;
    std::uint32_t mSurfaceEndVertex = 0u;
    std::uint32_t mSkirtEndIndex = 0u;
    std::int32_t mSkirtEndVertex = 0;
    std::int32_t mSkirtBaseVertex = 0;

    scfa::core::FastVectorN<TerrainDecalDrawCommand, 500> mDecalDrawCommands;
    CTesselator* mTesselator = nullptr;
    Shoreline mShoreline;
    CD3DVertexSheet* mTerrainVertexSheet = nullptr;
    CD3DIndexSheet* mTerrainIndexSheet = nullptr;
    /**
     * Added in our engine implementation in the padding (ren_TerrainGpuBuffers): 1 while the two
     * sheets above live in GPU memory, 2 added until their first upload.
     */
    std::uint32_t mTerrainSheetState = 0u;

    scfa::core::FastVectorN<CWldSplat::SplatVertex, 10000> mSplatVertices;
    CD3DVertexSheet* mDynamicVertexSheet = nullptr;
    CD3DIndexSheet* mDynamicIndexSheet = nullptr;
    VTransform mTerrainTransform;
  };

  /**
   * Releases the high-fidelity terrain's process-wide shared resources: the texture batcher, the water surface, and the
   * noise-fill / cubic-blend / grid textures. See REN_ReleaseTerrainSharedResources.
   */
  void ReleaseHighFidelityTerrainSharedResources() noexcept;
} // namespace moho
