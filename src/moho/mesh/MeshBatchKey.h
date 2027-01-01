// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Map.h"
#include "legacy/containers/RbTree.h"
#include "legacy/containers/Vector.h"

namespace moho
{
  class MeshInstance;
  class MeshLOD;

  class MeshBatchKey
  {
  public:
    /**
     * Publishes the RTTI/vtable identity for one mesh-batch key object and
     * leaves the three payload lanes uninitialised.
     */
    MeshBatchKey();

    MeshBatchKey(const MeshBatchKey&) = default;
    MeshBatchKey& operator=(const MeshBatchKey&) = default;

    /**
     * Releases one mesh-batch key object when called as deleting destructor.
     */
    virtual ~MeshBatchKey();

  public:
    std::uint8_t mIsStaticPose;
    /**
     * Added in our engine implementation (ren_MeshAutoLod): 0 for the LOD's own triangles, else the
     * generated level plus one.
     */
    std::uint8_t mAutoLevel = 0U;
    /**
     * Added in our engine implementation (ren_WreckLod): wrecks that only the switch keeps in view, past their
     * blueprint's distance, and few pixels across. The ray-traced scene leaves them out.
     */
    bool mFarWreck = false;

    /**
     * The LOD this bucket batches.
     *
     * `MeshRenderer::Batch` writes the `Mesh::ComputeLOD` result here, and
     * every render pass dereferences it for the bucket's material and hardware
     * batch.
     */
    MeshLOD* mLod;
    float mSortKey;
  };

  /**
   * `std::less<MeshBatchKey>` - the key comparator the batch-bucket map is
   * instantiated with. Orders by `mSortKey`, then by the static-pose flag
   * (unset before set), then by the LOD-key lane, the generated level and the far wrecks.
   *
   * - the LOD-key lane is compared **unsigned**. That lane carries a pointer
   *   value, so the unsigned form is the correct one.
   *
   * The comparator is stateless, which keeps it out of the owning map's size
   * through the empty-base optimisation in `fa::detail::rb_compare_carrier`.
   */
  struct MeshBatchKeyLess
  {
    [[nodiscard]] static bool operator()(const MeshBatchKey& lhs, const MeshBatchKey& rhs) noexcept;
  };

  /**
   * `std::vector<moho::MeshInstance*>` - the batch map's mapped type.
   *
   * `MeshBatch::Render` consumes exactly this type, so the render loops hand a
   * bucket's mapped value straight to it with no cast.
   */
  using MeshBatchInstanceVector = fa::vector<MeshInstance*>;

  /**
   * `std::map<moho::MeshBatchKey, std::vector<moho::MeshInstance*>>`.
   *
   * All red-black mechanics - `_Lbound`, `_Buynode`, `_Insert`, `_Lrotate`,
   * `_Rrotate`, `_Inc`, `_Dec`, `insert`, hinted `insert` and `operator[]` -
   * live in `fa::detail::rb_tree` / `fa::map`, which is the single owner of
   * those addresses. This header no longer re-implements any of them.
   */
  using MeshBatchBucketTree = fa::map<MeshBatchKey, MeshBatchInstanceVector, MeshBatchKeyLess>;

  /**
   * One stored element: `std::pair<const MeshBatchKey, std::vector<MeshInstance*>>`.
   *
   * Both constructors are compiler-generated `std::pair` constructors: they
   * copy the key inline and then copy-construct the `std::vector<MeshInstance*>`
   * payload.
   */
  using MeshBatchBucket = MeshBatchBucketTree::value_type;

  /**
   * Returns the instance vector bucketed under `key`, default-constructing an empty one at the located gap when the key
   * is absent.
   */
  [[nodiscard]] MeshBatchInstanceVector*
  MeshBatchBucketTreeFindOrCreateInstances(const MeshBatchKey& key, MeshBatchBucketTree& tree);

  // Node lanes, all read directly off _Buynode and _Lbound.
} // namespace moho
