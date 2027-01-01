// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshPrivate.h"
#include <utility>

bool moho::ren_ParallelCull = true;
namespace
{

  constexpr std::uint32_t kSpatialEntityTypeUnit = 0x00000100u;
  constexpr std::uint32_t kSpatialEntityTypeProjectile = 0x00000400u;
  constexpr std::uint32_t kSpatialEntityTypeProp = 0x00000200u;
  constexpr std::uint32_t kSpatialEntityTypeEntity = 0x00000800u;
  constexpr std::int32_t kSpatialShardSlotCount = 16;
  constexpr std::int32_t kSpatialShardGridDimension = 4;
  constexpr std::int32_t kSpatialShardLevelSmall = 1;
  constexpr std::int32_t kSpatialShardLevelMedium = 2;
  constexpr std::int32_t kSpatialShardLevelLarge = 3;
  constexpr std::int32_t kSpatialShardLevelSmallThreshold = 0x100;
  constexpr std::int32_t kSpatialShardLevelMediumThreshold = 0x400;
  constexpr std::int32_t kSpatialShardCellSizeByLevel[4] = {
    16,   // index 0 (unused by shard constructors)
    64,   // index 1
    256,  // index 2
    1024, // index 3
  };

  [[nodiscard]] std::uint32_t EntityTypeBits(
    const moho::EEntityType type
  ) noexcept
  {
    return std::to_underlying(type);
  }

  template <class T>
  [[nodiscard]] bool SpatialShardHasNoRequestedType(
    const moho::SpatialShard<T>& shard,
    const moho::EEntityType type
  ) noexcept
  {
    return shard.CountType(type);
  }

  template <class T>
  [[nodiscard]] bool SpatialShardDataHasNoRequestedType(
    const moho::SpatialShardData<T>& data,
    const moho::EEntityType type
  ) noexcept
  {
    return moho::SpatialShardData<T>::HasType(&data, type);
  }

  [[nodiscard]] bool SolidContainsAabb(
    const moho::CGeomSolid3& solid,
    const moho::math::AxisAlignedBox3f& bounds
  ) noexcept
  {
    for (const moho::math::Plane3f& plane : solid.planes_) {
      const float supportX = std::signbit(plane.Normal.x) ? bounds.Min.x : bounds.Max.x;
      const float supportY = std::signbit(plane.Normal.y) ? bounds.Min.y : bounds.Max.y;
      const float supportZ = std::signbit(plane.Normal.z) ? bounds.Min.z : bounds.Max.z;

      const float signedDistance =
        (plane.Normal.x * supportX) + (plane.Normal.y * supportY) + (plane.Normal.z * supportZ) - plane.Constant;
      if (signedDistance > 0.0f) {
        return false;
      }
    }

    return true;
  }

  using moho::SphereBoundsProbe;

  /**
   * Returns true when the sphere defined by `probe.center` / `probe.radius` intersects (or fully contains) the
   * axis-aligned box `bounds`.
   */
  [[nodiscard]] bool SphereIntersectsAabb(
    const moho::math::AxisAlignedBox3f& bounds,
    const SphereBoundsProbe& probe
  ) noexcept
  {
    const auto axisDistance = [](const float minLane, const float maxLane, const float centerLane) noexcept {
      float gap = centerLane - maxLane;
      const float belowLane = minLane - centerLane;
      if (belowLane > gap) {
        gap = belowLane;
      }
      return gap < 0.0f ? 0.0f : gap;
    };

    const float dx = axisDistance(bounds.Min.x, bounds.Max.x, probe.center.x);
    const float dy = axisDistance(bounds.Min.y, bounds.Max.y, probe.center.y);
    const float dz = axisDistance(bounds.Min.z, bounds.Max.z, probe.center.z);

    return (probe.radius * probe.radius) >= ((dx * dx) + (dy * dy) + (dz * dz));
  }

  /**
   * Returns true when both the minimum-corner and the maximum-corner of `bounds` lie strictly within the sphere. For an
   * axis-aligned box the two opposite corners are the furthest pair of vertices.
   */
  [[nodiscard]] bool SphereContainsAabbDiagonal(
    const SphereBoundsProbe& probe,
    const moho::math::AxisAlignedBox3f& bounds
  ) noexcept
  {
    const auto distanceSquaredTo = [&probe](const float x, const float y, const float z) noexcept {
      const float dx = std::fabs(x - probe.center.x);
      const float dy = std::fabs(y - probe.center.y);
      const float dz = std::fabs(z - probe.center.z);
      return (dx * dx) + (dy * dy) + (dz * dz);
    };

    const float radiusSquared = probe.radius * probe.radius;
    if (distanceSquaredTo(bounds.Min.x, bounds.Min.y, bounds.Min.z) > radiusSquared) {
      return false;
    }
    return distanceSquaredTo(bounds.Max.x, bounds.Max.y, bounds.Max.z) <= radiusSquared;
  }

  /**
   * Dispatches one convex-volume vs AABB reject test used by spatial-shard
   * volume collection hot paths.
   */
  [[nodiscard]] bool IntersectsShardVolumeBounds(
    const moho::CGeomSolid3& volume,
    const moho::math::AxisAlignedBox3f& bounds
  ) noexcept
  {
    return volume.Intersects(bounds);
  }

  // The spatial maps are `moho::SpatialMap<T>` -- an `fa::multiset` of
  // `SpatialEntry<T>` in `SpatialEntryLess` order -- and the shard arrays are
  // `fa::vector`s (SpatialDb.h). The hand-rolled copies that used to live here
  // implemented all of it a second time over the same nodes -- the erase as a
  // silent no-op for a while (564d7e57d) -- so they are gone, and the source
  // says `map.insert(entry)` and `mShards.resize(16)`.

  [[nodiscard]] std::int32_t FloorSpatialCellCoordinate(
    const float value
  ) noexcept
  {
    return static_cast<std::int32_t>(std::floor(value * 0.0625f));
  }

  /**
   * Returns true when min-x/min-z cell coordinates changed between two AABBs
   * in 16-unit spatial bins.
   */
  [[nodiscard]] bool HasSpatialCellChanged(
    const moho::math::AxisAlignedBox3f& previousBounds,
    const moho::math::AxisAlignedBox3f& updatedBounds
  ) noexcept
  {
    return FloorSpatialCellCoordinate(previousBounds.Min.x) != FloorSpatialCellCoordinate(updatedBounds.Min.x) ||
      FloorSpatialCellCoordinate(previousBounds.Min.z) != FloorSpatialCellCoordinate(updatedBounds.Min.z);
  }

  /**
   * Expands shard bounds with one AABB and propagates the merge through all
   * parent shards.
   */
  template <class T>
  void PropagateBoundsToShardChain(
    moho::SpatialShard<T>* shard,
    const moho::math::AxisAlignedBox3f& bounds
  ) noexcept
  {
    for (moho::SpatialShard<T>* current = shard; current != nullptr; current = current->mParent) {
      current->mBounds.Min.x = std::min(current->mBounds.Min.x, bounds.Min.x);
      current->mBounds.Min.y = std::min(current->mBounds.Min.y, bounds.Min.y);
      current->mBounds.Min.z = std::min(current->mBounds.Min.z, bounds.Min.z);
      current->mBounds.Max.x = std::max(current->mBounds.Max.x, bounds.Max.x);
      current->mBounds.Max.y = std::max(current->mBounds.Max.y, bounds.Max.y);
      current->mBounds.Max.z = std::max(current->mBounds.Max.z, bounds.Max.z);
    }
  }

