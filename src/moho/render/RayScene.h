// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation: what the renderer hands the device's ray-traced scene
// (scfa/gal/RayTracing.h) each frame, for the water's traced reflections, ray-traced ambient occlusion and bounce
// light, and the constants they read (scfa/gal/effects/RayTracedShadows.h). Sun shadows always come from the shadow
// map.
//  - Meshes: the shadow pass's whole-view batch (every mesh the light reaches over the view), the
//    materials whose depth pass is plain "Depth", and alpha-tested ones (trees, "DepthClip") with their albedo
//    (ren_RayAlphaMeshes). A skinned mesh is one piece per bone, placed by that bone's palette transform, which is
//    exactly how mesh.fx places it (one bone per vertex).
//  - Terrain: the height field in tiles of 64 x 64 cells, one sample every ceil(cells / 1024) cells (every
//    second on 20 km maps, every fourth on 81 km ones). After the heights change (flattening under buildings,
//    the editor's brushes) the tiles are rehashed, at most kTerrainTilesPerFrame a frame, and the changed ones
//    rebuilt.

#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include <memory>
#include <memory>
#include "scfa/gal/RayTracing.h"
#include "moho/mesh/MeshBatchKey.h"
#include "moho/app/UserWorkerPool.h"
#include "moho/render/RayRoofs.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
} // namespace scfa::gal

namespace moho
{
  class CHeightField;
  class MeshRenderer;
  class RScmResource;
  struct GeomCamera3;

  /**
   * 1: a frame without a shadow map builds the scene from the view's own mesh batch (RayScene::WaitForViewBatch).
   */
  extern int ren_RayViewBatch;
  /**
   * 1: the kernels of ambient and bounce light leave out rays that stay above all that is traced (RayRoofs.h).
   */
  extern int ren_RayRoofs;
  /**
   * 1: they look a second time, in narrower cells, at the rays that the first look doesn't rule out.
   */
  extern int ren_RayRoofsCloser;
  /**
   * 1: a worker lays that map's meshes out while the frame goes on, until the first kernel asks for the map.
   */
  extern int ren_RayRoofsAhead;

  /**
   * The height field the ray scene traces now: null when the terrain isn't drawn (ren_Terrain or its surface off).
   */
  [[nodiscard]] const CHeightField* RaySceneHeightField();

  class RayScene
  {
  public:
    static RayScene& Instance();

    /**
     * The device traces rays and a feature that reads the scene is on.
     */
    [[nodiscard]] bool Active() const;

    /**
     * Builds this frame's scene from the shadow pass's whole-view mesh batch and the height field, hands it to the
     * device.
     */
    [[nodiscard]] bool
    Submit(MeshRenderer& meshRenderer, const MeshBatchBucketTree& meshes, const CHeightField* heightField);

    /**
     * A frame without a shadow map: asks for the scene from the view's own mesh batch, which SubmitFromViewBatch
     * hands over once the frame has made it. Added in our engine implementation (ren_RayViewBatch).
     */
    void WaitForViewBatch();

    /**
     * Builds the scene WaitForViewBatch asked for from the view's batch; does nothing in a frame that didn't ask.
     */
    void SubmitFromViewBatch(MeshRenderer& meshRenderer, const MeshBatchBucketTree& meshes);

    /**
     * Tells the readers there is no scene this frame.
     */
    static void PublishOff();

    /**
     * How high the last submitted scene reaches, for RayRoofsShader.h's t3; null when no one may leave rays out. The
     * first call of a frame waits for the map and writes it to the buffer.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* RoofBuffer();
    /**
     * Which rays a kernel leaves out by that buffer, as bits of RayKernelCut.
     */
    [[nodiscard]] static std::uint32_t RoofCuts() noexcept;

    /**
     * The map itself, once RoofBuffer has answered.
     */
    [[nodiscard]] const RayRoofs& Roofs() const noexcept
    {
      return mRoofs;
    }

  private:
    struct MeshPieces
    {
      std::weak_ptr<RScmResource> resource;
      std::vector<scfa::gal::RayGeometryId> pieces; // per skin bone, or one for an unskinned batch
      std::vector<RayPieceBounds> bounds;           // of each piece
      bool skinned = false;
      bool incomplete = false; // a piece with triangles got no geometry (out of memory)
    };
    struct TerrainTile
    {
      scfa::gal::RayGeometryId geometry = 0U;
      std::uint64_t hash = 0U;
    };

