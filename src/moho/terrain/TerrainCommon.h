// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"

namespace moho
{
  class RD3DTextureResource;
  class IWldTerrainRes;
  struct GeomCamera3;
  class ID3DRenderTarget;
  class Shadow;
  class CD3DPrimBatcher;
  class CD3DDynamicTextureSheet;
  class CD3DIndexSheet;
  class CD3DVertexSheet;
  /**
   * Slot 7's argument block. Its single owning definition lives in
   * MediumFidelityTerrain.h, which includes this header, so it can only be
   * named here by forward declaration - it is passed by const reference.
   */
  struct STerrainTechniqueDrawParams;
  class CWldTerrainDecal;

  /**
   * One queued terrain-decal draw command, from the medium-fidelity decal draw
   * helpers. Each command carries the index/vertex-sheet sub-range for one
   * decal quad plus the decal object that supplies its animated
   * albedo/spec/normal textures. Element size is exactly 24 bytes; the command
   * lane holds up to 500 inline commands.
   */
  struct TerrainDecalDrawCommand
  {
    std::int32_t startIndex;  // > SD3DIndexRange::startIndex
    std::int32_t indexCount;  // > SD3DIndexRange::indexCount
    std::int32_t startVertex; // > SD3DVertexRange::startVertex (min referenced vertex)
    std::int32_t endVertex;   // > SD3DVertexRange::endVertex
    float alpha;              // > DecalAlpha shader-var value
    CWldTerrainDecal* decal;  // > owning decal (textures + matrices)
  };

  /**
   * The three terrain fidelity levels, as `graphics_Fidelity` encodes them.
   */
  inline constexpr std::int32_t kLowTerrainFidelity = 0;
  inline constexpr std::int32_t kMediumTerrainFidelity = 1;
  inline constexpr std::int32_t kHighTerrainFidelity = 2;

  /**
   * Base of the three terrain renderers. Holds the shared decal mask texture loaded from
   * `/textures/engine/decalMask.dds`. All 15 virtuals are declared here, in the order of their slots.
   */
  class TerrainCommon
  {
  public:
    /**
     * Initializes the vtable and loads the decal mask texture from D3D resources.
     */
    TerrainCommon();

    /**
     * Releases the shared decal-mask texture handle and restores the terrain
     * base vtable lane during teardown.
     */
    virtual ~TerrainCommon();

    /**
     * Primary vtable slot 1. Answers whether this renderer is the given fidelity level. Each of the three
     * implementations is the same four instructions against a different constant -- with N being 0.
     */
    [[nodiscard]] virtual bool IsFidelity(std::int32_t fidelity) const = 0;

    /**
     * Binds one terrain-resource owner lane and initializes fidelity-specific
     * terrain runtime state.
     */
    [[nodiscard]] virtual bool Create(IWldTerrainRes* terrainResource) = 0;

    /**
     * Primary vtable slot 3. Builds the fidelity-specific device resources the terrain needs - vertex/index sheets,
     * effect handles and, on high fidelity, the shoreline - and reports whether the renderer came up.
     */
    [[nodiscard]] virtual bool Init() = 0;

    /**
     * Primary vtable slot 4. Releases everything `Init` built, in the reverse order. High fidelity tears its shoreline
     * down first.
     */
    virtual void Destroy() = 0;

    /**
     * Primary vtable slot 5. Per-frame render-context update: stores the camera and 6-int viewport block, derives a
     * dirty flag from edit-mode/camera-transform changes, and - when dirty (or forced) and not a minimap pass.
     */
    virtual void UpdateRenderContext(
      std::int32_t gameTick,
      float deltaSeconds,
      GeomCamera3* camera,
      const std::int32_t* viewportBlock,
      bool minimapPass,
      std::int32_t forceRegenerate
    ) = 0;

    /**
     * Primary vtable slot 6. Depth-only terrain pass, drawn into the shadow map's depth target. Dispatched from
     * `Shadow::RenderShadowMap`, which calls it through this slot with the light camera before the mesh depth pass.
     */
    virtual void DrawTerrainDepth(const GeomCamera3& camera) = 0;