  /**
   * Increments one type-lane counter on a shard and all parent shards.
   */
  template <class T>
  void IncrementShardTypeCountChain(
    moho::SpatialShard<T>* shard,
    const std::uint32_t typeBits
  ) noexcept
  {
    for (moho::SpatialShard<T>* current = shard; current != nullptr; current = current->mParent) {
      if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
        ++current->mUnitCount;
      } else if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
        ++current->mProjectileCount;
      } else if ((typeBits & kSpatialEntityTypeProp) != 0u) {
        ++current->mPropCount;
      } else if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
        ++current->mEntityCount;
      }
    }
  }

  /**
   * Appends the owner of every entry in `map` whose box `accept` takes -- the range walk and `push_back` every leaf
   * collect body runs over up to four maps.
   */
  template <class T, class Predicate>
  void CollectEntries(
    const moho::SpatialMap<T>& map,
    scfa::fastvector<T*>& destination,
    const Predicate& accept
  )
  {
    for (const moho::SpatialEntry<T>& entry : map) {
      if (accept(entry.mBox)) {
        destination.push_back(entry.mOwner);
      }
    }
  }

  /**
   * Scans one leaf `SpatialShardData` lane and appends all entity owners whose node AABBs intersect the query `bounds`
   * for requested type masks.
   */
  template <class T>
  void CollectInBoxFromLeafData(
    const moho::math::AxisAlignedBox3f& bounds,
    moho::SpatialShardData<T>& data,
    const moho::EEntityType type,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardDataHasNoRequestedType(data, type) || !bounds.TestIntersection(data.mBounds)) {
      return;
    }

    if (data.mTimeSinceRecalc > 500) {
      data.RecalculateBounds();
    }

    const std::uint32_t typeBits = EntityTypeBits(type);

    const auto intersectsQuery = [&bounds](const moho::math::AxisAlignedBox3f& nodeBox) {
      return bounds.TestIntersection(nodeBox);
    };

    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      CollectEntries(data.mMapUnits, destination, intersectsQuery);
    }

    if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      CollectEntries(data.mMapProjectiles, destination, intersectsQuery);
    }

    if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      CollectEntries(data.mMapProps, destination, intersectsQuery);
    }

    if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
      CollectEntries(data.mMapEntities, destination, intersectsQuery);
    }
  }

  template <class T>
  void CollectInVolumeFromLeafData(
    scfa::fastvector<T*>& destination,
    moho::SpatialShardData<T>& data,
    const moho::EEntityType type,
    const moho::CGeomSolid3& volume
  )
  {
    if (SpatialShardDataHasNoRequestedType(data, type) || !IntersectsShardVolumeBounds(volume, data.mBounds)) {
      return;
    }

    if (data.mTimeSinceRecalc > 500) {
      data.RecalculateBounds();
    }

    const bool boundsContainData = SolidContainsAabb(volume, data.mBounds);
    const std::uint32_t typeBits = EntityTypeBits(type);

    const auto intersectsOrContained = [&volume, boundsContainData](const moho::math::AxisAlignedBox3f& nodeBox) {
      return boundsContainData || IntersectsShardVolumeBounds(volume, nodeBox);
    };

    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      CollectEntries(data.mMapUnits, destination, intersectsOrContained);
    }

    if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      CollectEntries(data.mMapProjectiles, destination, intersectsOrContained);
    }

    if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      CollectEntries(data.mMapProps, destination, intersectsOrContained);
    }

    if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
      CollectEntries(data.mMapEntities, destination, intersectsOrContained);
    }
  }

  [[nodiscard]] float SelectSupportCoordinate(
    const float minValue,
    const float maxValue,
    const float supportSelectorLane
  ) noexcept
  {
    return std::signbit(supportSelectorLane) ? maxValue : minValue;
  }

  [[nodiscard]] float ComputeFadeThresholdForBounds(
    const moho::Vector4f& fadePlane,
    const moho::math::Vector3f& supportSelector,
    const moho::math::AxisAlignedBox3f& bounds
  ) noexcept
  {
    const float supportX = SelectSupportCoordinate(bounds.Min.x, bounds.Max.x, supportSelector.x);
    const float supportY = SelectSupportCoordinate(bounds.Min.y, bounds.Max.y, supportSelector.y);
    const float supportZ = SelectSupportCoordinate(bounds.Min.z, bounds.Max.z, supportSelector.z);
    return fadePlane.x * supportX + fadePlane.y * supportY + fadePlane.z * supportZ + fadePlane.w;
  }

  [[nodiscard]] moho::math::Vector3f BuildViewSupportSelector(
    const moho::GeomCamera3& camera
  ) noexcept
  {
    moho::math::Vector3f supportSelector{};
    supportSelector.x = -camera.inverseView.r[2].x;
    supportSelector.y = -camera.inverseView.r[2].y;
    supportSelector.z = -camera.inverseView.r[2].z;
    return supportSelector;
  }

  /**
   * Builds view-space support selector lanes from camera inverse-view row 2
   * and runs leaf-data frustum/fade collection.
   */
  template <class T>
  void CollectInViewFromLeafData(
    scfa::fastvector<T*>& destination,
    moho::SpatialShardData<T>* const data,
    moho::GeomCamera3* const camera,
    const moho::EEntityType type
  )
  {
    const moho::math::Vector3f supportSelector = BuildViewSupportSelector(*camera);
    moho::SpatialShardData<T>::FindInVolumeFromData(
      camera->viewport.r[1], supportSelector, data, type, &camera->solid2, destination
    );
  }

  /**
   * Builds view-space support selector lanes from camera inverse-view row 2
   * and runs one shard frustum/fade collection pass.
   */
  template <class T>
  void CollectInViewFromShard(
    moho::GeomCamera3* const camera,
    scfa::fastvector<T*>& destination,
    moho::SpatialShard<T>* const shard,
    const moho::EEntityType type
  )
  {
    const moho::math::Vector3f supportSelector = BuildViewSupportSelector(*camera);
    moho::SpatialShardData<T>::FindInVolume(
      shard, type, &camera->solid2, supportSelector, camera->viewport.r[1], destination
    );
  }

  /**
   * The view collect's map walk. The map is in `SpatialEntryLess` order, so once a fading entry's cutoff is within the
   * view's threshold every entry after it fades sooner and the walk stops.
   */
  template <class T>
  void CollectVolumeCandidatesWithFade(
    const moho::SpatialMap<T>& map,
    const moho::CGeomSolid3& volume,
    const bool dataBoundsContained,
    const float fadeThreshold,
    scfa::fastvector<T*>& destination
  )
  {
    for (const moho::SpatialEntry<T>& entry : map) {
      if (entry.mFadeOut > 0.0f && fadeThreshold >= entry.mFadeOut) {
        break;
      }

      if (dataBoundsContained || volume.Intersects(entry.mBox)) {
        destination.push_back(entry.mOwner);
      }
    }
  }

  /**
   * The collection half of `SpatialShardData<T>::FindInVolumeFromData`, run once the leaf has
   * passed its type and bounds tests and had its bounds refreshed.
   */
  template <class T>
  void CollectLeafVolumeCandidates(
    const moho::Vector4f& fadePlane,
    const moho::math::Vector3f& supportSelector,
    const moho::SpatialShardData<T>& data,
    const moho::EEntityType type,
    const moho::CGeomSolid3& volume,
    scfa::fastvector<T*>& destination
  )
  {
    const bool dataBoundsContained = SolidContainsAabb(volume, data.mBounds);
    const float fadeThreshold = ComputeFadeThresholdForBounds(fadePlane, supportSelector, data.mBounds);
    const std::uint32_t typeBits = EntityTypeBits(type);

    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      CollectVolumeCandidatesWithFade(data.mMapUnits, volume, dataBoundsContained, fadeThreshold, destination);
    }

    if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      CollectVolumeCandidatesWithFade(data.mMapProjectiles, volume, dataBoundsContained, fadeThreshold, destination);
    }

    if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      CollectVolumeCandidatesWithFade(data.mMapProps, volume, dataBoundsContained, fadeThreshold, destination);
    }

    if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
      CollectVolumeCandidatesWithFade(data.mMapEntities, volume, dataBoundsContained, fadeThreshold, destination);
    }
  }

  /**
   * The leaf-level type and bounds tests of `SpatialShardData<T>::FindInVolumeFromData`.
   */
  template <class T>
  [[nodiscard]] bool VolumeLeafPasses(
    const moho::SpatialShardData<T>& data,
    const moho::EEntityType type,
    const moho::CGeomSolid3& volume
  )
  {
    return !SpatialShardDataHasNoRequestedType(data, type) && IntersectsShardVolumeBounds(volume, data.mBounds);
  }

  /**
   * The periodic bounds refresh `SpatialShardData<T>::FindInVolumeFromData` runs on a leaf that passed.
   */
  template <class T>
  [[nodiscard]] bool VolumeLeafNeedsRefresh(
    const moho::SpatialShardData<T>& data
  )
  {
    return data.mTimeSinceRecalc > 500;
  }

  /**
   * The leaf-level gate of `SpatialShardData<T>::FindInVolumeFromData`: the type and bounds tests,
   * then the periodic bounds refresh. True when the leaf goes on to collection.
   */
  template <class T>
  [[nodiscard]] bool PrepareVolumeLeaf(
    moho::SpatialShardData<T>& data,
    const moho::EEntityType type,
    const moho::CGeomSolid3& volume
  )
  {
    if (!VolumeLeafPasses(data, type, volume)) {
      return false;
    }

    if (VolumeLeafNeedsRefresh(data)) {
      data.RecalculateBounds();
    }
    return true;
  }

  /**
   * Added in our engine implementation (`ren_ParallelCull`): a run of sibling leaves a parallel volume
   * query tests together.
   */
  template <class T>
  struct VolumeLeafGroup
  {
    moho::SpatialShardData<T>* const* mLeaves;
    std::int32_t mCount;
  };

  /**
   * Added in our engine implementation (`ren_ParallelCull`): the serial half of a parallel volume query. Walks the
   * shard tree exactly as `SpatialShardData<T>::FindInVolume` does - same shard tests, same order.
   */
  template <class T>
  void GatherVolumeLeafGroups(
    moho::SpatialShard<T>* const shard,
    const moho::EEntityType type,
    const moho::CGeomSolid3& volume,
    std::vector<VolumeLeafGroup<T>>& groups,
    std::size_t& items
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type) || !volume.Intersects(shard->mBounds)) {
      return;
    }

    if (shard->mLevel <= 0) {
      groups.push_back(VolumeLeafGroup<T>{shard->mData.data(), 16});
      // Added in our engine implementation (ren_ParallelCullMinItems): the requested entries under this
      // shard, its own counts.
      const std::uint32_t typeBits = EntityTypeBits(type);
      items += static_cast<std::size_t>(
        ((typeBits & kSpatialEntityTypeUnit) != 0u ? shard->mUnitCount : 0) +
        ((typeBits & kSpatialEntityTypeProjectile) != 0u ? shard->mProjectileCount : 0) +
        ((typeBits & kSpatialEntityTypeProp) != 0u ? shard->mPropCount : 0) +
        ((typeBits & kSpatialEntityTypeEntity) != 0u ? shard->mEntityCount : 0)
      );
      return;
    }

    for (std::int32_t index = 0; index < 16; ++index) {
      GatherVolumeLeafGroups(shard->mShards[index], type, volume, groups, items);
    }
  }

  moho::TConVar<bool> gTConVar_ren_ParallelCull(
    "ren_ParallelCull",
    "Run large view queries (visible meshes and decals, fog-of-war circles) on user worker threads "
    "(see user_Workers). Collects exactly what the serial queries collect, in the same order.",
    &moho::ren_ParallelCull
  );

  /**
   * Below this many leaf groups the query runs on the calling thread.
   */
  constexpr std::size_t kParallelCullMinGroups = 8u;

  /**
   * Changed in our engine implementation: `ren_ParallelCullMinItems`. Waking the user workers costs
   * more than a small query's leaf work: the projectile-icon and minimap queries ran 0.01-0.05 ms
   * slower in parallel while the whole-map mesh query ran 0.23 ms faster
   * (tmp/claude/perf298/abrun_pcull.out). Below this many requested entries under the gathered shards
   * the query runs on the calling thread. 0 keeps only the group count test. 1000 measured: projectile
   * icons and minimap faster, mesh queries unchanged.
   */
  int ren_ParallelCullMinItems = 1000;

  moho::TConVar<int> gTConVar_ren_ParallelCullMinItems(
    "ren_ParallelCullMinItems",
    "View queries with fewer entries than this under the shards they reach run on the calling thread "
    "(0 = decide by shard count only).",
    &ren_ParallelCullMinItems
  );

  /**
   * Added in our engine implementation (`ren_ParallelCull`): a whole-database volume query, as
   * `SpatialDB<T>:: CollectAllInVolume` / `CollectInView` run it, with the leaf work spread over the user worker pool.
   */
  template <class T>
  [[nodiscard]] bool CollectInVolumeParallel(
    fa::vector<moho::SpatialShard<T>*>& shards,
    moho::SpatialShardData<T>& rootData,
    const moho::EEntityType type,
    moho::CGeomSolid3& volume,
    const moho::math::Vector3f& supportSelector,
    const moho::Vector4f& fadePlane,
    scfa::fastvector<T*>& destination
  )
  {
    if (!moho::ren_ParallelCull || moho::CUserWorkerPool::ConfiguredWorkerCount() == 0u) {
      return false;
    }

    std::vector<VolumeLeafGroup<T>> groups;
    std::size_t items = 0;
    for (moho::SpatialShard<T>* const shard : shards) {
      if (shard != nullptr) {
        GatherVolumeLeafGroups(shard, type, volume, groups, items);
      }
    }
    moho::SpatialShardData<T>* const rootLeaf = &rootData;
    groups.push_back(VolumeLeafGroup<T>{&rootLeaf, 1});

    if (
      groups.size() < kParallelCullMinGroups ||
      (ren_ParallelCullMinItems > 0 && items < static_cast<std::size_t>(ren_ParallelCullMinItems))
    ) {
      for (const VolumeLeafGroup<T>& group : groups) {
        for (std::int32_t index = 0; index < group.mCount; ++index) {
          moho::SpatialShardData<T>& leaf = *group.mLeaves[index];
          if (!VolumeLeafPasses(leaf, type, volume)) {
            continue;
          }
          if (VolumeLeafNeedsRefresh(leaf)) {
            leaf.RecalculateBounds();
          }
          CollectLeafVolumeCandidates(fadePlane, supportSelector, leaf, type, volume, destination);
        }
      }
      return true;
    }

    // Each worker refreshes its own leaves' bounds before collecting from them; the owner shards,
    // which several leaves share, are brought up to date afterwards in leaf order. Every owner
    // ends with the bounds its last refresh computes from its final children - the same final
    // state the interleaved serial refreshes leave.
    const std::unique_ptr<scfa::fastvector<T*>[]> parts(new scfa::fastvector<T*>[groups.size()]);
    std::vector<std::uint32_t> refreshedMasks(groups.size(), 0u);
    moho::CUserWorkerPool::Get().ParallelFor(groups.size(), 1u, [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t g = begin; g < end; ++g) {
        const VolumeLeafGroup<T>& group = groups[g];
        for (std::int32_t index = 0; index < group.mCount; ++index) {
          moho::SpatialShardData<T>& leaf = *group.mLeaves[index];
          if (!VolumeLeafPasses(leaf, type, volume)) {
            continue;
          }
          if (VolumeLeafNeedsRefresh(leaf)) {
            leaf.RecalculateOwnBounds();
            refreshedMasks[g] |= 1u << index;
          }
          CollectLeafVolumeCandidates(fadePlane, supportSelector, leaf, type, volume, parts[g]);
        }
      }
    });

    for (std::size_t g = 0; g < groups.size(); ++g) {
      for (std::int32_t index = 0; index < groups[g].mCount; ++index) {
        if ((refreshedMasks[g] & (1u << index)) != 0u && groups[g].mLeaves[index]->mShard != nullptr) {
          groups[g].mLeaves[index]->mShard->RecalculateBounds();
        }
      }
    }

    for (std::size_t g = 0; g < groups.size(); ++g) {
      for (T* const item : parts[g]) {
        destination.push_back(item);
      }
    }
    return true;
  }

  /**
   * Walks shard children by x/z cell index until it reaches one leaf-data lane.
   */
  template <class T>
  [[nodiscard]] moho::SpatialShardData<T>* ResolveSpatialLeafDataForPoint(
    moho::SpatialShard<T>* shard,
    const float worldZ,
    const float worldX
  )
  {
    for (;;) {
      const std::int32_t level = shard->mLevel;
      const float cellSize = static_cast<float>(kSpatialShardCellSizeByLevel[level]);
      const std::int32_t laneX =
        static_cast<std::int32_t>((worldX - static_cast<float>(shard->mAreaRect.x0)) / cellSize);
      const std::int32_t laneZ =
        static_cast<std::int32_t>((worldZ - static_cast<float>(shard->mAreaRect.z0)) / cellSize);
      const std::int32_t laneIndex = laneX + kSpatialShardGridDimension * laneZ;

      if (level <= 0) {
        return shard->mData[laneIndex];
      }

      shard = shard->mShards[laneIndex];
    }
  }

  /**
   * Resolves one world position to leaf shard-data lane; falls back to inline root shard-data lane when position is
   * outside shard-grid coverage.
   */
  template <class T>
  [[nodiscard]] moho::SpatialShardData<T>* ResolveSpatialLeafDataFromStoragePoint(
    const moho::math::Vector3f& point,
    moho::SpatialDB<T>& storage
  )
  {
    const std::int32_t coarseX = static_cast<std::int32_t>(std::floor(point.x * 0.0625f));
    const std::int32_t coarseZ = static_cast<std::int32_t>(std::floor(point.z * 0.0625f));
    if (coarseX < 0 || coarseZ < 0 || coarseX >= storage.mShardWidth || coarseZ >= storage.mShardHeight) {
      return &storage.mShardData;
    }

    const float shardCellSize = static_cast<float>(kSpatialShardCellSizeByLevel[storage.mShardLevel]);
    const std::int32_t shardX = static_cast<std::int32_t>(point.x / shardCellSize);
    const std::int32_t shardZ = static_cast<std::int32_t>(point.z / shardCellSize);
    const std::int32_t topIndex = shardX + kSpatialShardGridDimension * shardZ;
    return ResolveSpatialLeafDataForPoint(storage.mShards[topIndex], point.z, point.x);
  }
} // namespace

