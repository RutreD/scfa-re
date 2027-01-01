// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <vector>

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/Vector.h"
#include "moho/mesh/MeshDepthFirst.h"

namespace scfa::gal
{
  class IndexBuffer;
  class VertexBuffer;
  class VertexFormat;
  struct MeshVertex;
} // namespace scfa::gal

namespace moho
{
  class MeshInstance;
  class MeshLOD;
  class RScmResource;
  struct SkinPaletteEntry;

  /**
   * Base mesh batch interface/state shared by software/hardware batch implementations.
   *
   * Address evidence:
   */
  class MeshBatch
  {
  public:
    /**
     * Initializes base batch state, counters, remap storage and resource handles.
     */
    MeshBatch();

    /**
     * Releases batch handles/remap buffers and base resource ownership.
     */
    virtual ~MeshBatch();

    /**
     * Seeds per-batch metadata from mesh/resource input and prepares remap state.
     */
    virtual void Initialize(
      const MeshLOD* lod,
      bool remapToReferenceResource,
      std::shared_ptr<RScmResource> referenceResource,
      std::shared_ptr<RScmResource> currentResource
    );

    [[nodiscard]] virtual std::int32_t GetBoneCount() const;

    [[nodiscard]] virtual std::int32_t GetAttachCount() const;

    /**
     * Dispatches instance rendering in derived-defined batch slices. `reflectedOnly` is the reflection pass: when set,
     * `FillBatch` packs only instances whose `MeshInstance::isReflected` flag is still on.
     */
    virtual void Render(const fa::vector<MeshInstance*>& meshInstances, bool reflectedOnly);

    /**
     * Added in our engine implementation (ren_MeshAutoLod): the next Render draws generated level
     * `level` - 1, or the model's own triangles for 0 or a level this batch doesn't hold. Render
     * goes back to the model's own triangles when it is done.
     */
    void SelectAutoLevel(std::uint8_t level) noexcept;

    /**
     * Added in our engine implementation: the triangles the next Render draws for each model.
     */
    [[nodiscard]] std::int32_t DrawnTriangles() const noexcept
    {
      return mDrawRange.count != 0U ? static_cast<std::int32_t>(mDrawRange.count / 3U) : mTriangleCount;
    }

    /**
     * A run of indices in the batch's index buffer.
     */
    struct IndexRange
    {
      std::uint32_t first = 0U;
      std::uint32_t count = 0U;
    };

  protected:
    /**
     * Slots 5-9 in MeshBatch vtable (implemented by concrete batchers).
     */
    virtual void PrepareBatch(std::int32_t instanceCount) = 0;
    virtual void BindBuffers() = 0;
    virtual void EndBatch() = 0;
    virtual void DrawBatch(std::int32_t packedCount) = 0;
    virtual std::int32_t FillBatch(MeshInstance**& current, MeshInstance** end, bool reflectedOnly) = 0;

  public:
    std::uint8_t mUseBoneRemap;
    std::shared_ptr<RScmResource> mCurrentResource;
    std::int32_t mVertexCount;
    std::int32_t mIndexCount;
    std::int32_t mTriangleCount;
    std::int32_t mBoneCount;
    std::int32_t mAttachCount;
    std::int32_t mMaxInstancesPerDraw;
    std::int32_t mActiveInstanceBudget;
    fa::vector<std::int32_t> mBoneRemapIndices;
    std::uint8_t mUseSecondaryData;
    std::int32_t mParameterAnnotation;
    std::shared_ptr<scfa::gal::VertexFormat> mVertexFormat; // the batch's vertex declaration
    std::shared_ptr<scfa::gal::IndexBuffer> mIndexBuffer;   // the batch's static index buffer
    /**
     * Added in our engine implementation (ren_MeshAutoLod): the generated levels' indices, which follow
     * the model's own in the index buffer, and the run the next draw takes (count 0: the model's own).
     */
    std::vector<IndexRange> mAutoLevelRanges;
    IndexRange mDrawRange{};
    std::uint8_t mDrawLevel = 0U;
    depthfirst::OwnPassDrawn mOwnPassDrawn; // added in our engine implementation (ren_MeshDepthAhead)
  };

  /**
   * Hardware (GPU-instanced) mesh batch backend.
   *
   * Overrides the destructor, `Initialize`, `PrepareBatch`, `BindBuffers`,
   * `EndBatch`, `DrawBatch` and `FillBatch`; inherits `GetBoneCount`,
   * `GetAttachCount` and `Render` from `MeshBatch`.
   *
   * Owns a static (all-instances) vertex buffer, a dynamic (per-instance)
   * vertex buffer and a CPU scratch buffer for per-instance vertex staging.
   * `Initialize` also creates the base's vertex format and static index buffer.
   */
  class HardwareMeshBatch : public MeshBatch
  {
  public:
    /**
     * Base `MeshBatch` construction, this class's vptr, the derived buffer handles and scratch pointer null, then
     * `Initialize` with the two by-value resources to build the GPU buffers.
     */
    HardwareMeshBatch(
      const MeshLOD* lod,
      bool remapToReferenceResource,
      std::shared_ptr<RScmResource> referenceResource,
      std::shared_ptr<RScmResource> currentResource
    );

    /**
     * Destroys one `HardwareMeshBatch`: releases this batch's own GPU resources through `ReleaseGpuResources`, then -
     * implicitly, via the per-member and base-class teardown the compiler inserts after this body.
     */
    ~HardwareMeshBatch() override;

