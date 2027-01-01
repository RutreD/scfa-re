// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/FarTrees.h"

#include <algorithm>
#include <cstring>

#include "moho/console/CConCommand.h"
#include "moho/mesh/MeshAutoLod.h"
#include "moho/mesh/MeshPrivate.h"
#include "moho/render/RenderFeatures.h"
#include "scfa/gal/RenderProfiler.h"

namespace moho
{
  extern bool ren_MeshStatic;

  bool ren_FarTrees = true;
  float ren_FarTreesPixels = 1.0f;
  namespace
  {
    TConVar<bool> gTConVar_ren_FarTrees(
      "ren_FarTrees",
      "Draw trees for as long as they can be seen; the last ones go one after another (1, the default), or drop them "
      "all at the distance of their blueprint, where whole forests vanish at one step of the zoom (0).",
      &ren_FarTrees
    );
    TConVar<float> gTConVar_ren_FarTreesPixels(
      "ren_FarTreesPixels",
      "With ren_FarTrees: how many pixels across the narrowest tree is that is still drawn (default 1).",
      &ren_FarTreesPixels
    );

    /**
     * The row in Options > Video. Each frame reads the switch.
     */
    const bool gRegisteredFeature = [] {
      render::Feature feature;
      feature.key = "far_trees";
      feature.after = "ground_relief";
      feature.title = "Far trees";
      feature.tip = "Forests stay in view when you zoom out, and the last trees go one after another. Off: all trees "
                    "vanish at once at one step of the zoom, as in the original game. Takes effect at once.";
      feature.console = "ren_FarTrees";
      feature.numericKeys = true;
      feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
      feature.defaultLevel = 0;
      for (render::ApiSupport& api : feature.apis) {
        api.supported = true;
      }
      render::RegisterFeature(feature);
      return true;
    }();
  } // namespace

  FarTrees& FarTrees::Get()
  {
    // Never destroyed: an instance can go after the static objects did.
    static FarTrees* const trees = new FarTrees();
    return *trees;
  }

  void FarTrees::Add(
    MeshInstance& instance
  )
  {
    const Mesh* const mesh = instance.mesh.get();
    if (mesh == nullptr || !mesh->isTree || instance.isStaticPose != 0U || instance.farTrees != nullptr) {
      return;
    }
    std::unique_ptr<Kind>& kind = mKinds[mesh];
    if (!kind) {
      kind = std::make_unique<Kind>();
      kind->mesh = mesh;
    }
    instance.farTrees = kind.get();
    instance.farTree = static_cast<std::uint32_t>(kind->instances.size());
    kind->instances.push_back(&instance);
    kind->places.emplace_back();
    kind->stale.push_back(1U);
    kind->anyStale = true;
  }

  void FarTrees::Remove(
    MeshInstance& instance
  ) noexcept
  {
    Kind* const kind = instance.farTrees;
    if (kind == nullptr) {
      return;
    }
    // The last one takes its row.
    const std::size_t row = instance.farTree;
    const std::size_t last = kind->instances.size() - 1U;
    if (row != last) {
      kind->instances[row] = kind->instances[last];
      kind->instances[row]->farTree = static_cast<std::uint32_t>(row);
      kind->stale[row] = 1U;
      kind->anyStale = true;
    }
    kind->instances.pop_back();
    kind->places.pop_back();
    kind->stale.pop_back();
    instance.farTrees = nullptr;
    if (kind->instances.empty()) {
      mKinds.erase(kind->mesh);
    }
  }

  void FarTrees::Changed(
    MeshInstance& instance
  ) noexcept
  {
    if (Kind* const kind = instance.farTrees; kind != nullptr) {
      kind->stale[instance.farTree] = 1U;
      kind->anyStale = true;
    }
  }

