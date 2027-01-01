// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/AxisAlignedBox3.h"
#include "platform/PlatformDefines.h"

namespace moho
{
  class CColPrimitiveBase;
  class CollisionShapeBase;
  struct EntityOccupationManager;

  /**
   * One rectangle of 4x4 collision cells, as `func_AABoxToRect` quantizes an
   * AABB. RTTI: `moho::CollisionDBRect`, the innermost base of every entity's
   * `CollisionShape<Entity>` subobject.
   */
  struct CollisionDBRect
  {
    std::uint16_t mStartX;
    std::uint16_t mStartZ;
    std::uint16_t mWidth;
    std::uint16_t mHeight;

    /**
     * Returns `true` when any collision-rect lane differs from `other`.
     */
    [[nodiscard]] bool NotEqual(const CollisionDBRect& other) const noexcept;
  };

  /**
   * One pooled bucket-chain node of `EntityOccupationManager`: a shape is
   * linked into every bucket its rect covers, one node per cell.
   */
  struct EntityCollisionCellNode
  {
    EntityCollisionCellNode* next;
    CollisionShapeBase* owner;
  };

  /**
   * Its rect is the set of grid buckets the shape is currently linked into.
   *
   * `mMarked` is the gather flag the occupancy queries set while collecting and
   * clear afterwards (byte `cmp`/`mov`); `mBucketFlags` carries the
   * `EEntityType` bits that choose the bucket array (0x100 units, 0x200 props,
   * 0xC00 entities/projectiles) and filter queries.
   */
  class CollisionShapeBase : public CollisionDBRect
  {
  public:
    /**
     * Empty rect, not yet linked. Inlined into every `Entity` constructor
     * (...), which is where the grid comes from.
     */
    CollisionShapeBase(
      EntityOccupationManager* const grid,
      const std::uint32_t bucketFlags
    ) noexcept
      : CollisionDBRect{0u, 0u, 0u, 0u}
      , mSpatialGrid(grid)
      , mMarked(0u)
      , mBucketFlags(bucketFlags)
    {}

    /**
     * Unlinks the shape from every bucket it covers; `~Entity` reaches `Remove`
     * through this, after `~CTask` and the dirty-list unlink.
     */
    ~CollisionShapeBase();

    CollisionShapeBase(const CollisionShapeBase&) = delete;
    CollisionShapeBase& operator=(const CollisionShapeBase&) = delete;

    /**
     * Grows the node pool to `mWidth * mHeight` free nodes, then links one node
     * into each covered bucket, row by row.
     */
    void Add();

    /**
     * Unlinks this shape's node from each covered bucket, row by row.
     */
    void Remove();

    /**
     * Quantizes `bounds` and, when the rect changed, relinks under the new one.
     */
    void UpdateRect(const moho::math::AxisAlignedBox3f& bounds);

    /**
     * Same, from `primitive->GetBoundingBox()`; a null primitive means the
     * empty rect, which unlinks the shape everywhere.
     */
    void UpdateRect(const CColPrimitiveBase* primitive);

    /**
     * Added in our engine implementation (`sim_ParallelCoords`): a bucket relink held back for
     * the owner thread. While a thread has a slot set (`SetDeferredRelinkSlot`), `UpdateRect`
     * stores the rect it would relink to there and leaves the shared buckets alone;
     * `ApplyDeferredRelink` does the relink later, with the same changed-rect test.
     */
    struct DeferredRelink
    {
      CollisionShapeBase* shape = nullptr;
      CollisionDBRect rect{};
    };

    static void SetDeferredRelinkSlot(DeferredRelink* slot) noexcept;

    static void ApplyDeferredRelink(
      const DeferredRelink& relink
    )
    {
      if (relink.shape != nullptr) {
        relink.shape->RelinkTo(relink.rect);
      }
    }

#if SCFA_ARCH_64BIT // sim_GridUnitCells
    /**
     * Added in our engine implementation: the unit's place in `CUnitCells`, kNoPlace outside it.
     */
    static constexpr std::uint32_t kNoPlace = 0xFFFFFFu;
    [[nodiscard]] std::uint32_t Place() const noexcept
    {
      return (static_cast<std::uint32_t>(mPlaceHigh) << 16u) | mPlaceLow;
    }
    void SetPlace(
      const std::uint32_t place
    ) noexcept
    {
      mPlaceHigh = static_cast<std::uint8_t>(place >> 16u);
      mPlaceLow = static_cast<std::uint16_t>(place);
    }
#endif

  public:
    std::uint8_t mMarked;
#if SCFA_ARCH_64BIT                  // sim_GridUnitCells
    std::uint8_t mPlaceHigh = 0xFFu; // in three bytes that were empty
    std::uint16_t mPlaceLow = 0xFFFFu;
#endif
    std::uint32_t mBucketFlags;
    EntityOccupationManager* mSpatialGrid;

  private:
    void RelinkTo(const CollisionDBRect& rect);
  };

  /**
   * A collision shape owned by a `T`. The bucket nodes store
   * `CollisionShapeBase*`; every gather steps back to the owner with `GetOwner()`.
   */
  template <class T>
  class CollisionShape : public CollisionShapeBase
  {
  public:
    using CollisionShapeBase::CollisionShapeBase;

    [[nodiscard]] T* GetOwner() noexcept
    {
      return static_cast<T*>(this);
    }

    [[nodiscard]] static T* OwnerOf(
      CollisionShapeBase* const shape
    ) noexcept
    {
      return shape ? static_cast<T*>(static_cast<CollisionShape*>(shape)) : nullptr;
    }
  };
} // namespace moho