namespace moho
{
  /**
   * Initializes one spatial shard node and recursively allocates either child
   * shards (non-leaf levels) or 16 leaf-data lanes.
   */
  template <class T>
  SpatialShard<T>::SpatialShard(
    const std::int32_t level,
    SpatialShard<T>* const parent,
    const scfa::Rect2i& areaRect
  )
    : mParent(parent)
    , mAreaRect(areaRect)
    , mLevel(level)
    , mUnitCount(0)
    , mProjectileCount(0)
    , mPropCount(0)
    , mEntityCount(0)
    , mBounds()
    , mShards()
    , mData()
  {
    mBounds.Min.x = FLT_MAX;
    mBounds.Min.y = FLT_MAX;
    mBounds.Min.z = FLT_MAX;
    mBounds.Max.x = -FLT_MAX;
    mBounds.Max.y = -FLT_MAX;
    mBounds.Max.z = -FLT_MAX;

    if (mLevel > 0) {
      const std::int32_t dx = (mAreaRect.x1 - mAreaRect.x0) / kSpatialShardGridDimension;
      const std::int32_t dz = (mAreaRect.z1 - mAreaRect.z0) / kSpatialShardGridDimension;

      mShards.resize(kSpatialShardSlotCount);
      for (std::int32_t index = 0; index < kSpatialShardSlotCount; ++index) {
        const std::int32_t col = index % kSpatialShardGridDimension;
        const std::int32_t row = index / kSpatialShardGridDimension;

        scfa::Rect2i childRect{};
        childRect.x0 = mAreaRect.x0 + dx * col;
        childRect.z0 = mAreaRect.z0 + dz * row;
        childRect.x1 = mAreaRect.x0 + dx * (col + 1);
        childRect.z1 = mAreaRect.z0 + dz * (row + 1);
        mShards[index] = new SpatialShard<T>(mLevel - 1, this, childRect);
      }
      return;
    }

    mData.resize(kSpatialShardSlotCount);
    for (std::int32_t index = 0; index < kSpatialShardSlotCount; ++index) {
      mData[index] = new SpatialShardData<T>(this);
    }
  }