    void AddMeshes(MeshRenderer& meshRenderer, const MeshBatchBucketTree& meshes);
    /**
     * Frees the pieces of meshes whose resource is gone.
     */
    void SweepMeshes();
    void AddTerrain(const CHeightField& field);
    /**
     * Has the submitted meshes laid out in the map of heights: by a worker (ren_RayRoofsAhead), or at once.
     */
    void StartRoofs();
    /**
     * Waits for that and writes the map to the buffer the kernels read.
     */
    void FinishRoofs();
    /**
     * Waits for that and drops it.
     */
    void DropRoofs() noexcept;
    /**
     * The work itself, on the scene at `scene`: reads its instances and their bounds, writes the map's meshes.
     */
    static void LayOutRoofs(void* scene);
    [[nodiscard]] bool UploadRoofs();
    /**
     * `alpha`: the pieces carry texture coordinates (an alpha-tested material).
     */
    [[nodiscard]] MeshPieces* PiecesFor(const std::shared_ptr<RScmResource>& resource, bool skinned, bool alpha);

    scfa::gal::Device* mDevice = nullptr;
    std::uint64_t mEpoch = ~0ULL; // scfa::gal::gRaySceneEpoch the pieces belong to
    std::uint32_t mSweepFrames = 0U;
    std::map<std::pair<const RScmResource*, int>, MeshPieces> mMeshes; // resource, 1 skinned | 2 alpha-tested
    std::vector<std::shared_ptr<scfa::gal::Texture>>
      mAlphaTextures; // this frame's, indexed by RayInstance::texture - 1
    const CHeightField* mTerrainField = nullptr;
    std::uint64_t mTerrainRevision = ~0ULL;
    int mTerrainStep = 1;
    int mTerrainTilesX = 0;
    int mTerrainTilesZ = 0;
    std::vector<TerrainTile> mTerrainTiles;
    std::size_t mTerrainScan = 0U;     // the next tile to rehash
    std::size_t mTerrainScanLeft = 0U; // tiles still to rehash since the heights last changed
    bool mTerrainComplete = false;     // every tile has its geometry
    std::vector<scfa::gal::RayInstance> mInstances;
    std::vector<std::array<float, 12>> mTransforms;
    RayRoofs mRoofs;
    std::shared_ptr<scfa::gal::GpuBuffer> mRoofBuffer;
    std::uint32_t mRoofElements = 0U;           // the buffer's size
    std::vector<std::uint16_t> mUploadedMeshes; // what its first elements hold
    bool mRoofsWanted = false;                  // this frame's kernels leave rays out
    bool mRoofsReady = false;
    /**
     * From StartRoofs to FinishRoofs or DropRoofs the map's meshes, mUploadedMeshes and mRoofsChanged are the task's,
     * and mInstances and mRoofBounds stay as they are.
     */
    CUserSideTask mRoofWork;
    bool mRoofsPending = false;
    std::vector<RayPieceBounds> mRoofBounds; // of the mesh pieces, in the order of mInstances
    std::size_t mRoofFirst = 0U;             // the first of them in mInstances
    float mRoofNarrowest = 1.0f;
    bool mRoofsChanged = false; // the meshes laid out differ from what the buffer held
    std::uint32_t mLoggedFrames = 0U;
    /**
     * WaitForViewBatch: the frame's scene is still to be built. Any Submit ends the wait, so one left over by a frame
     * that drew no view can't add a second scene to a later frame.
     */
    bool mWaitsForViewBatch = false;
    /**
     * The batch being added is a view's: meshes laid out for one camera (ground clutter) stay out of the scene.
     */
    bool mSkipCameraBound = false;
    /**
     * The bottom-level pieces built this frame (first sight of a mesh) and what they cost the render thread.
     */
    std::uint32_t mBuiltPieces = 0U;
    std::uint32_t mBuiltTriangles = 0U;
    double mBuildMilliseconds = 0.0;
    std::uint32_t mBuildLogs = 0U;
  };
} // namespace moho
