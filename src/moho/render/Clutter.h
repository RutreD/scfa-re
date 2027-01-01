// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/containers/Set.h"

#include <cstddef>
#include <cstdint>

#include "moho/math/AxisAlignedBox3.h"
#include "legacy/containers/Vector.h"

namespace fa
{
  struct string;
}

namespace moho
{
  class CHeightField;
  class MeshInstance;
  class MeshRenderer;
  struct GeomCamera3;
  struct RMeshBlueprint;

  struct ClutterRegion;
  class ClutterRegionKey;

  /**
   * `moho::Clutter::Seed`: one weighted mesh choice of a terrain type's
   * clutter.
   *
   * where a local seed goes out of scope.
   */
  struct ClutterSurfaceElement
  {
    ClutterSurfaceElement() = default;

    /**
     * Builds a seed from one `{weight, prop blueprint path}` entry of a terrain type's `Clutter.Seeds` table: looks the
     * prop blueprint up in the active rules and takes its display scale and mesh blueprint.
     */
    ClutterSurfaceElement(float selectionWeight, const fa::string& meshBlueprintId);

    ClutterSurfaceElement(const ClutterSurfaceElement&) = default;
    ClutterSurfaceElement& operator=(const ClutterSurfaceElement&) = default;
    virtual ~ClutterSurfaceElement() = default;

    float selectionWeight = 0.0f;
    float uniformScale = 1.0f;
    RMeshBlueprint* meshBlueprint = nullptr;
  };

  /**
   * `moho::Clutter::Surface`. The trailing seed storage `mSeeds` is a
   * `fa::vector<ClutterSurfaceElement>`, built and destroyed by real
   * constructor/destructor members rather than free functions called from a
   * hand-written loop.
   */
  struct ClutterSurfaceEntry
  {
    /**
     * Zeroes `density`; `mSeeds` starts empty.
     */
    ClutterSurfaceEntry() = default;

    /**
     * `mSeeds` destroys its elements (each through its virtual destructor)
     * and frees its buffer.
     */
    virtual ~ClutterSurfaceEntry() = default;

    std::int32_t density = 0;
    fa::vector<ClutterSurfaceElement> mSeeds;
  };

  /**
   * The three clutter lists are all MSVC8 `list` heads with `{next, prev, value}`
   * nodes. `mList1` holds the
   * 128-region pool blocks, `mList2` the recycle list, and each region's
   * `mMap` the payloads that region owns.
   */
  using ClutterRegionList = fa::list<ClutterRegion*>;
  using ClutterPayloadList = fa::list<MeshInstance*>;

  /**
   * The region-key element of `Clutter::mKeys`. The vtable slot is a real vptr, which is exactly
   * what MSVC emits for a polymorphic class's constructors and destructor.
   */
  class ClutterRegionKey
  {
  public:
    ClutterRegionKey() noexcept = default;

    ClutterRegionKey(
      const std::int32_t x,
      const std::int32_t z
    ) noexcept
      : mX(x)
      , mZ(z)
    {}

    explicit ClutterRegionKey(const ClutterRegion& region) noexcept;

    ClutterRegionKey(const ClutterRegionKey& other) noexcept = default;
    ClutterRegionKey& operator=(const ClutterRegionKey& other) noexcept = default;

    virtual ~ClutterRegionKey() = default;

    std::int32_t mX = 0;
    std::int32_t mZ = 0;
  };

  /**
   * Ordering for `Clutter::mKeys`: x, then z.
   */
  struct ClutterRegionKeyLess
  {
    [[nodiscard]] static bool operator()(
      const ClutterRegionKey& lhs,
      const ClutterRegionKey& rhs
    ) noexcept
    {
      return (lhs.mX < rhs.mX) || (lhs.mX == rhs.mX && lhs.mZ < rhs.mZ);
    }
  };

  using ClutterRegionKeySet = fa::set<ClutterRegionKey, ClutterRegionKeyLess>;

  /**
   * `moho::Clutter::Region`. Polymorphic: its constructor and destructor store
   * its vtable, and `Clutter::Shutdown` frees the 128-region pool
   * blocks with `delete[]` (vtable slot 0, flag 3).
   */
  struct ClutterRegion
  {
    ClutterRegion* mNext;
    ClutterRegion* mPrev;
    std::int32_t mX;
    std::int32_t mZ;
    moho::math::AxisAlignedBox3f mBox;
    ClutterPayloadList mMap; // the mesh instances this region owns

