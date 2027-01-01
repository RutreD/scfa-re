// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/gal/Effect.hpp"
#include "legacy/containers/String.h"

namespace scfa
{
  class BinaryReader;
  class BinaryWriter;
} // namespace scfa

namespace scfa::gal
{
  class DepthStencilTarget;
  class IndexBuffer;
  class RenderTarget;
  class Texture;
  class VertexBuffer;
  class VertexFormat;
} // namespace scfa::gal

namespace moho
{
  class BoundaryRenderer;
  class CD3DPrimBatcher;
  class CHeightField;
  class IRenderWorldView;
  class IWldTerrainRes;
  class RangeRenderer;
  class STIMap;
  class VisionRenderer;
  struct GeomCamera3;

  class CartographicDecal
  {
  public:
    /**
     * Initializes one cartographic decal payload object and installs the
     * decal runtime vtable lane.
     */
    CartographicDecal();

    virtual ~CartographicDecal() = default;

  public:
    float mVertexData[9]{};
  };

  struct CartographicDecalNode
  {
    CartographicDecalNode* mNext;
    CartographicDecalNode* mPrev;
    CartographicDecal mDecal;
  };

  struct CartographicDecalList
  {
    void* mAllocatorCookie;
    CartographicDecalNode* mDecalSentinel;
    std::int32_t mDecalCount;
  };

  class CartographicDecalBatch
  {
  public:
    /**
     * Copy-constructs one cartographic decal batch, retaining shared render
     * handles and deep-copying the intrusive decal payload list.
     */
    CartographicDecalBatch(const CartographicDecalBatch& other);

    CartographicDecalBatch(std::uint32_t version, scfa::BinaryReader& reader);

    /**
     * Tears down one cartographic decal-batch lane by clearing active decal nodes, releasing retained resource handles,
     * and restoring inline string lanes to empty state.
     */
    virtual ~CartographicDecalBatch();

    /**
     * Clears one cartographic decal-batch payload in place, releasing retained handles and intrusive decal nodes, then
     * marks the decal vertex stream dirty for the next resource rebuild.
     */
    void Shutdown();

    void Write(scfa::BinaryWriter& writer);

    /**
     * Reads the technique name (defaulting to `"Decal"` for legacy map versions < 0x3C), the texture resource path, the
     * decal count, and each decal's nine-float instance payload.
     */
    void Read(std::uint32_t version, scfa::BinaryReader& reader);

    /**
     * Ensures cartographic decal GPU resources and texture state exist, uploads dirty decal instance vertices, binds
     * the cartographic effect, and draws one instanced quad pass for each technique pass.
     */
    void Render(const GeomCamera3& camera);

    /**
     * Lazily creates the cartographic decal vertex declaration, quad vertex
     * buffer, dynamic decal-instance buffer, and quad index buffer.
     */
    void InitializeRenderResources();

    /**
     * Lazily resolves the decal texture resource named by the texture-path
     * string lane and retains its base GAL texture handle.
     */
    void ResolveDecalTexture();

    /**
     * Uploads each decal node's nine-float instance payload into the dynamic
     * decal vertex buffer when the dirty flag is set.
     */
    void UploadDecalVerticesIfDirty();

  public:
    fa::string mTechniqueName;
    fa::string mTexturePath;
    std::shared_ptr<scfa::gal::Texture> mDecalTexture;
    std::shared_ptr<scfa::gal::VertexFormat> mVertexFormat;
    std::shared_ptr<scfa::gal::VertexBuffer> mQuadVertexBuffer;
    std::shared_ptr<scfa::gal::VertexBuffer> mInstanceVertexBuffer;
    std::shared_ptr<scfa::gal::IndexBuffer> mIndexBuffer;
    bool mNeedsVertexUpload;
    CartographicDecalList mDecals;
  };

  struct CartographicListNode
  {
    CartographicListNode* mNext;
    CartographicListNode* mPrev;
    CartographicDecalBatch mBatch;
  };

