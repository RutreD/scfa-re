// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "moho/render/camera/VTransform.h"
#include "moho/terrain/TerrainCommon.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/terrain/water/WaterSurface.h"

namespace scfa::gal
{
  class Texture;
}

namespace moho
{
  class CD3DIndexSheet;
  class CD3DPrimBatcher;
  class CD3DTextureBatcher;
  class CD3DVertexSheet;
  class CTesselator;
  class CWldTerrainDecal;
  class MeshRenderer;
  class RD3DTextureResource;
  class StratumMaterial;
  struct GeomCamera3;
  struct SNormalMapInfo;
  struct STerrainTechniqueDrawParams;
  class Shadow;

  /**
   * Low-fidelity terrain renderer and sheet-owner runtime.
   */
  class LowFidelityTerrain : public TerrainCommon
  {
  public:
    /**
     * Initializes low-fidelity terrain runtime ownership lanes and both inline
     * patch-index storage vectors.
     */
    LowFidelityTerrain();

    /**
     * Tears down low-fidelity terrain runtime resources and restores inline
     * patch-index storage ownership.
     */
    ~LowFidelityTerrain() override;

    /**
     * Runs the low-fidelity terrain destructor lane and conditionally frees
     * the object storage when the delete flag requests heap release.
     */
    static LowFidelityTerrain* DeleteWithFlag(LowFidelityTerrain* object, std::uint8_t deleteFlags) noexcept;

    /**
     * Primary vtable slot 1.
     *
     * Reports low fidelity, which `IRenTerrain::Create` encodes as level 0.
     */
    [[nodiscard]] bool IsFidelity(std::int32_t fidelity) const override;

    /**
     * Binds the terrain resource, clears shared global terrain-water assets,
     * then dispatches initialization.
     */
    bool Create(IWldTerrainRes* terrainResource) override;

    /**
     * Rebuilds low-fidelity terrain tessellation and render-sheet ownership
     * lanes for the active terrain resource.
     */
    [[nodiscard]] bool Init() override;

    /**
     * Dispatches the shared low-fidelity water alpha-mask lane for the active
     * terrain camera.
     */
    void DrawWaterLine(std::int32_t gameTick, float deltaSeconds) override;

    /**
     * Primary vtable slot 11. Issues the water surface pass for this frame through the active WaterSurface fidelity.
     */
    void DrawWaterTerrain(
      std::int32_t tick,
      float tickLerp,
      std::shared_ptr<ID3DRenderTarget> refractionTexture,
      std::shared_ptr<ID3DRenderTarget> reflectionTexture
    ) override;

    /**
     * Issues one terrain-skirt indexed draw for the low-fidelity terrain path
     * when terrain/skirt flags are enabled and skirt index lanes are valid.
     */
    void DrawTerrainSkirt() override;

    /**
     * Renders the terrain depth-only pass: selects the `TTerrainDepth` technique, binds the camera matrices and
     * tesselator height scale, then issues the single low-fidelity terrain batch.
     */
    void DrawTerrainDepth(const GeomCamera3& camera) override;

    /**
     * Primary vtable slot 7. Draws one terrain pass under a caller-chosen technique. Instruction for
     * instruction the same body as the medium-fidelity override.
     */
    void CondDrawTerrainTechnique(const STerrainTechniqueDrawParams& params) override;

    /**
     * Preserves the low-fidelity terrain normal pass as an intentional no-op
     * hook for this terrain fidelity lane.
     */
    void DrawTerrainNormal(std::int32_t gameTick, float deltaSeconds) override;

    /**
     * Releases one retained shared-control lane passed by the render caller and
     * leaves terrain draw behavior as an empty hook for this fidelity path.
     */
    void DrawTerrain(std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture, const fa::string* techniqueName) override;

    /**
     * Preserves the dirty-terrain pass hook as an intentional no-op for this low-fidelity terrain lane.
     */
    void DrawDirtyTerrain(CD3DPrimBatcher* primBatcher) override;

    /**
     * Releases owned tessellator/render-sheet lanes and drops retained decal
     * mask texture ownership.
     */
    void Destroy() override;