  /**
   * Deletes the 16 owned child shards (or leaf lanes) and clears whichever
   * vector held them; both vectors then free their storage as members.
   */
  template <class T>
  SpatialShard<T>::~SpatialShard()
  {
    if (mLevel > 0) {
      for (std::int32_t index = 0; index < kSpatialShardSlotCount; ++index) {
        delete mShards[index];
      }
      mShards.clear();
    } else {
      for (std::int32_t index = 0; index < kSpatialShardSlotCount; ++index) {
        delete mData[index];
      }
      mData.clear();
    }
  }

  /**
   * Returns true when the shard has no entries for requested type lanes.
   */
  template <class T>
  bool SpatialShard<T>::CountType(
    const EEntityType type
  ) const
  {
    const std::uint32_t typeBits = EntityTypeBits(type);
    if (typeBits != 0u) {
      return ((typeBits & kSpatialEntityTypeUnit) == 0u || mUnitCount <= 0) &&
        ((typeBits & kSpatialEntityTypeProjectile) == 0u || mProjectileCount <= 0) &&
        ((typeBits & kSpatialEntityTypeProp) == 0u || mPropCount <= 0) &&
        ((typeBits & kSpatialEntityTypeEntity) == 0u || mEntityCount <= 0);
    }

    return mUnitCount <= 0 && mProjectileCount <= 0 && mPropCount <= 0 && mEntityCount <= 0;
  }

