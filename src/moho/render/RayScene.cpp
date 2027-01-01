// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RayScene.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RaySceneRefit.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/effects/RayTracedShadows.h"
#include "moho/render/AmbientOcclusion.h"
#include "moho/render/AmbientOcclusionRenderer.h"
#include "moho/render/BounceLight.h"
#include "moho/render/RayKernels.h"
#include "moho/console/CConCommand.h"
#include "moho/mesh/Mesh.h"
#include "moho/mesh/MeshBatch.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/SScmFile.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/TerrainTessellation.h"

namespace moho
{
  /**
   * Added in our engine implementation: the ray-traced scene the water reflections, ray AO and bounce light trace.
   */
  int ren_RayWaterReflections = 0;
  float ren_RayWaterReach = 400.0f;
  /**
   * Alpha-tested meshes (trees) in the scene too, tested against their texture where a ray meets them.
   */
  int ren_RayAlphaMeshes = 1;
  /**
   * The traced ground takes one height sample every this many cells; 0 picks it from the map size.
   */
  int ren_RayTerrainStep = 0;
  /**
   * The most triangles of meshes seen for the first time that go into the scene in one frame (see PiecesFor).
   */
  int ren_RayBuildBudget = 24000;
  /**
   * A frame without a shadow map builds the scene from the view's own mesh batch instead of gathering the view a
   * second time for it.
   */
  int ren_RayViewBatch = 1;
  /**
   * Ambient and bounce light leave out the rays that stay above everything in the scene (RayRoofs.h).
   */
  int ren_RayRoofs = 1;
  int ren_RayRoofsCloser = 1;
  int ren_RayRoofsAhead = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_RayWaterReflections(
      "ren_RayWaterReflections",
      "Direct3D 12 and Vulkan with ray tracing: the water reflects the ground, hills and units around it, by a ray "
      "traced from each water pixel into the scene, where what it meets is on the screen (the sky stays elsewhere). "
      "1 on, 0 off (default).",
      &ren_RayWaterReflections
    );
    TConVar<float> gTConVar_ren_RayWaterReach(
      "ren_RayWaterReach",
      "ren_RayWaterReflections: the longest reflected ray, world units (400 the default).",
      &ren_RayWaterReach
    );
    TConVar<int> gTConVar_ren_RayAlphaMeshes(
      "ren_RayAlphaMeshes",
      "Ray-traced scene: trees and other meshes cut out by their texture's alpha are in it too (rays test the texture "
      "where they meet them). 1 on, 0 off.",
      &ren_RayAlphaMeshes
    );
    TConVar<int> gTConVar_ren_RayBuildBudget(
      "ren_RayBuildBudget",
      "Ray-traced scene: the most triangles of meshes seen for the first time that are built into it in one frame "
      "(default 24000, about 2 ms; a single larger mesh is still built whole). The meshes left over are built in the "
      "next frames. 0 builds everything at once.",
      &ren_RayBuildBudget
    );
    TConVar<int> gTConVar_ren_RayViewBatch(
      "ren_RayViewBatch",
      "Ray-traced scene in a frame without a shadow map (shadows off, or zoomed out past them): 1 (default) builds it "
      "from the meshes the view gathers for its own drawing, 0 gathers the view a second time for it.",
      &ren_RayViewBatch
    );
    TConVar<int> gTConVar_ren_RayRoofsCloser(
      "ren_RayRoofsCloser",
      "ren_RayRoofs: 1 (default) a ray that the map of heights doesn't rule out is looked at again in cells half as "
      "wide, down to half a unit for units and buildings, before it is traced; 0 one look, as before. The picture is "
      "the same.",
      &ren_RayRoofsCloser
    );
    TConVar<int> gTConVar_ren_RayRoofsAhead(
      "ren_RayRoofsAhead",
      "ren_RayRoofs: 1 (default) a worker thread lays the frame's meshes out in the map of heights while the main "
      "thread draws the shadow map, 0 the main thread does it before. The map is the same.",
      &ren_RayRoofsAhead
    );
    TConVar<int> gTConVar_ren_RayRoofs(
      "ren_RayRoofs",
      "ren_RayAo and ren_RayBounce: 1 (default) rays that stay above everything the ray-traced scene holds along their "
      "way, by a map of its heights, aren't traced, as they would meet nothing; 0 every ray is traced, as before. The "
      "picture is the same.",
      &ren_RayRoofs
    );
    TConVar<int> gTConVar_ren_RayRefit(
      "ren_RayRefit",
      "Ray-traced scene: for how many frames in a row (15 the default) the last scene is fitted to pieces that moved a "
      "little, before it is built anew; it is at once when a piece comes, goes or jumps. 0 builds it in every frame in "
      "which something moved, as before. The picture is the same.",
      &scfa::gal::gRayRefits
    );
    TConVar<int> gTConVar_ren_RayTerrainStep(
      "ren_RayTerrainStep",
      "Ray-traced scene: the traced ground takes one height sample every this many cells; 0 picks it from the map "
      "size (1 up to 1024 cells across, then ceil(cells / 1024)).",
      &ren_RayTerrainStep
    );