    /**
     * Primary vtable slot 7. Draws the terrain with a technique chosen by the caller rather than a literal.
     */
    virtual void CondDrawTerrainTechnique(const STerrainTechniqueDrawParams& params) = 0;

    /**
     * Primary vtable slot 8. The terrain normal/decal render pass - the one that actually draws the terrain surface.
     * Binds terrain lighting for the shadow context.
     */
    virtual bool DrawNormals(
      std::int32_t gameTick,
      float deltaSeconds,
      const std::shared_ptr<ID3DRenderTarget>& terrainNormalTexture,
      Shadow* shadowContext
    ) = 0;

    /**
     * Primary vtable slot 9. Fills the off-screen terrain-normal buffer that `WRenViewport::TransformTerrainNormals`
     * samples for its `TCreateBasis` pass. Low fidelity does not need the buffer and keeps this an empty hook.
     */
    virtual void DrawTerrainNormal(std::int32_t gameTick, float deltaSeconds) = 0;

    /**
     * Primary vtable slot 10. Issues the water alpha-mask lane - the shoreline waterline band - for the active terrain
     * camera, through whichever `waterFidelity` path is selected.
     */
    virtual void DrawWaterLine(std::int32_t gameTick, float deltaSeconds) = 0;

    /**
     * Primary vtable slot 11. Issues the frame's water surface pass through the active WaterSurface fidelity, after
     * whatever per-fidelity viewport setup that path needs. Dispatched from `WRenViewport::RenderWater`.
     */
    virtual void DrawWaterTerrain(
      std::int32_t tick,
      float tickLerp,
      std::shared_ptr<ID3DRenderTarget> refractionTexture,
      std::shared_ptr<ID3DRenderTarget> reflectionTexture
    ) = 0;

    /**
     * Primary vtable slot 12. Emits the terrain skirt geometry - the vertical band that closes the gap between the
     * terrain grid edge and the world bounds - for whichever fidelity path is active.
     */
    virtual void DrawTerrainSkirt() = 0;

    /**
     * Primary vtable slot 13. Runs one full opaque terrain pass: rebinds every terrain-lighting shader var with no
     * shadow source, re-selects the `terrain` effect, selects the caller-provided technique.
     */
    virtual void
    DrawTerrain(std::shared_ptr<CD3DDynamicTextureSheet> overlayTexture, const fa::string* techniqueName) = 0;

    /**
     * Primary vtable slot 14. Debug overlay, gated on the fidelity-specific "show dirty terrain" toggle. Draws one
     * height-conforming quad over every entry of the terrain resource's debug dirty-rectangle list that overlaps.
     */
    virtual void DrawDirtyTerrain(CD3DPrimBatcher* batcher) = 0;

    /**
     * Added in our engine implementation (ren_GroundSunOnce): draws the ground's sun term into the bound target's
     * alpha; false when this terrain has no such pass.
     */
    virtual bool DrawGroundSun(
      Shadow* /*shadowContext*/
    )
    {
      return false;
    }

    std::shared_ptr<RD3DTextureResource> mDecalMask{};
  };

  /**
   * Added in our engine implementation: whether the heights moved since `terrain` last asked
   * (HeightFieldRevision), the first ask answering yes.
   */
  [[nodiscard]] bool TerrainHeightsMoved(const void* terrain);

  /**
   * Submits one indexed triangle-list draw over terrain vertex/index sheets, clamping its index range against
   * `indexSheet`'s active capacity and aligning down to whole triangles.
   */
  void DrawTerrainIndexedRange(
    CD3DVertexSheet* vertexSheet,
    CD3DIndexSheet* indexSheet,
    std::int32_t startIndex,
    std::int32_t indexCount,
    std::int32_t startVertex,
    std::int32_t endVertex
  );

  /**
   * Submits one indexed triangle-list draw for a queued terrain decal command,
   * clamping its index range against `indexSheet`'s active capacity.
   */
  inline void SubmitTerrainDecalDraw(
    CD3DVertexSheet* const vertexSheet,
    CD3DIndexSheet* const indexSheet,
    const TerrainDecalDrawCommand& command
  )
  {
    DrawTerrainIndexedRange(
      vertexSheet, indexSheet, command.startIndex, command.indexCount, command.startVertex, command.endVertex
    );
  }
} // namespace moho