  /**
   * Decrements the requested entity-lane count on this shard and every parent.
   */
  template <class T>
  void SpatialShard<T>::DecrementCount(
    SpatialShard<T>* shard,
    const EEntityType type
  )
  {
    for (SpatialShard<T>* current = shard; current != nullptr; current = current->mParent) {
      const std::uint32_t typeBits = EntityTypeBits(type);
      if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
        --current->mUnitCount;
      } else if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
        --current->mProjectileCount;
      } else if ((typeBits & kSpatialEntityTypeProp) != 0u) {
        --current->mPropCount;
      } else if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
        --current->mEntityCount;
      }
    }
  }

  /**
   * Rebuilds each shard lane bounds from child shard/data lanes and
   * propagates the update through parent shards.
   */
  template <class T>
  void SpatialShard<T>::RecalculateBounds()
  {
    for (SpatialShard<T>* shard = this; shard != nullptr; shard = shard->mParent) {
      moho::math::AxisAlignedBox3f mergedBounds{};
      mergedBounds.Min.x = FLT_MAX;
      mergedBounds.Min.y = FLT_MAX;
      mergedBounds.Min.z = FLT_MAX;
      mergedBounds.Max.x = -FLT_MAX;
      mergedBounds.Max.y = -FLT_MAX;
      mergedBounds.Max.z = -FLT_MAX;

      for (std::int32_t index = 0; index < 16; ++index) {
        const moho::math::AxisAlignedBox3f* sourceBounds = nullptr;
        if (shard->mLevel <= 0) {
          sourceBounds = &shard->mData[index]->mBounds;
        } else {
          sourceBounds = &shard->mShards[index]->mBounds;
        }

        mergedBounds.Min.x = std::min(mergedBounds.Min.x, sourceBounds->Min.x);
        mergedBounds.Min.y = std::min(mergedBounds.Min.y, sourceBounds->Min.y);
        mergedBounds.Min.z = std::min(mergedBounds.Min.z, sourceBounds->Min.z);
        mergedBounds.Max.x = std::max(mergedBounds.Max.x, sourceBounds->Max.x);
        mergedBounds.Max.y = std::max(mergedBounds.Max.y, sourceBounds->Max.y);
        mergedBounds.Max.z = std::max(mergedBounds.Max.z, sourceBounds->Max.z);
      }

      shard->mBounds = mergedBounds;
    }
  }

  /**
   * Returns true when leaf map lanes have no entries for requested type lanes.
   */
  template <class T>
  bool SpatialShardData<T>::HasType(
    const SpatialShardData<T>* const data,
    const EEntityType type
  )
  {
    const std::uint32_t typeBits = EntityTypeBits(type);
    if (typeBits != 0u) {
      return ((typeBits & kSpatialEntityTypeUnit) == 0u || data->mMapUnits.empty()) &&
        ((typeBits & kSpatialEntityTypeProjectile) == 0u || data->mMapProjectiles.empty()) &&
        ((typeBits & kSpatialEntityTypeProp) == 0u || data->mMapProps.empty()) &&
        ((typeBits & kSpatialEntityTypeEntity) == 0u || data->mMapEntities.empty());
    }

    return data->mMapUnits.empty() && data->mMapProjectiles.empty() && data->mMapProps.empty() &&
      data->mMapEntities.empty();
  }

  /**
   * Names the owning shard, zeroes the unnamed header and the staleness counter, and seeds the bounds inverted. The
   * four maps construct their own heads (self-linked, size zero).
   */
  template <class T>
  SpatialShardData<T>::SpatialShardData(
    SpatialShard<T>* const ownerShard
  )
    : mShard(ownerShard)
    , mTimeSinceRecalc(0)
    , mBounds()
    , mMapUnits()
    , mMapProjectiles()
    , mMapProps()
    , mMapEntities()
  {
    mBounds.Min.x = FLT_MAX;
    mBounds.Min.y = FLT_MAX;
    mBounds.Min.z = FLT_MAX;
    mBounds.Max.x = -FLT_MAX;
    mBounds.Max.y = -FLT_MAX;
    mBounds.Max.z = -FLT_MAX;
  }

  template <class T>
  SpatialShardData<T>::~SpatialShardData() = default;

  /**
   * Added in our engine implementation: the leaf half of `RecalculateBounds`
   * (below).
   */
  template <class T>
  void SpatialShardData<T>::RecalculateOwnBounds()
  {
    moho::math::AxisAlignedBox3f mergedBounds{};
    mergedBounds.Min.x = FLT_MAX;
    mergedBounds.Min.y = FLT_MAX;
    mergedBounds.Min.z = FLT_MAX;
    mergedBounds.Max.x = -FLT_MAX;
    mergedBounds.Max.y = -FLT_MAX;
    mergedBounds.Max.z = -FLT_MAX;

    const auto accumulateTreeBounds = [&mergedBounds](const SpatialMap<T>& map) {
      for (const SpatialEntry<T>& entry : map) {
        const moho::math::AxisAlignedBox3f& entryBox = entry.mBox;
        mergedBounds.Min.x = std::min(mergedBounds.Min.x, entryBox.Min.x);
        mergedBounds.Min.y = std::min(mergedBounds.Min.y, entryBox.Min.y);
        mergedBounds.Min.z = std::min(mergedBounds.Min.z, entryBox.Min.z);
        mergedBounds.Max.x = std::max(mergedBounds.Max.x, entryBox.Max.x);
        mergedBounds.Max.y = std::max(mergedBounds.Max.y, entryBox.Max.y);
        mergedBounds.Max.z = std::max(mergedBounds.Max.z, entryBox.Max.z);
      }
    };

    accumulateTreeBounds(mMapUnits);
    accumulateTreeBounds(mMapProjectiles);
    accumulateTreeBounds(mMapProps);
    accumulateTreeBounds(mMapEntities);

    mBounds = mergedBounds;
    mTimeSinceRecalc = 0;
  }

  /**
   * Rebuilds aggregate bounds from all leaf-map lanes, then propagates shard
   * bounds through the owning shard chain.
   */
  template <class T>
  void SpatialShardData<T>::RecalculateBounds()
  {
    // The owner shard reads this leaf's new bounds; the refresh counter is not part of that.
    RecalculateOwnBounds();
    if (mShard != nullptr) {
      mShard->RecalculateBounds();
    }
  }

  /**
   * Erases one entry from the map its routing mask selects and updates shard
   * counts up the owner chain.
   */
  template <class T>
  void SpatialShardData<T>::RemoveNode(
    const iterator node
  )
  {
    ++mTimeSinceRecalc;
    const EEntityType type = static_cast<EEntityType>(node->mEntityType);

    const std::uint32_t typeBits = EntityTypeBits(type);
    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      mMapUnits.erase(node);
    } else if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      mMapProjectiles.erase(node);
    } else if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      mMapProps.erase(node);
    } else {
      mMapEntities.erase(node);
    }

    if (mShard != nullptr) {
      SpatialShard<T>::DecrementCount(mShard, type);
    }
  }

  /**
   * Inserts one entry into the map its routing mask selects, widens this lane's bounds by the entry's box, stores this
   * lane into the entry through the new iterator, and propagates the bounds and the type count up the shard chain.
   */
  template <class T>
  typename SpatialShardData<T>::iterator SpatialShardData<T>::Insert(
    const SpatialEntry<T>& entry
  )
  {
    iterator inserted;
    const std::uint32_t typeBits = entry.mEntityType;
    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      inserted = mMapUnits.insert(entry);
    } else if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      inserted = mMapProjectiles.insert(entry);
    } else if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      inserted = mMapProps.insert(entry);
    } else {
      inserted = mMapEntities.insert(entry);
    }

    mBounds.Min.x = std::min(mBounds.Min.x, entry.mBox.Min.x);
    mBounds.Min.y = std::min(mBounds.Min.y, entry.mBox.Min.y);
    mBounds.Min.z = std::min(mBounds.Min.z, entry.mBox.Min.z);
    mBounds.Max.x = std::max(mBounds.Max.x, entry.mBox.Max.x);
    mBounds.Max.y = std::max(mBounds.Max.y, entry.mBox.Max.y);
    mBounds.Max.z = std::max(mBounds.Max.z, entry.mBox.Max.z);
    ++mTimeSinceRecalc;

    inserted->mShardData = this;

    if (mShard != nullptr) {
      PropagateBoundsToShardChain(mShard, mBounds);
      IncrementShardTypeCountChain(mShard, entry.mEntityType);
    }

    return inserted;
  }

  /**
   * Appends all entity pointers from selected leaf maps to destination.
   */
  template <class T>
  void SpatialShardData<T>::CollectFromData(
    const EEntityType type,
    scfa::fastvector<T*>& destination,
    SpatialShardData<T>* const data
  )
  {
    if (SpatialShardDataHasNoRequestedType(*data, type)) {
      return;
    }

    const std::uint32_t typeBits = EntityTypeBits(type);
    const auto collectAll = [&destination](const SpatialMap<T>& map) {
      CollectEntries(map, destination, [](const moho::math::AxisAlignedBox3f&) {
        return true;
      });
    };

    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      collectAll(data->mMapUnits);
    }

    if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      collectAll(data->mMapProjectiles);
    }

    if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      collectAll(data->mMapProps);
    }

    if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
      collectAll(data->mMapEntities);
    }
  }

  /**
   * Recursively walks shard children (or leaf shard-data lanes at level 0)
   * and appends all entities matching `type`.
   */
  template <class T>
  void SpatialShardData<T>::Collect(
    SpatialShard<T>* const shard,
    const EEntityType type,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type)) {
      return;
    }

    for (std::int32_t index = 0; index < 16; ++index) {
      if (shard->mLevel <= 0) {
        CollectFromData(type, destination, shard->mData[index]);
      } else {
        Collect(shard->mShards[index], type, destination);
      }
    }
  }

  /**
   * Recursively collects selected entities that intersect one AABB query.
   */
  template <class T>
  void SpatialShardData<T>::CollectInBox(
    SpatialShard<T>* const shard,
    const EEntityType type,
    const moho::math::AxisAlignedBox3f& bounds,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type) || !bounds.TestIntersection(shard->mBounds)) {
      return;
    }

    for (std::int32_t index = 0; index < 16; ++index) {
      if (shard->mLevel <= 0) {
        shard->mData[index]->CollectInBoxFromData(bounds, type, destination);
      } else {
        CollectInBox(shard->mShards[index], type, bounds, destination);
      }
    }
  }

  /**
   * Collects entities from this leaf-data lane that intersect one AABB query.
   */
  template <class T>
  void SpatialShardData<T>::CollectInBoxFromData(
    const moho::math::AxisAlignedBox3f& bounds,
    const EEntityType type,
    scfa::fastvector<T*>& destination
  )
  {
    CollectInBoxFromLeafData(bounds, *this, type, destination);
  }

  /**
   * Recursively collects selected entities that intersect one convex volume.
   */
  template <class T>
  void SpatialShardData<T>::CollectInVolume(
    SpatialShard<T>* const shard,
    const EEntityType type,
    CGeomSolid3* const volume,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type) || !volume->Intersects(shard->mBounds)) {
      return;
    }

    for (std::int32_t index = 0; index < 16; ++index) {
      if (shard->mLevel <= 0) {
        shard->mData[index]->CollectInVolumeFromData(destination, type, volume);
      } else {
        CollectInVolume(shard->mShards[index], type, volume, destination);
      }
    }
  }

  /**
   * Collects entities from this leaf-data lane that intersect one convex
   * volume query.
   */
  template <class T>
  void SpatialShardData<T>::CollectInVolumeFromData(
    scfa::fastvector<T*>& destination,
    const EEntityType type,
    CGeomSolid3* const volume
  )
  {
    if (volume == nullptr) {
      return;
    }

    if (SpatialShardDataHasNoRequestedType(*this, type) || !IntersectsShardVolumeBounds(*volume, mBounds)) {
      return;
    }

    CollectInVolumeFromLeafData(destination, *this, type, *volume);
  }

  /**
   * Sphere-collect leaf variant. Mirrors `CollectInVolumeFromData` but uses a bounding sphere as the culling primitive.
   */
  template <class T>
  bool SpatialShardData<T>::CollectInSphereFromData(
    const EEntityType type,
    const SphereBoundsProbe& probe,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardDataHasNoRequestedType(*this, type)) {
      return true;
    }

    if (!SphereIntersectsAabb(mBounds, probe)) {
      return false;
    }

    if (mTimeSinceRecalc > 500) {
      RecalculateBounds();
    }

    const bool dataBoundsContained = SphereContainsAabbDiagonal(probe, mBounds);
    const std::uint32_t typeBits = EntityTypeBits(type);

    const auto includeIfRelevant = [&probe, dataBoundsContained](const moho::math::AxisAlignedBox3f& nodeBox) {
      return dataBoundsContained || SphereIntersectsAabb(nodeBox, probe);
    };

    if ((typeBits & kSpatialEntityTypeUnit) != 0u) {
      CollectEntries(mMapUnits, destination, includeIfRelevant);
    }

    if ((typeBits & kSpatialEntityTypeProjectile) != 0u) {
      CollectEntries(mMapProjectiles, destination, includeIfRelevant);
    }

    if ((typeBits & kSpatialEntityTypeProp) != 0u) {
      CollectEntries(mMapProps, destination, includeIfRelevant);
    }

    if ((typeBits & kSpatialEntityTypeEntity) != 0u) {
      CollectEntries(mMapEntities, destination, includeIfRelevant);
    }

    return dataBoundsContained;
  }

  /**
   * Sphere variant of the recursive `CollectInBox` / `CollectInVolume` walker. Early-outs when the shard has no
   * entities of the requested type or when the sphere does not touch the shard's bounds.
   */
  template <class T>
  bool SpatialShardData<T>::CollectInSphere(
    SpatialShard<T>* const shard,
    const EEntityType type,
    const SphereBoundsProbe& probe,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type)) {
      return true;
    }

    if (!SphereIntersectsAabb(shard->mBounds, probe)) {
      return false;
    }

    bool result = false;
    for (std::int32_t index = 0; index < 16; ++index) {
      if (shard->mLevel <= 0) {
        result = shard->mData[index]->CollectInSphereFromData(type, probe, destination);
      } else {
        result = CollectInSphere(shard->mShards[index], type, probe, destination);
      }
    }
    return result;
  }

  /**
   * Collects matching entities from one leaf shard-data lane using view-volume
   * culling plus per-node fade threshold early-out.
   */
  template <class T>
  void SpatialShardData<T>::FindInVolumeFromData(
    const Vector4f& fadePlane,
    const moho::math::Vector3f& supportSelector,
    SpatialShardData<T>* const data,
    const EEntityType type,
    CGeomSolid3* const volume,
    scfa::fastvector<T*>& destination
  )
  {
    if (PrepareVolumeLeaf(*data, type, *volume)) {
      CollectLeafVolumeCandidates(fadePlane, supportSelector, *data, type, *volume, destination);
    }
  }

  /**
   * Recursively collects entities intersecting one query volume while passing
   * view/fade cull inputs into leaf shard-data filtering.
   */
  template <class T>
  void SpatialShardData<T>::FindInVolume(
    SpatialShard<T>* const shard,
    const EEntityType type,
    CGeomSolid3* const volume,
    const moho::math::Vector3f& supportSelector,
    const Vector4f& fadePlane,
    scfa::fastvector<T*>& destination
  )
  {
    if (SpatialShardHasNoRequestedType(*shard, type) || !volume->Intersects(shard->mBounds)) {
      return;
    }

    for (std::int32_t index = 0; index < 16; ++index) {
      if (shard->mLevel <= 0) {
        FindInVolumeFromData(fadePlane, supportSelector, shard->mData[index], type, volume, destination);
      } else {
        FindInVolume(shard->mShards[index], type, volume, supportSelector, fadePlane, destination);
      }
    }
  }

  /**
   * Member construction -- the shard vector empty, the root lane with no owning shard, the extents zero, the overflow
   * map's head -- then a `clear()` of the shard vector, as the body does.
   */
  template <class T>
  SpatialDB<T>::SpatialDB()
    : mShards()
    , mShardData(nullptr)
    , mMapWidth(0)
    , mMapHeight(0)
    , mShardWidth(0)
    , mShardHeight(0)
    , mShardLevel(0)
    , mMapTree()
  {
    mShards.clear();
  }

  /**
   * On an extent change, records the new extents, deletes the old top-level shards, and -- for a non-empty map -- picks
   * the shard level from the larger extent and builds the 4x4 top level.
   */
  template <class T>
  void SpatialDB<T>::ResizeForMap(
    const std::int32_t width,
    const std::int32_t height
  )
  {
    if (width == mMapWidth && height == mMapHeight) {
      return;
    }

    mMapWidth = width;
    mShardWidth = width / kSpatialShardSlotCount;
    mShardHeight = height / kSpatialShardSlotCount;
    mMapHeight = height;

    for (SpatialShard<T>* const shard : mShards) {
      if (shard != nullptr) {
        delete shard;
      }
    }
    mShards.clear();

    if (mMapWidth <= 0 || mMapHeight <= 0) {
      return;
    }

    const std::int32_t dominantExtent = std::max(mMapWidth, mMapHeight);
    if (dominantExtent <= kSpatialShardLevelSmallThreshold) {
      mShardLevel = kSpatialShardLevelSmall;
    } else if (dominantExtent <= kSpatialShardLevelMediumThreshold) {
      mShardLevel = kSpatialShardLevelMedium;
    } else {
      mShardLevel = kSpatialShardLevelLarge;
    }

    const std::int32_t shardSize = kSpatialShardCellSizeByLevel[mShardLevel];
    mShards.resize(kSpatialShardSlotCount);
    for (std::int32_t index = 0; index < kSpatialShardSlotCount; ++index) {
      const std::int32_t col = index % kSpatialShardGridDimension;
      const std::int32_t row = index / kSpatialShardGridDimension;

      scfa::Rect2i cellRect{};
      cellRect.x0 = shardSize * col;
      cellRect.z0 = shardSize * row;
      cellRect.x1 = shardSize * (col + 1);
      cellRect.z1 = shardSize * (row + 1);

      if (cellRect.x1 <= mMapWidth && cellRect.z1 <= mMapHeight) {
        mShards[index] = new SpatialShard<T>(mShardLevel - 1, nullptr, cellRect);
      } else {
        mShards[index] = nullptr;
      }
    }
  }

  /**
   * Deletes the top-level shards and clears the vector; the overflow map,
   * the root lane and the vector's storage then go as members.
   */
  template <class T>
  SpatialDB<T>::~SpatialDB()
  {
    for (SpatialShard<T>* const shard : mShards) {
      if (shard != nullptr) {
        delete shard;
      }
    }
    mShards.clear();
  }

  /**
   * Drops any previous registration, then records the database and inserts a fresh entry -- routing mask, owner, no
   * leaf lane, no cutoff -- into its overflow map at `end()`.
   */
  template <class T>
  void SpatialDBEntry<T>::Register(
    SpatialDB<T>* const db,
    T* const owner,
    const std::int32_t routingMask
  )
  {
    if (mDb != nullptr) {
      Unregister();
    }

    SpatialEntry<T> entry;
    entry.mEntityType = static_cast<std::uint32_t>(routingMask);
    entry.mShardData = nullptr;
    entry.mFadeOut = 0.0f;
    entry.mOwner = owner;

    mDb = db;
    mNode = db->mMapTree.insert(db->mMapTree.end(), entry);
  }

  /**
   * Re-inserts this entry under a new dissolve cutoff -- the cutoff is the map's sort key, so the entry is taken out
   * and put back in order, into its leaf lane when it has one and at the overflow map's `end()` when it does not.
   */
  template <class T>
  void SpatialDBEntry<T>::UpdateDissolveCutoff(
    const float cutoff
  )
  {
    SpatialEntry<T> entry = *mNode;
    entry.mFadeOut = cutoff;

    if (SpatialShardData<T>* const data = mNode->mShardData; data != nullptr) {
      data->RemoveNode(mNode);
      mNode = data->Insert(entry);
    } else {
      mDb->mMapTree.erase(mNode);
      mNode = mDb->mMapTree.insert(mDb->mMapTree.end(), entry);
    }
  }

  /**
   * Publishes the owner's new world box into its entry. An entry still in the overflow map, or one whose box moved to
   * another 16-unit cell, is taken out and re-inserted into the leaf lane under its box's minimum corner.
   */
  template <class T>
  void SpatialDBEntry<T>::UpdateBounds(
    const moho::math::AxisAlignedBox3f& bounds
  )
  {
    const bool requiresRelink = mNode->mShardData != nullptr ? HasSpatialCellChanged(mNode->mBox, bounds) : true;
    mNode->mBox = bounds;

    if (requiresRelink) {
      const SpatialEntry<T> entry = *mNode;
      if (entry.mShardData != nullptr) {
        entry.mShardData->RemoveNode(mNode);
      } else {
        mDb->mMapTree.erase(mNode);
      }

      mNode = ResolveSpatialLeafDataFromStoragePoint(bounds.Min, *mDb)->Insert(entry);
      return;
    }

    SpatialShardData<T>* const data = mNode->mShardData;
    data->mBounds.Min.x = std::min(data->mBounds.Min.x, bounds.Min.x);
    data->mBounds.Min.y = std::min(data->mBounds.Min.y, bounds.Min.y);
    data->mBounds.Min.z = std::min(data->mBounds.Min.z, bounds.Min.z);
    data->mBounds.Max.x = std::max(data->mBounds.Max.x, bounds.Max.x);
    data->mBounds.Max.y = std::max(data->mBounds.Max.y, bounds.Max.y);
    data->mBounds.Max.z = std::max(data->mBounds.Max.z, bounds.Max.z);

    if (data->mShard != nullptr) {
      PropagateBoundsToShardChain(data->mShard, data->mBounds);
    }
    ++data->mTimeSinceRecalc;
  }

  /**
   * Erases this entry from the leaf lane holding it (counts and all) or from the overflow map, and clears `mDb`.
   * `mNode` is left as it was; nothing reads it again before the next `Register`.
   */
  template <class T>
  void SpatialDBEntry<T>::Unregister()
  {
    if (SpatialShardData<T>* const data = mNode->mShardData; data != nullptr) {
      data->RemoveNode(mNode);
    } else {
      mDb->mMapTree.erase(mNode);
    }
    mDb = nullptr;
  }

  /**
   * Walks all shard lanes in one mesh-instance view, collects node owners whose
   * AABBs intersect `bounds`, then appends matches from inline root shard data.
   */
  template <class T>
  std::int32_t CollectShardsInBoxIntoDestination(
    const moho::math::AxisAlignedBox3f& bounds,
    scfa::fastvector<T*>& destination,
    moho::SpatialDB<T>& db,
    const EEntityType type
  )
  {
    for (SpatialShard<T>* const shard : db.mShards) {
      if (shard != nullptr) {
        SpatialShardData<T>::CollectInBox(shard, type, bounds, destination);
      }
    }

    db.mShardData.CollectInBoxFromData(bounds, type, destination);
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * Helper lane (no canonical address). Walks all shard lanes in one mesh-instance view, collects node owners that
   * intersect `volume`, then appends matches from inline root shard data.
   */
  template <class T>
  [[nodiscard]] std::int32_t CollectShardsInVolumeIntoDestination(
    CGeomSolid3* const volume,
    scfa::fastvector<T*>& destination,
    moho::SpatialDB<T>& db,
    const EEntityType type
  )
  {
    for (SpatialShard<T>* const shard : db.mShards) {
      if (shard != nullptr) {
        SpatialShardData<T>::CollectInVolume(shard, type, volume, destination);
      }
    }

    db.mShardData.CollectInVolumeFromData(destination, type, volume);
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * Helper lane shared by `SpatialDB<T>::CollectInSphere`. Walks all child shards in one mesh-instance view,
   * sphere-collecting node owners that touch the bounding sphere into `destination`.
   */
  template <class T>
  std::int32_t CollectShardsInSphereIntoDestination(
    const SphereBoundsProbe& probe,
    scfa::fastvector<T*>& destination,
    moho::SpatialDB<T>& db,
    const EEntityType type
  )
  {
    for (SpatialShard<T>* const shard : db.mShards) {
      if (shard != nullptr) {
        (void)SpatialShardData<T>::CollectInSphere(shard, type, probe, destination);
      }
    }

    (void)db.mShardData.CollectInSphereFromData(type, probe, destination);
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * Collects requested entity lanes from shard hierarchy, inline root
   * shard-data lane, and every owner in the overflow map.
   */
  template <class T>
  std::int32_t SpatialDB<T>::Collect(
    scfa::fastvector<T*>& destination,
    const EEntityType type
  )
  {
    for (SpatialShard<T>* const shard : mShards) {
      if (shard != nullptr) {
        SpatialShardData<T>::Collect(shard, type, destination);
      }
    }

    SpatialShardData<T>::CollectFromData(type, destination, &mShardData);
    for (const SpatialEntry<T>& entry : mMapTree) {
      destination.push_back(entry.mOwner);
    }
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * Walks all child shard pointers, collects unit entities intersecting
   * `bounds`, then collects from the inline root shard-data lane.
   */
  template <class T>
  std::int32_t SpatialDB<T>::CollectInBox(
    scfa::fastvector<T*>& destination,
    const moho::math::AxisAlignedBox3f& bounds
  )
  {
    constexpr EEntityType kUnitType = static_cast<EEntityType>(kSpatialEntityTypeUnit);
    return CollectShardsInBoxIntoDestination(bounds, destination, *this, kUnitType);
  }

  /**
   * Walks all child shard pointers, sphere-collecting matching entity owners that touch the bounding sphere into
   * `destination`, then collects from the inline root shard-data lane.
   */
  template <class T>
  std::int32_t SpatialDB<T>::CollectInSphere(
    scfa::fastvector<T*>& destination,
    const EEntityType type,
    const SphereBoundsProbe& probe
  )
  {
    return CollectShardsInSphereIntoDestination(probe, destination, *this, type);
  }

  /**
   * Walks all child shard pointers, collects matching entities intersecting
   * `volume`, then collects from the inline root shard-data lane.
   */
  template <class T>
  std::int32_t SpatialDB<T>::CollectInVolume(
    scfa::fastvector<T*>& destination,
    const EEntityType type,
    CGeomSolid3* const volume
  )
  {
    return CollectShardsInVolumeIntoDestination(volume, destination, *this, type);
  }

  /**
   * Collects all render-relevant entity lanes (unit/prop/projectile/entity)
   * intersecting `volume` with fade-threshold cull inputs.
   */
  template <class T>
  std::int32_t SpatialDB<T>::CollectAllInVolume(
    scfa::fastvector<T*>& destination,
    CGeomSolid3* const volume,
    const moho::math::Vector3f& supportSelector,
    const Vector4f& fadePlane
  )
  {
    constexpr EEntityType kAllRenderableTypes = static_cast<EEntityType>(
      kSpatialEntityTypeUnit | kSpatialEntityTypeProjectile | kSpatialEntityTypeProp | kSpatialEntityTypeEntity
    );

    if (
      CollectInVolumeParallel(
        mShards, mShardData, kAllRenderableTypes, *volume, supportSelector, fadePlane, destination
      )
    ) {
      return static_cast<std::int32_t>(destination.size());
    }

    for (SpatialShard<T>* const shard : mShards) {
      if (shard != nullptr) {
        SpatialShardData<T>::FindInVolume(shard, kAllRenderableTypes, volume, supportSelector, fadePlane, destination);
      }
    }

    SpatialShardData<T>::FindInVolumeFromData(
      fadePlane, supportSelector, &mShardData, kAllRenderableTypes, volume, destination
    );
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * Collects entities intersecting camera view/fade lanes from child shards
   * and inline root shard-data lane.
   */
  template <class T>
  std::int32_t SpatialDB<T>::CollectInView(
    GeomCamera3* const camera,
    scfa::fastvector<T*>& destination,
    const EEntityType type
  )
  {
    if (
      CollectInVolumeParallel(
        mShards, mShardData, type, camera->solid2, BuildViewSupportSelector(*camera), camera->viewport.r[1], destination
      )
    ) {
      return static_cast<std::int32_t>(destination.size());
    }

    for (SpatialShard<T>* const shard : mShards) {
      if (shard != nullptr) {
        CollectInViewFromShard(camera, destination, shard, type);
      }
    }

    CollectInViewFromLeafData(destination, &mShardData, camera, type);
    return static_cast<std::int32_t>(destination.size());
  }

  /**
   * MSVC emits one out-of-line body per (template, element type),
   * pointer-only-differing pairs onto one address apiece, which is why the
   * export names only one of them.
   */
  class WaveGenerator;
  class ShoreCell;
  class CWldTerrainDecal;

  template struct SpatialDB<MeshInstance>;
  template struct SpatialDB<UserEntity>;
  template struct SpatialDB<WaveGenerator>;
  template struct SpatialDB<ShoreCell>;
  template struct SpatialDB<CWldTerrainDecal>;
  template struct SpatialDBEntry<MeshInstance>;
  template struct SpatialDBEntry<UserEntity>;
  template struct SpatialDBEntry<WaveGenerator>;
  template struct SpatialDBEntry<ShoreCell>;
  template struct SpatialDBEntry<CWldTerrainDecal>;
} // namespace moho