  /**
   * Makes the stale records again. False when the model has nothing to draw with.
   */
  bool FarTrees::Refresh(
    Kind& kind,
    MeshLOD& lod
  )
  {
    std::shared_ptr<MeshBatch> batch;
    lod.GetStaticBatch(batch);
    if (!batch) {
      return false;
    }
    // A record has the form that its batch and the graphics device ask for.
    const std::uint32_t stride = HardwareMeshBatch::RecordStride();
    if (kind.batch.lock() != batch || kind.stride != stride) {
      kind.batch = batch;
      kind.stride = stride;
      std::ranges::fill(kind.stale, std::uint8_t{1U});
      kind.anyStale = true;
    }
    if (!kind.anyStale) {
      return true;
    }
    kind.records.resize(kind.instances.size() * stride);
    const float size = kind.mesh->GetResource(0) ? kind.mesh->GetResource(0)->mSize : 0.0f;
    for (std::size_t row = 0U; row < kind.instances.size(); ++row) {
      if (kind.stale[row] == 0U) {
        continue;
      }
      kind.stale[row] = 0U;
      const MeshInstance& instance = *kind.instances[row];
      const moho::math::Vector3f& position = instance.startTransform.pos_; // the newer of its two places
      const float scale = std::max({instance.scale.x, instance.scale.y, instance.scale.z});
      kind.places[row] = {
        position.x, position.y, position.z, scale * size * 0.5f, fartrees::Turn(position.x, position.z)
      };
      kind.around.Take(kind.places[row]);
      static_cast<const HardwareMeshBatch&>(*batch).FormatRecord(instance, kind.records.data() + row * stride);
    }
    kind.anyStale = false;
    return true;
  }

  void FarTrees::Choose(
    const GeomCamera3& camera,
    const Vector4f& fadePlane,
    const float pixelsPerUnit
  )
  {
    mCamera = nullptr;
    if (!ren_FarTrees || !ren_MeshStatic || !(pixelsPerUnit > 0.0f)) {
      return;
    }
    const scfa::gal::CpuProfileScope profile("MeshFarTrees");
    mCamera = &camera;
    std::int64_t total = 0;
    for (auto& [mesh, held] : mKinds) {
      Kind& kind = *held;
      kind.chosenCount = 0;
      const float cutoff = mesh->GetMaxCutoff();
      if (cutoff <= 0.0f || mesh->lods.empty() || mesh->lods.back() == nullptr || !Refresh(kind, *mesh->lods.back())) {
        continue; // without a limit MeshRenderer::Batch draws them at every distance
      }
      if (!(kind.around.Farthest(fadePlane.x, fadePlane.y, fadePlane.z, fadePlane.w) > cutoff)) {
        continue; // near zoom: none of them is past it
      }
      kind.chosen.resize(kind.records.size());
      std::uint8_t* out = kind.chosen.data();
      for (std::size_t row = 0U; row < kind.places.size(); ++row) {
        const fartrees::Place& place = kind.places[row];
        const float distance = place.x * fadePlane.x + place.y * fadePlane.y + place.z * fadePlane.z + fadePlane.w;
        if (
          !(distance > cutoff) ||
          !fartrees::WideEnough(
            autolod::PixelsAcross(place.radius, distance, pixelsPerUnit), place.turn, ren_FarTreesPixels
          )
        ) {
          continue;
        }
        // Twice the radius: a tree stands on its place, which is not its middle.
        const moho::math::Sphere3f sphere{{place.x, place.y, place.z}, place.radius * 2.0f};
        if (kind.instances[row]->isHidden != 0U || !camera.solid2.Intersects(sphere)) {
          continue;
        }
        std::memcpy(out, kind.records.data() + row * kind.stride, kind.stride);
        out += kind.stride;
        ++kind.chosenCount;
      }
      total += kind.chosenCount;
    }
    SCFA_PROFILE_COUNT("mesh.fartrees", total);
  }

  void FarTrees::ForEachChosen(
    const GeomCamera3& camera,
    const std::function<void(MeshLOD& lod, HardwareMeshBatch& batch, const Kind& kind)>& visit
  )
  {
    if (mCamera != &camera) {
      return;
    }
    for (auto& [mesh, kind] : mKinds) {
      if (kind->chosenCount == 0) {
        continue;
      }
      if (const std::shared_ptr<MeshBatch> batch = kind->batch.lock(); batch && !mesh->lods.empty()) {
        visit(*mesh->lods.back(), static_cast<HardwareMeshBatch&>(*batch), *kind);
      }
    }
  }
} // namespace moho
