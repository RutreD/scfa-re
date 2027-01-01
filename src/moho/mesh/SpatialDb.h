// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/Vector.h"
#include "moho/math/AxisAlignedBox3.h"

namespace moho
{
  enum EEntityType : std::uint32_t;

  class UserEntity;
  class CGeomSolid3;
  struct GeomCamera3;
  struct Vector4f;
  struct SphereBoundsProbe;

  template <class T>
  struct SpatialShardData;

  /**
   * One object's record in a spatial map -- the value a map node carries.
   *
   * - `mBox` is the world box the owner last published (`UpdateBounds`).
   * - `mEntityType` is the routing mask `Register` was given; it picks the
   *   leaf map (0x100 unit, 0x400 projectile, 0x200 prop, anything else the
   *   generic lane) in `Insert` and `RemoveNode`.
   * - `mShardData` is the leaf lane holding the entry, null while it sits in
   *   the database's overflow map. `Insert` stores it through the fresh
   *   iterator; `Unregister` branches on it.
   * - `mFadeOut` is the dissolve cutoff and the map's sort key (see
   *   `SpatialEntryLess`); `UpdateDissolveCutoff` re-inserts the entry with a
   *   new one.
   *   - `mOwner` is the object that registered; every collect pushes it.
   */
  template <class T>
  struct SpatialEntry
  {
    moho::math::AxisAlignedBox3f mBox;
    std::uint32_t mEntityType;
    SpatialShardData<T>* mShardData;
    float mFadeOut;
    T* mOwner;
  };

  /**
   * The spatial map's ordering: entries that never fade (`mFadeOut <= 0`)
   * first, in ascending order, then the fading ones by descending cutoff.
   *
   * That order is what lets the view collect stop early.
   * `SpatialShardData<T>::FindInVolumeFromData` walks a map front to back and
   * breaks at the first fading entry whose cutoff the view already reaches --
   * every entry after it fades out sooner.
   *
   * Decoded from the compare MSVC inlined into the tree's insert and hinted
   * insert: `0 < lhs` selects the first arm, and in it `rhs <= 0` answers
   * false; otherwise `0 < rhs` answers true.
   */
  template <class T>
  struct SpatialEntryLess
  {
    [[nodiscard]] static bool operator()(
      const SpatialEntry<T>& lhs,
      const SpatialEntry<T>& rhs
    ) noexcept
    {
      if (lhs.mFadeOut > 0.0f) {
        return rhs.mFadeOut > 0.0f && lhs.mFadeOut > rhs.mFadeOut;
      }
      return rhs.mFadeOut > 0.0f || lhs.mFadeOut < rhs.mFadeOut;
    }
  };

  /**
   * The spatial database's map type: a VC8 multiset of entries in fade order.
   */
  template <class T>
  using SpatialMap = fa::multiset<SpatialEntry<T>, SpatialEntryLess<T>>;

  template <class T>
  struct SpatialShard
  {
    SpatialShard<T>* mParent;
    scfa::Rect2i mAreaRect;
    std::int32_t mLevel;
    std::int32_t mUnitCount;
    std::int32_t mProjectileCount;
    std::int32_t mPropCount;
    std::int32_t mEntityCount;
    moho::math::AxisAlignedBox3f mBounds;
    fa::vector<SpatialShard<T>*> mShards;   // the 4x4 children while mLevel > 0
    fa::vector<SpatialShardData<T>*> mData; // the 4x4 leaf lanes once mLevel <= 0

    /**
     * Builds one shard node (or one leaf-data lane set) for the recursive 4x4
     * spatial partition tree.
     */
    SpatialShard(std::int32_t level, SpatialShard<T>* parent, const scfa::Rect2i& areaRect);

    /**
     * Deletes the owned child shards or leaf-data lanes and clears whichever
     * vector held them; both vectors then release their storage as members.
     */
    ~SpatialShard();

    SpatialShard(const SpatialShard&) = delete;
    SpatialShard& operator=(const SpatialShard&) = delete;

    /**
     * Returns true when this shard has no entities for the requested type mask.
     */
    [[nodiscard]] bool CountType(EEntityType type) const;