    /**
     * Initializes region links and key coordinates, then allocates one empty
     * region-map list sentinel.
     */
    ClutterRegion();

    /**
     * Resets the region (`ResetState`); `mMap` then frees its nodes.
     */
    virtual ~ClutterRegion();

    /**
     * Unlinks the region from the active chain, clears its X/Z tags, deletes
     * the mesh instances it owns and empties `mMap`.
     */
    void ResetState();
  };

  class WRenViewport;

  class Clutter
  {
    /**
     * `WRenViewport::Render` drives the per-frame clutter refresh by calling
     * `UpdateCurrent` then `GenerateNew` directly.
     */
    friend class WRenViewport;

  public:
    /**
     * Initializes list sentinels, surface entries, key-tree head sentinel, and
     * zeroes runtime lanes.
     */
    Clutter();

    /**
     * Runs `Shutdown`; the members then free themselves.
     *
     * vtable slot 2.
     */
    virtual ~Clutter();

    /**
     * Thunk lane that reuses `Shutdown()` to reset region/surface state.
     */
    void Initialize();

    /**
     * Runs one clutter update tick by culling stale regions, then generating
     * new visible region clutter around the active camera.
     */
    void Update(const GeomCamera3* camera);

    /**
     * Clears active regions, resets per-surface runtime lanes, and releases
     * both intrusive list caches.
     */
    void Shutdown();

    /**
     * Destroys the current-region chain and resets region-key tree state.
     */
    void Clear();

  public:
    /**
     * Removes one region from active/key lanes, resets region runtime map state,
     * and appends the region to the recycle list lane.
     */
    void DestroyRegion(ClutterRegion* region);

  private:
    /**
     * Detaches one region node from the active doubly-linked chain and updates
     * `mCurRegion` when it points at the removed node.
     */
    void UnlinkRegion(ClutterRegion* region);

    /**
     * Returns whether one region AABB is both within clutter radius distance
     * from the camera and intersecting the camera frustum-solid lane.
     */
    bool IsVisible(const GeomCamera3* camera, const moho::math::AxisAlignedBox3f& regionBox);

    /**
     * Returns visibility state for one clutter region by delegating to AABB
     * visibility test using the region's box lane.
     */
    bool IsVisible(const GeomCamera3* camera, const ClutterRegion* region);

    /**
     * Culls active clutter regions that move beyond the configured clutter radius
     * or outside the current camera frustum-solid lane.
     */
    void UpdateCurrent(const GeomCamera3* camera);

    /**
     * Scans the camera neighborhood in 2x2 terrain tiles, creates new visible
     * clutter regions, and populates each region from four terrain-type corners.
     */
    void GenerateNew(const GeomCamera3* camera);

    /**
     * Acquires one region from the recycle pool (expanding pool blocks on demand), links it into the active chain,
     * stamps coordinates/bounds, and inserts its key into the region-key tree.
     */
    ClutterRegion* CreateRegion(int x, int z, const moho::math::AxisAlignedBox3f& box);

    /**
     * Checks whether one `(x,z)` region key already exists in the clutter
     * region-key RB-tree lane.
     */
    [[nodiscard]] bool IsCluttered(int x, int z);

    /**
     * Lazily resolves one terrain-type clutter table and builds cached density
     * + seed entries for that surface index.
     */
    const ClutterSurfaceEntry& GetSurface(std::uint8_t terrainType);

    /**
     * Spawns clutter mesh instances for one region based on per-surface
     * density/seed weights and appends them to the region runtime list.
     */
    void PopulateRegionClutter(
      const GeomCamera3* camera,
      const CHeightField& heightField,
      ::moho::ClutterRegion* region,
      float densityScale,
      const ClutterSurfaceEntry& surface
    );

  public:
    ClutterRegionList mList1;
    ClutterRegionList mList2;
    std::uint8_t mBuffer[0x100];
    ClutterSurfaceEntry mSurfaces[256];
    ClutterRegionKeySet mKeys;
    ClutterRegion* mCurRegion;
  };
} // namespace moho