    /**
     * Primary vtable slot. Low-fidelity terrain normal/decal render pass. When terrain rendering is disabled, releases
     * the by-value weak scratch handle and returns false.
     */
    bool DrawNormals(
      std::int32_t gameTick,
      float deltaSeconds,
      const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
      Shadow* shadowContext
    ) override;

    /**
     * Selects the `terrain` effect + `LowFidelityTerrain` technique and binds the camera view/projection matrices,
     * tesselator height scale, terrain scale, every stratum albedo texture + tile lane, and the decal-mask texture.
     */
    void LoadShaderVars();

    /**
     * Selects the `LowFidelityLighting` technique and binds lighting multiplier, sun direction/ambience/color and
     * shadow-fill color from the terrain resource.
     */
    void LoadTerrainLighting(Shadow* shadowContext);

    /**
     * Primary vtable slot 5 (TerrainCommon slot 5). Per-frame render-context update. Stores the camera pointer
     * unconditionally (no `mTerrainResource` null guard, unlike the other two fidelity classes).
     */
    void UpdateRenderContext(
      std::int32_t gameTick,
      float deltaSeconds,
      GeomCamera3* camera,
      const std::int32_t* viewportBlock,
      bool minimapPass,
      std::int32_t forceRegenerate
    ) override;

    IWldTerrainRes* mTerrainResource = nullptr;
    CTesselator* mTesselator = nullptr;
    CD3DVertexSheet* mTerrainVertexSheet = nullptr;
    CD3DIndexSheet* mTerrainIndexSheet = nullptr;
    GeomCamera3* mCamera = nullptr;
    std::uint32_t mSkirtStartIndex = 0u;
    std::uint32_t mTerrainEndVertex = 0u;
    std::uint32_t mSkirtEndIndex = 0u;
    std::int32_t mSkirtEndVertex = 0;
    std::int32_t mSkirtBaseVertex = 0;
    /**
     * Cached copy of `mCamera->tranform`, refreshed unconditionally every call
     * to `Func3` (TerrainCommon.h). The dirty check (position-then-orientation,
     * short-circuit) is exactly `VTransform::Compare`.
     */
    VTransform mCachedCameraTransform;
    scfa::core::FastVectorN<TerrainDecalDrawCommand, 500> mDecalDrawCommands;
    scfa::core::FastVectorN<CWldSplat::SplatVertex, 1000> mSplatVertices;
    CD3DVertexSheet* mDynamicVertexSheet = nullptr;
    CD3DIndexSheet* mDynamicIndexSheet = nullptr;

  private:
    /**
     * Draws the prebuilt terrain batch from `mTerrainIndexSheet` and `mTerrainVertexSheet`. The terrain's indices end
     * where the skirt's start, so `mSkirtStartIndex` is also its index count.
     */
    void DrawTriangles();

    /**
     * Draws every queued decal command whose type equals `decalType`: selects the caller technique (or `TDecalOverDraw`
     * under ren_DecalOverDraw), binds the decal matrix + slot-0 albedo + slot-1 spec textures + decal alpha.
     */
    void DrawDecalPass(std::int32_t gameTick, float lod, std::int32_t decalType, const char* techniqueName);

    /**
     * Draws every glowing decal command (mType == WldTerrainDecalType_Glow) with the `TDecalsGlow` technique (or
     * `TDecalOverDraw`): binds decal matrix + slot-0 albedo + decal alpha, one indexed draw per command.
     */
    void DrawGlowingDecals(std::int32_t gameTick, float lod);

    /**
     * Uploads the composited splat-vertex lane into the dynamic vertex sheet, selects the `LowFidelitySplat` technique,
     * binds the shared texture-batcher composite texture into the decal-albedo lane.
     */
    void DrawSplatComposite();
  };

  extern CD3DTextureBatcher* texture_batcher;

  /**
   * Releases the low-fidelity terrain's process-wide shared resources: the texture batcher, the water surface, and the
   * grid texture. Unlike the other two fidelities this lane owns a single texture.
   */
  void ReleaseLowFidelityTerrainSharedResources() noexcept;

  /**
   * Drops every process-wide terrain resource, high fidelity first, then medium, then low. Each group deletes its
   * texture batcher, runs the water surface's scalar deleting destructor, and drops its shared texture references.
   */
  void REN_ReleaseTerrainSharedResources() noexcept;
} // namespace moho
