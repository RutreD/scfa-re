// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/gal/Matrix.h"
#include "legacy/containers/String.h"
#include "moho/render/camera/VTransform.h"
#include "moho/terrain/TerrainCommon.h"
#include "moho/terrain/splat/CWldSplat.h"

namespace scfa::gal
{
  class Texture;
}

namespace moho
{
  class CD3DRenderTarget;
  class ID3DRenderTarget;
  class CWldTerrainDecal;
  class MeshRenderer;

  class CD3DDynamicTextureSheet;
  class CD3DIndexSheet;
  class CD3DPrimBatcher;
  class CD3DVertexSheet;
  class CTesselator;
  struct GeomCamera3;
  class IWldTerrainRes;

  /**
   * Draw parameters for one terrain technique pass - the argument block of
   * `IRenTerrain::CondDrawTerrainTechnique`, shared by every fidelity class
   * that overrides it.
   */
  struct STerrainTechniqueDrawParams
  {
    fa::string mTechniqueName;
    VMatrix4 mProjection;
    VMatrix4 mView;
  };

  /**
   * Medium-fidelity terrain renderer runtime.
   */
  class MediumFidelityTerrain : public TerrainCommon
  {
  public:
    /**
     * Initializes medium-fidelity terrain ownership lanes and both inline
     * patch-index vector stores.
     */
    MediumFidelityTerrain();

    /**
     * Tears down medium-fidelity terrain resources, restores inline vector
     * storage ownership, and then dispatches base teardown.
     */
    ~MediumFidelityTerrain() override;

    /**
     * Runs the medium-fidelity terrain destructor lane and conditionally frees
     * the object storage when the delete flag requests heap release.
     */
    static MediumFidelityTerrain* DeleteWithFlag(MediumFidelityTerrain* object, std::uint8_t deleteFlags) noexcept;

    /**
     * Primary vtable slot 1.
     *
     * Reports medium fidelity, which `IRenTerrain::Create` encodes as level 1.
     */
    [[nodiscard]] bool IsFidelity(std::int32_t fidelity) const override;

    /**
     * Binds the terrain resource, clears shared medium-fidelity water/texture
     * helper lanes, then dispatches initialization.
     */
    bool Create(IWldTerrainRes* terrainResource) override;

    /**
     * Releases all owned tesselator/sheet lanes and clears the shared decal
     * mask ownership handle.
     */
    void Destroy() override;

    /**
     * Rebuilds medium-fidelity terrain tessellation/sheet lanes, fills dynamic
     * quad index buffers, and lazily initializes runtime texture helpers.
     */
    [[nodiscard]] bool Init() override;

    /**
     * Binds terrain shader texture lanes, writes terrain scale + viewport normalization constants, and forwards the
     * optional terrain-normal texture weak handle into the active terrain effect.
     */
    void LoadShaderVars(const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture);

    /**
     * Selects the `terrain` effect and binds all lighting shader vars from the active camera
     * (view/proj/half-angle/camera dir+pos) and terrain resource (lighting multiplier, sun dir/ambience/color,.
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
     * Draws one terrain triangle-list pass using `mTerrainIndexSheet` and `mTerrainVertexSheet` with
     * `(start=0, base=0)` and the index count clamped to active sheet capacity, aligned down to whole triangles.
     */
    void DrawTriangles();

    /**
     * Runs one full opaque terrain pass: rebinds lighting shader vars (no shadow source), selects the `terrain` effect
     * + caller technique, binds the overlay texture, loads the base terrain shader vars.
     */
    void DrawTerrain(std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture, const fa::string* techniqueName) override;

    /**
     * Dispatches the shared medium-fidelity water alpha-mask lane for the
     * active terrain camera.
     */
    void DrawWaterLine(std::int32_t gameTick, float deltaSeconds) override;

    /**
     * Primary vtable slot 8 (RTTI dump slot 8). The terrain normal/decal render pass. Binds terrain lighting for the
     * shadow context.
     */
    bool DrawNormals(
      std::int32_t gameTick,
      float deltaSeconds,
      const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
      Shadow* shadowContext
    ) override;