    /**
     * Decrements one requested entity-lane counter on this shard and all
     * ancestors.
     */
    static void DecrementCount(SpatialShard<T>* shard, EEntityType type);

    /**
     * Rebuilds this shard bounds from the 16 child lanes and propagates
     * recalculation up the parent chain.
     */
    void RecalculateBounds();
  };

  template <class T>
  struct SpatialShardData
  {
    using iterator = typename SpatialMap<T>::iterator;

    SpatialShard<T>* mShard;

    std::int32_t mTimeSinceRecalc;
    moho::math::AxisAlignedBox3f mBounds;
    SpatialMap<T> mMapUnits;
    SpatialMap<T> mMapProjectiles;
    SpatialMap<T> mMapProps;
    SpatialMap<T> mMapEntities;

    /**
     * Names the owning shard, zeroes the header and staleness counter and
     * seeds the bounds inverted; the four maps construct their own heads.
     */
    explicit SpatialShardData(SpatialShard<T>* ownerShard);

    /**
     * Member destruction only: the four maps' `~_Tree`, entities first,
     * inlined into this body.
     */
    ~SpatialShardData();

    SpatialShardData(const SpatialShardData&) = delete;
    SpatialShardData& operator=(const SpatialShardData&) = delete;

    /**
     * Inserts one entry into the map its routing mask selects, widens this lane's bounds, stores this lane into the
     * entry through the new iterator, and propagates the bounds and the type count up the shard chain.
     */
    iterator Insert(const SpatialEntry<T>& entry);

    /**
     * Appends all entity pointers from selected leaf maps to destination.
     */
    static void CollectFromData(EEntityType type, scfa::fastvector<T*>& destination, SpatialShardData<T>* data);

    /**
     * Returns true when this leaf-data lane has no entities for the requested
     * type mask.
     */
    [[nodiscard]] static bool HasType(const SpatialShardData<T>* data, EEntityType type);

    /**
     * Rebuilds leaf-map aggregate bounds and updates owner shard bounds.
     */
    void RecalculateBounds();

    /**
     * Added in our engine implementation: the leaf half of `RecalculateBounds` - the aggregate bounds and the refresh
     * counter - without the owner shard's update.
     */
    void RecalculateOwnBounds();

    /**
     * Recursively collects selected entities from every shard/data lane.
     */
    static void Collect(SpatialShard<T>* shard, EEntityType type, scfa::fastvector<T*>& destination);

    /**
     * Recursively collects selected entities that intersect one AABB query.
     */
    static void CollectInBox(
      SpatialShard<T>* shard,
      EEntityType type,
      const moho::math::AxisAlignedBox3f& bounds,
      scfa::fastvector<T*>& destination
    );

    /**
     * Collects selected leaf-map entities intersecting one AABB query.
     */
    void CollectInBoxFromData(
      const moho::math::AxisAlignedBox3f& bounds,
      EEntityType type,
      scfa::fastvector<T*>& destination
    );

    /**
     * Recursively collects selected entities that intersect one convex volume.
     */
    static void
    CollectInVolume(SpatialShard<T>* shard, EEntityType type, CGeomSolid3* volume, scfa::fastvector<T*>& destination);

    /**
     * Collects selected leaf-map entities intersecting one convex volume.
     */
    void CollectInVolumeFromData(scfa::fastvector<T*>& destination, EEntityType type, CGeomSolid3* volume);

    /**
     * Recursively collects selected entities that intersect one bounding sphere — walks the 4x4 child shard array.
     */
    [[nodiscard]] static bool CollectInSphere(
      SpatialShard<T>* shard,
      EEntityType type,
      const SphereBoundsProbe& probe,
      scfa::fastvector<T*>& destination
    );

    /**
     * Collects entities from this leaf shard-data lane that intersect one bounding sphere. Skips the lane when the
     * shard reports no entities of the requested type or when the sphere does not touch the lane's AABB.
     */
    [[nodiscard]] bool
    CollectInSphereFromData(EEntityType type, const SphereBoundsProbe& probe, scfa::fastvector<T*>& destination);

    /**
     * Erases one entry from the map its routing mask selects and decrements
     * shard counters up the parent chain.
     */
    void RemoveNode(iterator node);

