// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "moho/mesh/FarTreeChoice.h"

namespace moho
{
  class HardwareMeshBatch;
  class Mesh;
  class MeshBatch;
  class MeshInstance;
  class MeshLOD;
  struct GeomCamera3;
  struct Vector4f;

  extern bool ren_FarTrees;
  extern float ren_FarTreesPixels;

  /**
   * Added in our engine implementation (ren_FarTrees): the trees past the last distance of their blueprint, where
   * whole forests ended at one step of the zoom. A tree that stands still keeps the record its draws read.
   */
  class FarTrees
  {
  public:
    static FarTrees& Get();

    /**
     * The trees of one model. Row `i` of each list belongs to `instances[i]`.
     */
    struct Kind
    {
      const Mesh* mesh = nullptr;
      std::vector<MeshInstance*> instances;
      std::vector<fartrees::Place> places;
      fartrees::Around around;         ///< of all places, also of trees that are gone
      std::vector<std::uint8_t> stale; ///< its place and record are to be made again
      std::vector<std::uint8_t> records;
      std::vector<std::uint8_t> chosen; ///< the records this frame draws, one behind the other
      std::weak_ptr<MeshBatch> batch;   ///< the one that the records were made for
      std::uint32_t stride = 0U;
      std::int32_t chosenCount = 0;
      std::atomic<bool> anyStale = false; ///< entities are updated on several threads
    };

    /**
     * Takes in an instance that stands in the world, when its model is a tree's. Previews and clutter stay out.
     */
    void Add(MeshInstance& instance);
    void Remove(MeshInstance& instance) noexcept;
    /**
     * The instance moved or looks different.
     */
    static void Changed(MeshInstance& instance) noexcept;

    /**
     * Chooses the trees of the next draws for `camera`. `fadePlane` and `pixelsPerUnit` are those of
     * MeshRenderer::Batch.
     */
    void Choose(const GeomCamera3& camera, const Vector4f& fadePlane, float pixelsPerUnit);

    /**
     * Hands over each model with trees chosen for `camera`: its last level of detail, and the batch with its records.
     */
    void ForEachChosen(
      const GeomCamera3& camera,
      const std::function<void(MeshLOD& lod, HardwareMeshBatch& batch, const Kind& kind)>& visit
    );

  private:
    bool Refresh(Kind& kind, MeshLOD& lod);

    std::unordered_map<const Mesh*, std::unique_ptr<Kind>> mKinds;
    const GeomCamera3* mCamera = nullptr; // the choice below is for it
  };
} // namespace moho