  class Cartographic
  {
  public:
    /**
     * Initializes cartographic render-state defaults, color lanes, and one
     * self-linked list sentinel used by cartographic runtime storage.
     */
    Cartographic();

    /**
     * Shuts down all cartographic render resources, releases retained handles,
     * clears decal-batch storage, and deletes the list sentinel.
     */
    virtual ~Cartographic();

    /**
     * Clears cartographic decal batches, releases render/runtime handles, resets
     * projection state, and marks the runtime uninitialized.
     */
    void Shutdown();

    /**
     * Returns whether the cartographic runtime lane has been initialized.
     */
    [[nodiscard]] bool IsInitialized() const;

    /**
     * Writes the cartographic decal-batch count lane and then serializes each
     * intrusive decal batch node in list order.
     */
    void WriteDecals(scfa::BinaryWriter& writer);

    /**
     * Clears the cartographic decal-batch list, reads the batch count lane from the stream, and then deserializes each
     * batch through the `CartographicDecalBatch(version, reader)` constructor.
     */
    void ReadDecals(std::uint32_t version, scfa::BinaryReader& reader);

    /**
     * Resolves the cartographic shader from the active D3D device resources
     * and returns the backing GAL effect handle.
     */
    [[nodiscard]] std::shared_ptr<scfa::gal::Effect> GetEffect();

    /**
     * Creates the screen-frame quad GPU resources, then hands the terrain resource plus its topographic sample count
     * and its five hypsometric palette entries to `InitializeTerrain`.
     */
    void Initialize(
      IWldTerrainRes* terrain,
      std::uint32_t hypsometricColor0,
      std::uint32_t hypsometricColor1,
      std::uint32_t hypsometricColor2,
      std::uint32_t hypsometricColor3,
      std::uint32_t hypsometricColor4
    );

    /**
     * Draws one complete cartographic ("strategic") view for one device head: forces strategic icons on for the
     * duration, clears the caller's colour and depth pair, sets the world view's viewport rect.
     */
    void Render(
      unsigned int headIndex,
      std::int32_t gameTick,
      float deltaFrame,
      IRenderWorldView* worldView,
      RangeRenderer* rangeRenderer,
      VisionRenderer* visionRenderer,
      BoundaryRenderer* boundaryRenderer,
      std::shared_ptr<scfa::gal::RenderTarget> colorTarget,
      std::shared_ptr<scfa::gal::DepthStencilTarget> depthStencilTarget,
      std::shared_ptr<CD3DPrimBatcher> primBatcher
    );

  private:
    /**
     * Forwards one cartographic particle-render pass into the global world
     * particle renderer with fixed water/suppress flags.
     */
    void RenderParticles(std::int32_t tick, float frameAlpha, const GeomCamera3& camera);

    /**
     * Creates the cartographic frame vertex declaration, the four-vertex frame vertex buffer and the shared six-index
     * quad index buffer, then uploads the two-triangle index list into the latter.
     */
    void InitializeFrame();

    /**
     * Derives the cartographic shader coefficient lanes and the elevation band from the active terrain heightfield's
     * tier-0 bounds and the map's water configuration, stores the hypsometric palette.
     */
    void InitializeTerrain(
      IWldTerrainRes* terrain,
      std::int32_t topographicSamples,
      std::uint32_t hypsometricColor0,
      std::uint32_t hypsometricColor1,
      std::uint32_t hypsometricColor2,
      std::uint32_t hypsometricColor3,
      std::uint32_t hypsometricColor4
    );

    /**
     * Builds the three cartographic lookup textures: the half-float elevation map sampled off the heightfield at grid
     * resolution, the 256x1 hypsometric colour ramp.
     */
    void InitializeTerrainTextures(
      const CHeightField& heightField,
      std::int32_t gridWidth,
      std::int32_t gridHeight,
      std::int32_t topographicSamples
    );

    /**
     * Paints the cartographic terrain into the currently bound offscreen frame: clears it to opaque black.
     */
    void RenderTerrainStage0(const GeomCamera3& camera, bool mirrored);