    constexpr int kTerrainTileCells = 64;
    constexpr int kTerrainFullDetailCells = 1024;

    /**
     * Tiles rehashed per frame after the heights change: 64 covers a 10 km map's whole field in one frame
     * (65 x 65 samples a tile), and keeps an 81 km map's (257 x 257 a tile) to about 8 MB a frame.
     */
    constexpr std::size_t kTerrainTilesPerFrame = 64U;

    /**
     * Hash of `count` height samples, eight bytes at a time.
     */
    [[nodiscard]] std::uint64_t HashHeights(
      const std::uint16_t* const samples,
      const std::size_t count,
      std::uint64_t hash
    )
    {
      constexpr std::uint64_t kMultiplier = 0x9E3779B97F4A7C15ULL;
      std::size_t i = 0U;
      for (; i + 4U <= count; i += 4U) {
        std::uint64_t word = 0U;
        std::memcpy(&word, samples + i, sizeof(word));
        hash = (hash ^ word) * kMultiplier;
        hash ^= hash >> 29U;
      }
      for (; i < count; ++i) {
        hash = (hash ^ samples[i]) * kMultiplier;
      }
      return hash;
    }

    void Publish(
      const float (&vectors)[scfa::gal::effects::kRayShadowVectors][4]
    )
    {
      scfa::gal::effects::RayShadowConstants& constants = scfa::gal::effects::gRayShadows;
      if (std::memcmp(constants.vectors, vectors, sizeof(constants.vectors)) != 0) {
        std::memcpy(constants.vectors, vectors, sizeof(constants.vectors));
        ++constants.version;
      }
    }
  } // namespace

  RayScene& RayScene::Instance()
  {
    static RayScene scene;
    return scene;
  }

  bool RayScene::Active() const
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (
      !scfa::gal::effects::RayTracingWanted() || device == nullptr ||
      (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureRayQuery) == 0U
    ) {
      return false;
    }
    const bool rayAo = ren_RayAo > 0 && ren_Ao != 0 && REN_GetAmbientOcclusionLevel() > 0;
    return ren_RayWaterReflections > 0 || ren_RayBounce > 0 || rayAo;
  }

  void RayScene::PublishOff()
  {
    const float off[scfa::gal::effects::kRayShadowVectors][4]{};
    Publish(off);
  }

  void RayScene::SweepMeshes()
  {
    for (auto entry = mMeshes.begin(); entry != mMeshes.end();) {
      if (!entry->second.resource.expired()) {
        ++entry;
        continue;
      }
      for (const scfa::gal::RayGeometryId piece : entry->second.pieces) {
        mDevice->DestroyRayGeometry(piece);
      }
      entry = mMeshes.erase(entry);
    }
  }

  RayScene::MeshPieces* RayScene::PiecesFor(
    const std::shared_ptr<RScmResource>& resource,
    const bool skinned,
    const bool alpha
  )
  {
    if (!resource || !resource->mFile) {
      return nullptr;
    }
    const auto key =
      std::make_pair(static_cast<const RScmResource*>(resource.get()), (skinned ? 1 : 0) | (alpha ? 2 : 0));
    auto found = mMeshes.find(key);
    if (found != mMeshes.end()) {
      if (!found->second.resource.expired()) {
        return &found->second;
      }
      // The address now belongs to another resource.
      for (const scfa::gal::RayGeometryId piece : found->second.pieces) {
        mDevice->DestroyRayGeometry(piece);
      }
      mMeshes.erase(found);
    }

    const SScmFile& file = *resource->mFile;
    // First sight of a mesh builds one structure per skin bone in the middle of the frame: a hitch when many new
    // meshes appear at once (the scene switched on, a battle of many unit types coming into view). Past the frame's
    // budget the mesh waits for a later frame (its caller keeps the mesh in the shadow map meanwhile, as for a mesh
    // the device could not build); the first mesh of a frame is built whole whatever its size.
    const std::uint32_t resourceTriangles = file.mIndexCount / 3U;
    if (
      ren_RayBuildBudget > 0 && mBuiltTriangles > 0U &&
      mBuiltTriangles + resourceTriangles > static_cast<std::uint32_t>(ren_RayBuildBudget)
    ) {
      return nullptr;
    }
    const auto buildStart = std::chrono::steady_clock::now();
    MeshPieces mesh;
    mesh.resource = resource;
    mesh.skinned = skinned;
    const SScmVertex* const vertices = scm_file::GetVertices(file);
    const std::uint16_t* const indices = scm_file::GetIndices(file);
    const std::uint32_t vertexCount = file.mVertexCount;
    const std::uint32_t triangleCount = file.mIndexCount / 3U;
    const std::uint32_t boneCount = skinned ? std::max<std::uint32_t>(file.mSkinBoneCount, 1U) : 1U;
    mesh.pieces.assign(boneCount, 0U);
    mesh.bounds.assign(boneCount, RayPieceBounds{});

    std::vector<std::vector<std::uint32_t>> triangles(boneCount);
    for (std::uint32_t triangle = 0U; triangle < triangleCount; ++triangle) {
      const std::uint16_t* const corner = indices + (static_cast<std::size_t>(triangle) * 3U);
      if (corner[0] >= vertexCount || corner[1] >= vertexCount || corner[2] >= vertexCount) {
        continue;
      }
      const std::uint32_t bone = skinned ? vertices[corner[0]].mBoneIndex : 0U;
      if (bone < boneCount) {
        triangles[bone].push_back(triangle);
      }
    }

    std::vector<float> positions;
    std::vector<float> uvs;
    std::vector<std::uint32_t> pieceIndices;
    std::vector<std::uint32_t> remap(vertexCount, ~0U);
    for (std::uint32_t bone = 0U; bone < boneCount; ++bone) {
      if (triangles[bone].empty()) {
        continue;
      }
      positions.clear();
      uvs.clear();
      pieceIndices.clear();
      std::fill(remap.begin(), remap.end(), ~0U);
      for (const std::uint32_t triangle : triangles[bone]) {
        for (int k = 0; k < 3; ++k) {
          const std::uint16_t vertex = indices[(static_cast<std::size_t>(triangle) * 3U) + static_cast<std::size_t>(k)];
          if (remap[vertex] == ~0U) {
            remap[vertex] = static_cast<std::uint32_t>(positions.size() / 3U);
            positions.push_back(vertices[vertex].mLocalPositionX);
            positions.push_back(vertices[vertex].mLocalPositionY);
            positions.push_back(vertices[vertex].mLocalPositionZ);
            uvs.push_back(vertices[vertex].mTexCoord0[0]);
            uvs.push_back(vertices[vertex].mTexCoord0[1]);
          }
          pieceIndices.push_back(remap[vertex]);
        }
      }
      RayPieceBounds& bounds = mesh.bounds[bone];
      for (std::size_t axis = 0U; axis < 3U; ++axis) {
        bounds.low[axis] = bounds.high[axis] = positions[axis];
        for (std::size_t at = axis; at < positions.size(); at += 3U) {
          bounds.low[axis] = std::min(bounds.low[axis], positions[at]);
          bounds.high[axis] = std::max(bounds.high[axis], positions[at]);
        }
      }
      scfa::gal::RayGeometryDesc desc;
      desc.name = "mesh bone";
      desc.positions = positions.data();
      desc.positionStride = 12U;
      desc.vertexCount = static_cast<std::uint32_t>(positions.size() / 3U);
      desc.indices = pieceIndices.data();
      desc.indexCount = static_cast<std::uint32_t>(pieceIndices.size());
      if (alpha) {
        desc.uvs = uvs.data(); // mesh.fx's texcoord0 (HardwareMeshBatch packs mTexCoord0 there)
        desc.uvStride = 8U;
      }
      mesh.pieces[bone] = mDevice->CreateRayGeometry(desc);
      mesh.incomplete = mesh.incomplete || mesh.pieces[bone] == 0U;
      ++mBuiltPieces;
      mBuiltTriangles += static_cast<std::uint32_t>(pieceIndices.size() / 3U);
    }
    mBuildMilliseconds +=
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - buildStart).count();
    return &mMeshes.emplace(key, std::move(mesh)).first->second;
  }

  void RayScene::AddMeshes(
    MeshRenderer& meshRenderer,
    const MeshBatchBucketTree& meshes
  )
  {
    (void)meshRenderer;
    for (const MeshBatchBucket& bucket : meshes) {
      if (bucket.second.empty() || bucket.first.mFarWreck) {
        continue;
      }
      MeshLOD* const lod = bucket.first.mLod;
      if (lod == nullptr) {
        continue;
      }
      const bool alpha = ren_RayAlphaMeshes > 0 && MeshMaterialAlphaTraced(lod->mat);
      if (!alpha && !MeshMaterialTraced(lod->mat)) {
        continue;
      }
      // An alpha-tested material: its albedo decides where rays pass (mesh.fx's DepthClip test).
      std::uint32_t texture = 0U;
      if (alpha) {
        ID3DTextureSheet::TextureHandle albedo{};
        if (lod->mat.mAlbedoSheet != nullptr) {
          lod->mat.mAlbedoSheet->GetTexture(albedo);
        }
        if (!albedo) {
          continue;
        }
        const auto known = std::find(mAlphaTextures.begin(), mAlphaTextures.end(), albedo);
        if (known == mAlphaTextures.end()) {
          if (mAlphaTextures.size() >= scfa::gal::kRayTextureSlots) {
            continue; // the device's table is full: this one isn't traced
          }
          mAlphaTextures.push_back(albedo);
          texture = static_cast<std::uint32_t>(mAlphaTextures.size());
        } else {
          texture = static_cast<std::uint32_t>(known - mAlphaTextures.begin()) + 1U;
        }
      }
      std::shared_ptr<MeshBatch> batch;
      if (bucket.first.mIsStaticPose != 0) {
        lod->GetSkinnedBatch(batch);
      } else {
        lod->GetStaticBatch(batch);
      }
      if (!batch) {
        continue;
      }
      MeshPieces* const pieces = PiecesFor(batch->mCurrentResource, batch->mUseBoneRemap != 0, alpha);
      if (pieces == nullptr) {
        continue;
      }
      for (MeshInstance* const instance : bucket.second) {
        if (instance == nullptr || (mSkipCameraBound && instance->visibilityCamera != nullptr)) {
          continue;
        }
        if (!MeshInstanceRayTransforms(*batch, *instance, mTransforms)) {
          continue;
        }
        const std::size_t count = std::min(mTransforms.size(), pieces->pieces.size());
        for (std::size_t bone = 0U; bone < count; ++bone) {
          const scfa::gal::RayGeometryId piece = pieces->pieces[bone];
          const std::array<float, 12>& m = mTransforms[bone];
          // A hidden bone has scale 0 (FillInstanceBonePalettes), so its whole basis is zero; a turned bone's
          // diagonal can be zero, but a row of a rotation never is.
          if (piece == 0U || (m[0] == 0.0f && m[1] == 0.0f && m[2] == 0.0f)) {
            continue;
          }
          scfa::gal::RayInstance ray;
          std::memcpy(ray.transform, m.data(), sizeof(ray.transform));
          ray.geometry = piece;
          ray.mask = scfa::gal::kRayMaskMesh;
          ray.texture = texture;
          mInstances.push_back(ray);
          if (mRoofsWanted) {
            mRoofBounds.push_back(pieces->bounds[bone]);
          }
        }
      }
    }
  }

  void RayScene::AddTerrain(
    const CHeightField& field
  )
  {
    if (field.data == nullptr || field.width < 2 || field.height < 2) {
      return;
    }
    const int cellsX = field.width - 1;
    const int cellsZ = field.height - 1;
    const int step = (ren_RayTerrainStep > 0)
      ? std::min(ren_RayTerrainStep, 16)
      : std::max(1, (std::max(cellsX, cellsZ) + kTerrainFullDetailCells - 1) / kTerrainFullDetailCells);
    const int tileSpan = kTerrainTileCells * step;
    const int tilesX = (cellsX + tileSpan - 1) / tileSpan;
    const int tilesZ = (cellsZ + tileSpan - 1) / tileSpan;
    if (&field != mTerrainField || step != mTerrainStep || tilesX != mTerrainTilesX || tilesZ != mTerrainTilesZ) {
      for (const TerrainTile& tile : mTerrainTiles) {
        mDevice->DestroyRayGeometry(tile.geometry);
      }
      mTerrainTiles.assign(static_cast<std::size_t>(tilesX) * static_cast<std::size_t>(tilesZ), TerrainTile{});
      mTerrainField = &field;
      mTerrainStep = step;
      mTerrainTilesX = tilesX;
      mTerrainTilesZ = tilesZ;
      mTerrainRevision = ~0ULL;
      mRoofs.StartGround((cellsX + step - 1) / step, (cellsZ + step - 1) / step, static_cast<float>(step));
    }
    mRoofs.TraceGround(true);
    const std::uint64_t revision = HeightFieldRevision(&field);
    if (revision != mTerrainRevision) {
      // Rehash every tile, starting where the last pass stopped, a few a frame.
      mTerrainRevision = revision;
      mTerrainScanLeft = mTerrainTiles.size();
    }
    if (mTerrainScanLeft != 0U) {
      std::vector<float> positions;
      std::vector<std::uint32_t> indices;
      std::vector<std::uint16_t> corners;
      int rebuilt = 0;
      for (std::size_t scanned = 0U; scanned < kTerrainTilesPerFrame && mTerrainScanLeft != 0U; ++scanned) {
        --mTerrainScanLeft;
        const std::size_t index = mTerrainScan % mTerrainTiles.size();
        mTerrainScan = index + 1U;
        const int tx = static_cast<int>(index % static_cast<std::size_t>(tilesX));
        const int tz = static_cast<int>(index / static_cast<std::size_t>(tilesX));
        {
          const int x0 = tx * tileSpan;
          const int z0 = tz * tileSpan;
          const int x1 = std::min(x0 + tileSpan, cellsX);
          const int z1 = std::min(z0 + tileSpan, cellsZ);
          std::uint64_t hash = 1469598103934665603ULL;
          for (int z = z0; z <= z1; ++z) {
            hash = HashHeights(
              field.data + (static_cast<std::size_t>(z) * static_cast<std::size_t>(field.width)) + x0,
              static_cast<std::size_t>(x1 - x0 + 1),
              hash
            );
          }
          TerrainTile& tile = mTerrainTiles[index];
          if (tile.geometry != 0U && tile.hash == hash) {
            continue;
          }
          // Samples every `step` cells, plus the tile's far edge so neighbouring tiles meet.
          std::vector<int> xs;
          std::vector<int> zs;
          for (int x = x0; x < x1; x += step) {
            xs.push_back(x);
          }
          xs.push_back(x1);
          for (int z = z0; z < z1; z += step) {
            zs.push_back(z);
          }
          zs.push_back(z1);
          positions.clear();
          indices.clear();
          corners.clear();
          for (const int z : zs) {
            for (const int x : xs) {
              const std::uint16_t raw =
                field.data
                  [static_cast<std::size_t>(z) * static_cast<std::size_t>(field.width) + static_cast<std::size_t>(x)];
              corners.push_back(raw);
              positions.push_back(static_cast<float>(x));
              positions.push_back(static_cast<float>(raw) * (1.0f / 128.0f));
              positions.push_back(static_cast<float>(z));
            }
          }
          const auto columns = static_cast<std::uint32_t>(xs.size());
          for (std::uint32_t row = 0U; row + 1U < zs.size(); ++row) {
            for (std::uint32_t column = 0U; column + 1U < columns; ++column) {
              const std::uint32_t a = row * columns + column;
              const std::uint32_t b = a + 1U;
              const std::uint32_t c = a + columns;
              const std::uint32_t d = c + 1U;
              indices.insert(indices.end(), {a, c, b, b, c, d});
            }
          }
          mRoofs.SetGround(
            x0 / step, z0 / step, static_cast<int>(xs.size()) - 1, static_cast<int>(zs.size()) - 1, corners.data()
          );
          if (tile.geometry != 0U) {
            mDevice->DestroyRayGeometry(tile.geometry);
          }
          scfa::gal::RayGeometryDesc desc;
          desc.name = "terrain tile";
          desc.positions = positions.data();
          desc.vertexCount = static_cast<std::uint32_t>(positions.size() / 3U);
          desc.indices = indices.data();
          desc.indexCount = static_cast<std::uint32_t>(indices.size());
          tile.geometry = mDevice->CreateRayGeometry(desc);
          // A tile that got no geometry is tried again on the next pass.
          tile.hash = (tile.geometry != 0U) ? hash : 0U;
          ++rebuilt;
        }
      }
      if (rebuilt != 0) {
        scfa::Logf(
          "Ray-traced scene: %d terrain tiles built (%dx%d heights, every %d)", rebuilt, field.width, field.height, step
        );
      }
    }
    mTerrainComplete = std::all_of(mTerrainTiles.begin(), mTerrainTiles.end(), [](const TerrainTile& tile) {
      return tile.geometry != 0U;
    });
    if (!mTerrainComplete && mTerrainScanLeft == 0U) {
      mTerrainScanLeft = mTerrainTiles.size(); // retry the missing ones (built tiles hash the same and are kept)
    }
    for (const TerrainTile& tile : mTerrainTiles) {
      if (tile.geometry == 0U) {
        continue;
      }
      scfa::gal::RayInstance ray;
      ray.transform[0][0] = 1.0f;
      ray.transform[1][1] = 1.0f;
      ray.transform[2][2] = 1.0f;
      ray.geometry = tile.geometry;
      ray.mask = scfa::gal::kRayMaskTerrain;
      mInstances.push_back(ray);
    }
  }

  std::uint32_t RayScene::RoofCuts() noexcept
  {
    return ren_RayRoofsCloser > 0 ? kRayCutRoofs | kRayCutCloser : kRayCutRoofs;
  }

  scfa::gal::GpuBuffer* RayScene::RoofBuffer()
  {
    if (mRoofsPending) {
      FinishRoofs();
    }
    return mRoofsReady ? mRoofBuffer.get() : nullptr;
  }

  void RayScene::LayOutRoofs(
    void* const scene
  )
  {
    auto& self = *static_cast<RayScene*>(scene);
    const scfa::gal::RayInstance* const instances = self.mInstances.data() + self.mRoofFirst;
    for (std::size_t index = 0U; index < self.mRoofBounds.size(); ++index) {
      self.mRoofs.AddMesh(instances[index].transform, self.mRoofBounds[index]);
    }
    self.mRoofs.FinishMeshes(self.mRoofNarrowest);
    self.mRoofsChanged = self.mRoofs.Meshes() != self.mUploadedMeshes;
    if (self.mRoofsChanged) {
      self.mUploadedMeshes = self.mRoofs.Meshes();
    }
  }

  void RayScene::StartRoofs()
  {
    mRoofNarrowest = ren_RayRoofsCloser > 0 ? 0.5f : 1.0f;
    mRoofsPending = true;
    CUserWorkerPool::Get().Start(mRoofWork, &RayScene::LayOutRoofs, this);
    if (ren_RayRoofsAhead <= 0) {
      FinishRoofs();
    }
  }

  void RayScene::FinishRoofs()
  {
    mRoofsPending = false;
    try {
      CUserWorkerPool::Get().Finish(mRoofWork);
      mRoofsReady = UploadRoofs();
    } catch (...) {
      mUploadedMeshes.clear(); // the buffer may not hold them
      throw;
    }
  }

  void RayScene::DropRoofs() noexcept
  {
    if (!mRoofsPending) {
      return;
    }
    mRoofsPending = false;
    try {
      CUserWorkerPool::Get().Finish(mRoofWork);
    } catch (...) {}
    mUploadedMeshes.clear(); // it says what was laid out, which never reached the buffer
  }

  bool RayScene::UploadRoofs()
  {
    const std::uint32_t elements = mRoofs.Capacity();
    const bool fresh = mRoofBuffer == nullptr || elements != mRoofElements;
    if (fresh) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "RayRoofs";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = elements;
      mRoofBuffer = mDevice->CreateGpuBuffer(desc);
      mRoofElements = elements;
      if (mRoofBuffer == nullptr) {
        return false; // every ray is traced
      }
    }
    for (const RayRoofs::Run& run : mRoofs.TakeGround(fresh)) {
      if (run.count != 0U) {
        mDevice->UpdateGpuBuffer(*mRoofBuffer, run.first, run.count, run.data);
      }
    }
    const std::vector<std::uint16_t>& meshes = mRoofs.Meshes();
    if (mRoofsChanged || (fresh && !meshes.empty())) {
      mDevice->UpdateGpuBuffer(*mRoofBuffer, 0U, static_cast<std::uint32_t>(meshes.size() / 2U), meshes.data());
    }
    return true;
  }

  void RayScene::WaitForViewBatch()
  {
    mWaitsForViewBatch = true;
  }

  void RayScene::SubmitFromViewBatch(
    MeshRenderer& meshRenderer,
    const MeshBatchBucketTree& meshes
  )
  {
    if (!mWaitsForViewBatch) {
      return;
    }
    // The height field as it is now: the wait may be older than the map.
    mSkipCameraBound = true;
    (void)Submit(meshRenderer, meshes, RaySceneHeightField());
    mSkipCameraBound = false;
  }

  bool RayScene::Submit(
    MeshRenderer& meshRenderer,
    const MeshBatchBucketTree& meshes,
    const CHeightField* const heightField
  )
  {
    mWaitsForViewBatch = false;
    DropRoofs(); // a frame that read nothing of its scene
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const std::uint64_t epoch = scfa::gal::gRaySceneEpoch.load();
    if (device != mDevice || epoch != mEpoch) {
      // A new device, or the device remade its ray objects: the old pieces went with them.
      mMeshes.clear();
      mTerrainTiles.clear();
      mTerrainField = nullptr;
      mTerrainRevision = ~0ULL;
      mTerrainScan = 0U;
      mTerrainScanLeft = 0U;
      mRoofBuffer.reset();
      mRoofElements = 0U;
      mDevice = device;
      mEpoch = epoch;
    }
    if (++mSweepFrames >= 600U) {
      mSweepFrames = 0U;
      SweepMeshes();
    }
    const scfa::gal::RenderProfileScope profile("RayScene");
    mBuiltPieces = 0U;
    mBuiltTriangles = 0U;
    mBuildMilliseconds = 0.0;
    mInstances.clear();
    mAlphaTextures.clear();
    mTerrainComplete = false;
    mRoofsReady = false;
    mRoofsWanted = ren_RayRoofs > 0 && (ren_RayAo > 0 || ren_RayBounce > 0);
    mRoofs.TraceGround(false);
    mRoofs.ClearMeshes();
    mRoofBounds.clear();
    if (heightField != nullptr) {
      AddTerrain(*heightField);
    }
    mRoofFirst = mInstances.size();
    AddMeshes(meshRenderer, meshes);
    if (!device->SetRayInstances(
          mInstances.data(),
          static_cast<std::uint32_t>(mInstances.size()),
          mAlphaTextures.data(),
          static_cast<std::uint32_t>(mAlphaTextures.size())
        )) {
      PublishOff();
      return false;
    }
    if (mRoofsWanted) {
      StartRoofs();
    }
    if (mBuildMilliseconds > 2.0 && mBuildLogs < 24U) {
      ++mBuildLogs;
      scfa::Logf(
        "Ray-traced scene: first sight of meshes built %u pieces (%u triangles) in %.2f ms on the render thread",
        mBuiltPieces,
        mBuiltTriangles,
        mBuildMilliseconds
      );
    }
    if (mLoggedFrames < 3U) {
      ++mLoggedFrames;
      scfa::Logf(
        "Ray-traced scene: %u instances (%zu meshes known)", static_cast<unsigned>(mInstances.size()), mMeshes.size()
      );
    }

    float vectors[scfa::gal::effects::kRayShadowVectors][4]{};
    vectors[4][0] = 1.0f; // this frame's scene
    // How far under the traced ground a drawn ground point can lie: half a unit per skipped sample of the
    // traced field, and terrain tessellation's deepest sinking (terrain_tess.fx's TerrainTessDepthScale).
    vectors[7][1] = 0.5f * static_cast<float>(std::max(mTerrainStep, 1) - 1) + (ren_TerrainTessellation ? 0.3f : 0.0f);
    // ren_RayWaterReflections: the water traces its reflections into this scene.
    vectors[8][0] = (ren_RayWaterReflections > 0) ? 1.0f : 0.0f;
    vectors[8][1] = std::max(ren_RayWaterReach, 1.0f);
    Publish(vectors);
    return true;
  }
} // namespace moho