    /**
     * Primary vtable slot 9 (RTTI dump slot 9). Debug normal-visualization pass invoked from DrawNormals under
     * `ren_ShowNormals`.
     */
    void DrawTerrainNormal(std::int32_t gameTick, float deltaSeconds) override;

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
     * Primary vtable slot 6.
     *
     * Depth-only terrain pass through the `TTerrainDepth` technique.
     */
    void DrawTerrainDepth(const GeomCamera3& camera) override;

    /**
     * Issues one terrain-skirt triangle-list draw for the medium-fidelity
     * terrain path when skirt rendering is enabled and index-lane constraints
     * are valid.
     */
    void DrawTerrainSkirt() override;

    /**
     * Primary vtable slot 7. Draws one terrain pass under a caller-chosen technique, gated on `ren_Terrain`.
     * Only the params block is modeled; the dead leading argument has no observable effect.
     */
    void CondDrawTerrainTechnique(const STerrainTechniqueDrawParams& params) override;

    /**
     * Primary vtable slot 14. Debug overlay pass (`ren_ShowDirtyTerrain`).
     */
    void DrawDirtyTerrain(CD3DPrimBatcher* primBatcher) override;

  private:
    /**
     * Draws every queued decal command whose decal type matches `decalType`. Selects the caller technique (or
     * `TDecalOverDraw` under `ren_DecalOverDraw`), then for each matching command binds the decal texture matrix.
     */
    void DrawDecalPass(std::int32_t gameTick, float lod, std::int32_t decalType, const char* techniqueName);

    /**
     * Uploads the composited splat-vertex lane into the overlay vertex sheet, selects the `TSplats` technique, binds
     * the shared texture-batcher composite texture into the decal albedo lane.
     */
    void DrawSplatComposite();

    /**
     * Draws every queued decal command of glowing type (`mType == 6`) with the `TDecalsGlow` technique (or
     * `TDecalOverDraw` under `ren_DecalOverDraw`): binds the decal matrix, slot-0 albedo texture, and decal alpha.
     */
    void DrawGlowingDecals(std::int32_t gameTick, float lod);

    /**
     * Draws the normal-mapped decal commands (`mType == 2`, stopping at the first `mType == 7` sentinel).
     */
    void DrawNormalMappedDecals(std::int32_t gameTick, float lod);

  public:
    IWldTerrainRes* mTerrainResource;
    std::int32_t mViewportOriginX;
    std::int32_t mViewportOriginY;
    std::int32_t mViewportWidth;
    std::int32_t mViewportHeight;
    std::int32_t mViewportRenderWidth;
    std::int32_t mViewportRenderHeight;
    GeomCamera3* mCamera;
    std::uint32_t mSkirtStartIndex = 0u;
    std::uint32_t mSurfaceEndVertex = 0u;
    std::uint32_t mSkirtEndIndex = 0u;
    std::int32_t mSkirtEndVertex = 0;
    std::int32_t mSkirtBaseVertex = 0;
    scfa::core::FastVectorN<TerrainDecalDrawCommand, 500> mDecalDrawCommands;
    CTesselator* mTesselator;
    CD3DVertexSheet* mTerrainVertexSheet;
    CD3DIndexSheet* mTerrainIndexSheet;
    scfa::core::FastVectorN<CWldSplat::SplatVertex, 10000> mSplatVertices;
    CD3DVertexSheet* mOverlayVertexSheet;
    CD3DIndexSheet* mOverlayIndexSheet;
    VTransform mOverlayTransform;
  };

  /**
   * Releases the medium-fidelity terrain's process-wide shared resources: the texture batcher, the water surface, and
   * the noise-fill / cubic-blend / grid textures. See REN_ReleaseTerrainSharedResources.
   */
  void ReleaseMediumFidelityTerrainSharedResources() noexcept;
} // namespace moho