    /**
     * Runs base `MeshBatch::Initialize` to seed counters from the mesh resource, then builds the GPU static index
     * buffer (verbatim copy of the SCM 16-bit index data), the GPU vertex declaration.
     */
    void Initialize(
      const MeshLOD* lod,
      bool remapToReferenceResource,
      std::shared_ptr<RScmResource> referenceResource,
      std::shared_ptr<RScmResource> currentResource
    ) override;

    // --- Concrete backend slot overrides (bodies out of this pass's scope) ---
    void PrepareBatch(std::int32_t instanceCount) override;
    void BindBuffers() override;
    void EndBatch() override;
    void DrawBatch(std::int32_t packedCount) override;
    /**
     * Packs one draw call's worth of per-instance vertex records out of `[current, end)`, fills the global GPU skinning
     * palettes for skinned batches.
     */
    std::int32_t FillBatch(MeshInstance**& current, MeshInstance** end, bool reflectedOnly) override;

    // --- Additions made in our engine implementation ---------------------------
    //
    // The bone palette texture: when the mesh effect is compiled with
    // FAF_BONE_TEXTURE it reads the skinning palette from a vertex texture
    // instead of the two 80-entry shader-constant arrays, which lifts the cap
    // of 80 / bones instances per skinned draw. MeshRenderer::Batch writes
    // every skinned instance's bones up front; see BonePaletteTexture in
    // HardwareMeshBatch.cpp.

    /**
     * True when the loaded mesh effect reads its bones from the texture.
     */
    [[nodiscard]] static bool UsesBoneTexture();

    /**
     * Empties the texture down to its identity block, for a new batch map.
     */
    static void BeginBonePalettes();

    /**
     * ren_MeshParallelRecords: whether `PrepareBonePalettes` wants every bucket, not only the skinned ones.
     */
    [[nodiscard]] static bool PreparesRecords();

    /**
     * One instance's part of that, on a worker: its bones, and its vertex record where `boneBase` says they are.
     */
    void WriteBones(const MeshInstance& instance, SkinPaletteEntry* texels) const;
    void FormatPlaced(const MeshInstance& instance, std::uint8_t dissolve, std::uint8_t* record) const;

    /**
     * Writes the bones of every posed instance of one skinned bucket.
     */
    void PrepareBonePalettes(const fa::vector<MeshInstance*>& instances);

    /**
     * Sends the bones written since the last upload to the GPU.
     */
    static void UploadBonePalettes();

    /**
     * Added in our engine implementation (ren_FarTrees): the record that a draw of this unskinned batch reads for
     * `instance` where it now stands, RecordStride() bytes, and the draws of `count` such records.
     */
    [[nodiscard]] static std::uint32_t RecordStride();
    void FormatRecord(const MeshInstance& instance, std::uint8_t* record) const;
    void RenderRecords(const std::uint8_t* records, std::int32_t count);

    /**
     * Releases the default-pool resources all hardware batches share - the bone palette texture and the per-instance
     * ring buffer - ahead of a device reset or shutdown. Both are rebuilt on first use.
     */
    static void ReleaseSharedBuffers();

  private:
    /**
     * Added in our engine implementation. How many instances one draw may carry: the budget `Initialize` derived, or,
     * for a skinned batch reading the bone palette texture, the device's primitive cap.
     */
    [[nodiscard]] std::int32_t InstanceCap(bool boneTexture) const;

    /**
     * The parts of an instance's vertex record that don't depend on its bones, and an unskinned one's transform.
     */
    void StageLook(const MeshInstance& instance, std::uint8_t dissolve, scfa::gal::MeshVertex& staging) const;
    static void StagePlace(const MeshInstance& instance, scfa::gal::MeshVertex& staging);

    /**
     * Releases every GPU-resource handle this batch owns - the base batch's index buffer and vertex declaration
     * handles, and this batch's own static and dynamic vertex buffers.
     */
    void ReleaseGpuResources() noexcept;

  public:
    /**
     * Static (all-instances) GPU vertex buffer built in Initialize.
     */
    std::shared_ptr<scfa::gal::VertexBuffer> mStaticVertexBuffer;
    /**
     * Dynamic (per-instance) GPU vertex buffer grown by PrepareBatch.
     * FAF: stays empty; the records go to the shared instance ring buffer.
     */
    std::shared_ptr<scfa::gal::VertexBuffer> mDynamicVertexBuffer;
    /**
     * CPU scratch buffer for per-instance vertex staging.
     */
    void* mScratchVertexData = nullptr;
    /**
     * Added in our engine implementation (ren_WreckGlow): the mesh is a wreck's, by its shader.
     */
    bool mIsWreckage = false;
    /**
     * Added in our engine implementation (ren_ModernProps): a missile's, unit's or effect's mesh, not a map's.
     */
    bool mIsNoProp = false;
    /**
     * Added in our engine implementation: names this batch in the instances whose bones a frame wrote for it; an
     * address would name a later batch too.
     */
    std::uint32_t mBoneBatchId = 0;
  };

  class MeshInstance;
  /**
   * ren_RayTracing: `meshInstance`'s world transform per bone under `batch` (HardwareMeshBatch.cpp).
   */
  bool MeshInstanceRayTransforms(
    const MeshBatch& batch,
    MeshInstance& meshInstance,
    std::vector<std::array<float, 12>>& out
  );
} // namespace moho