    /**
     * Collects leaf-lane entities intersecting one volume with fade-threshold
     * early-out driven by support selector and viewport plane lanes.
     */
    static void FindInVolumeFromData(
      const Vector4f& fadePlane,
      const moho::math::Vector3f& supportSelector,
      SpatialShardData<T>* data,
      EEntityType type,
      CGeomSolid3* volume,
      scfa::fastvector<T*>& destination
    );

    /**
     * Recursively collects entities intersecting one volume using view/fade
     * cull inputs for leaf-lane filtering.
     */
    static void FindInVolume(
      SpatialShard<T>* shard,
      EEntityType type,
      CGeomSolid3* volume,
      const moho::math::Vector3f& supportSelector,
      const Vector4f& fadePlane,
      scfa::fastvector<T*>& destination
    );
  };

  /**
   * The spatial database: a recursive 4x4 shard partition over the playable
   * area plus a fade-ordered overflow map.
   *
   * Two instantiations exist: `SpatialDB<MeshInstance>`, owned inline by
   * `MeshRenderer`, and `SpatialDB<UserEntity>`, owned inline by
   * `CWldSession`. Their bodies differ only in pointer types -- which
   * is why the export names only one of them, and why this was previously as a
   * single flat `SpatialDB_MeshInstance` that had to serve as both the database
   * and the per-object handle.
   */
  template <class T>
  struct SpatialDB
  {
    fa::vector<SpatialShard<T>*> mShards; // the 4x4 top-level shards
    SpatialShardData<T> mShardData;       // entries outside the shard grid
    std::int32_t mMapWidth;
    std::int32_t mMapHeight;
    std::int32_t mShardWidth;
    std::int32_t mShardHeight;
    std::int32_t mShardLevel;
    SpatialMap<T> mMapTree; // registered entries not yet bounded

    /**
     * shard vector.
     */
    SpatialDB();

    /**
     * members release the rest.
     */
    ~SpatialDB();

    SpatialDB(const SpatialDB&) = delete;
    SpatialDB& operator=(const SpatialDB&) = delete;

    void ResizeForMap(std::int32_t width, std::int32_t height);

    std::int32_t Collect(scfa::fastvector<T*>& dest, EEntityType type);
    std::int32_t CollectInBox(scfa::fastvector<T*>& dest, const moho::math::AxisAlignedBox3f& bounds);
    std::int32_t CollectInSphere(scfa::fastvector<T*>& dest, EEntityType type, const SphereBoundsProbe& probe);
    std::int32_t CollectInVolume(scfa::fastvector<T*>& dest, EEntityType type, CGeomSolid3* volume);
    std::int32_t CollectAllInVolume(
      scfa::fastvector<T*>& dest,
      CGeomSolid3* volume,
      const moho::math::Vector3f& supportSelector,
      const Vector4f& fadePlane
    );
    std::int32_t CollectInView(GeomCamera3* camera, scfa::fastvector<T*>& dest, EEntityType type);
  };

  /**
   * One object's registration in a `SpatialDB<T>` -- two words, embedded by
   * value in every participant (`MeshInstance`, `UserEntity`, `ShoreCell`,
   * `CWldTerrainDecal`, `WaveGenerator`).
   *
   * - `mDb` is the database registered into.
   * - `mNode` is the entry's iterator into whichever map holds it:
   *   the database's overflow map until the first `UpdateBounds`, a leaf
   *   lane's map after. Every member dereferences it immediately, because
   *   nothing calls one on an unregistered entry.
   *
   * Only the destructor and `Register` test `mDb`; `Unregister` zeroes it and
   * leaves `mNode` as it was.
   */
  template <class T>
  struct SpatialDBEntry
  {
    using iterator = typename SpatialMap<T>::iterator;

    SpatialDB<T>* mDb;
    iterator mNode;

    SpatialDBEntry() noexcept
      : mDb(nullptr)
      , mNode()
    {}

    ~SpatialDBEntry()
    {
      if (mDb != nullptr) {
        Unregister();
      }
    }

    void Register(SpatialDB<T>* db, T* owner, std::int32_t routingMask);

    void Unregister();

    void UpdateDissolveCutoff(float cutoff);

    void UpdateBounds(const moho::math::AxisAlignedBox3f& bounds);
  };
} // namespace moho