    /**
     * Composites the offscreen cartographic frame back onto the head. Clears the head to opaque black, uploads a
     * screen-space quad covering the head's render target (half-texel corrected, `z = rhw = 1`).
     */
    void RenderTerrainStage1(std::int32_t headIndex, std::shared_ptr<scfa::gal::RenderTarget> colorTarget);

    /**
     * Binds this view's hypsometric ramp into the shared `"mesh"` effect and makes that effect current, then rebuilds
     * the global mesh batch map for the frame and draws it through the mesh renderer's cartographic pass.
     */
    void RenderMeshes(std::int32_t gameTick, float deltaFrame, const GeomCamera3& camera);

  public:
    /**
     * Runtime-initialized flag. Cleared by the ctor and Shutdown, set by
     * Initialize once terrain textures/buffers exist.
     */
    bool mInitialized;

    /**
     * Reciprocal grid dimensions used by the cartographic shader, bound to the
     * "gridSizeCoeff" effect variable. InitializeTerrain writes
     * {1/(w>>1), 1/(h>>1), 0, 1}.
     */
    float mGridSizeCoeff[4];

    /**
     * Reciprocal terrain dimensions bound to the "terrainSizeCoeff" effect
     * variable. InitializeTerrain writes {(w>>1)/(width-1), (h>>1)/(height-1), 0, 1}.
     */
    float mTerrainSizeCoeff[4];

    /**
     * Height-word-to-world scale for elevation sampling ("terrainHeightScale").
     */
    float mTerrainHeightScale;

    /**
     * Elevation bounds of the tier box ("elevMaximum"/"elevMinimum"). Passed to
     * MeshRenderer::RenderCartographic (max = 3rd arg, min = 2nd arg).
     */
    float mElevMaximum;
    float mElevMinimum;

    /**
     * Whether the heightfield supplies explicit surface/water elevation bounds.
     * Gates the elevation-ramp texture build.
     */
    bool mHasElevationBounds;

    /**
     * Surface/water/default elevations. Surface is the RenderCartographic 1st
     * arg; Shutdown zeros all three.
     */
    float mSurfaceElevation;
    float mWaterElevation;
    float mDefaultElevation;

    /**
     * Hypsometric tint palette (ARGB), initialized to opaque black (0xFF000000)
     * by the ctor and filled from GetHypsometricColor(0..4) in InitializeTerrain.
     */
    std::int32_t mHypsometricColors[5];

    /**
     * Intrusive decal-batch list sentinel + node count.
     */
    CartographicListNode* mListSentinel;
    std::int32_t mBatchCount;

    /**
     * GPU resource handles, all lazily created by InitializeTerrain /
     * InitializeTerrainTextures and released by Shutdown / the dtor.
     */
    std::shared_ptr<scfa::gal::Texture> mTopographicTexture;
    std::shared_ptr<scfa::gal::Texture> mHypsometricTexture;
    std::shared_ptr<scfa::gal::Texture> mElevTexture;
    std::shared_ptr<scfa::gal::VertexFormat> mTerrainVertexFormat;
    std::shared_ptr<scfa::gal::VertexBuffer> mTerrainVertexBuffer;
    std::shared_ptr<scfa::gal::VertexFormat> mFrameVertexFormat;
    std::shared_ptr<scfa::gal::VertexBuffer> mFrameVertexBuffer;
    std::shared_ptr<scfa::gal::IndexBuffer> mQuadIndexBuffer;
  };

  /**
   * Copy-inserts one decal-batch node after the cartographic list sentinel and
   * increments the owning batch count with VC8 list-overflow protection.
   */
  std::int32_t InsertCartographicDecalBatchCopy(const CartographicDecalBatch& sourceBatch, Cartographic& owner);

  /**
   * Added in our engine implementation (water bodies): whether the cartographic textures were
   * built for other water bodies than `map` has now, so the view initializes them again.
   */
  [[nodiscard]] bool CartographicWaterBodiesStale(const STIMap& map) noexcept;
} // namespace moho
