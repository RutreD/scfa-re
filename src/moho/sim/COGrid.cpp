// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/MotionPrepass.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/console/CConCommand.h"
#include "moho/path/PathAhead.h"
#include "moho/math/AxisAlignedBounds.h"
#include "scfa/core/utils/Logging.h"
#include "moho/sim/COGrid.h"

#include <utility>
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <typeinfo>
#include <vector>

#include "legacy/math/X87Math.h"
#include "moho/containers/SCoordsVec2.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/containers/BVIntSet.h"
#include "moho/entity/EntityDb.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/Unit.h"
#include "moho/path/PathTables.h"
#include "moho/math/Box3.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/GridTraversalLine.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "platform/NanSign.h"

namespace
{
  using moho::AdvanceGridTraversalEdge;
  using moho::GetGridTraversalCell;
  using moho::GridTraversalLine;
  using moho::GridTraversalReaches;
  using moho::InitGridTraversalLine;
  using moho::IsGridTraversalBeyondEnd;

  /**
   * One collision cell spans 4 world units, so world -> cell is a shift by 2.
   */
  inline constexpr int kWorldToCollisionCellShift = 2;
} // namespace

/**
 * Initializes grid-walker line state from segment endpoints and step size. Each axis whose end lies before its start is
 * negated so the walk always runs in the increasing direction, and the flip is recorded in that axis' mask.
 */
void moho::InitGridTraversalLine(
  GridTraversalLine& line,
  const std::int32_t step,
  const float xEnd,
  const float xStart,
  const float zStart,
  const float zEnd
) noexcept
{
  {
    line.step = step;

    if (!(xEnd >= xStart)) {
      line.x0 = platform::Minus(xStart);
      line.x1 = platform::Minus(xEnd);
      line.xMask = -step;
    } else {
      line.x0 = xStart;
      line.x1 = xEnd;
      line.xMask = 0;
    }

    std::int32_t zMask = 0;
    if (!(zEnd >= zStart)) {
      line.z0 = platform::Minus(zStart);
      line.z1 = platform::Minus(zEnd);
      zMask = -step;
    } else {
      line.z0 = zStart;
      line.z1 = zEnd;
    }

    line.dx = line.x1 - line.x0;
    line.dz = line.z1 - line.z0;
    line.zMask = zMask;

    const std::int32_t alignMask = -step;
    line.xEdge = fa::FloorToIntX87(line.x0) & alignMask;
    line.zEdge = fa::FloorToIntX87(line.z0) & alignMask;
  }
}

/**
 * Advances one grid-boundary edge (X or Z) based on segment crossing order.
 */
void moho::AdvanceGridTraversalEdge(
  GridTraversalLine& line
) noexcept
{
  const std::int32_t nextXEdge = line.xEdge + line.step;
  const std::int32_t nextZEdge = line.zEdge + line.step;

  const float xMetric = (static_cast<float>(nextXEdge) - line.x1) * line.dz;
  const float zMetric = (static_cast<float>(nextZEdge) - line.z1) * line.dx;
  if (zMetric > xMetric) {
    line.xEdge = nextXEdge;
  } else {
    line.zEdge = nextZEdge;
  }
}

/**
 * Decodes current signed cell coordinates from masked traversal edge state.
 */
void moho::GetGridTraversalCell(
  const GridTraversalLine& line,
  std::int32_t& outX,
  std::int32_t& outZ
) noexcept
{
  outX = line.xEdge ^ line.xMask;
  outZ = line.zEdge ^ line.zMask;
}

/**
 * Returns true once traversal edges move past the segment end coordinates.
 */
bool moho::IsGridTraversalBeyondEnd(
  const GridTraversalLine& line
) noexcept
{
  return static_cast<float>(line.xEdge) > line.x1 || static_cast<float>(line.zEdge) > line.z1;
}

namespace
{
  constexpr std::uint32_t kLineQueryEntitySpanTypeMask = 0x0D00u;
  constexpr float kWorldToOccupancyCellScale = 0.25f;

  /**
   * Added in our engine implementation: per-thread dedup for occupancy gathers run on
   * CSimWorkerPool workers.
   *
   * It sets `CollisionShapeBase::mMarked` on each shape it collects and clears the marks after the
   * walk. Every query is therefore a write to shared shapes, and two gathers running at once would
   * corrupt each other's marks.
   *
   * On a worker, the same walk dedups through this thread-private set instead: same shapes, same
   * order, no shared writes. A generation stamp makes `Begin` O(1), so the table is never cleared
   * between queries.
   */
  class GatherVisitSet
  {
  public:
    void Begin() noexcept
    {
      if (++mStamp == 0u) {
        std::fill(mSlots.begin(), mSlots.end(), Slot{});
        mStamp = 1u;
      }
      mSize = 0u;
    }

    /**
     * True the first time `shape` is seen since `Begin`.
     */
    [[nodiscard]] bool Insert(
      const moho::CollisionShapeBase* const shape
    )
    {
      if ((mSize + 1u) * 2u > mSlots.size()) {
        Grow();
      }
      return Place(shape);
    }

  private:
    struct Slot
    {
      const moho::CollisionShapeBase* shape = nullptr;
      std::uint32_t stamp = 0u;
    };

    [[nodiscard]] bool Place(
      const moho::CollisionShapeBase* const shape
    ) noexcept
    {
      const std::size_t mask = mSlots.size() - 1u;
      // Fibonacci hashing of the pointer; shapes are at least 4-byte aligned.
      std::size_t index = static_cast<std::size_t>((reinterpret_cast<std::uintptr_t>(shape) >> 2) * 2654435761u) & mask;
      for (;;) {
        Slot& slot = mSlots[index];
        if (slot.stamp != mStamp) {
          slot.shape = shape;
          slot.stamp = mStamp;
          ++mSize;
          return true;
        }
        if (slot.shape == shape) {
          return false;
        }
        index = (index + 1u) & mask;
      }
    }

    void Grow()
    {
      std::vector<Slot> previous = std::move(mSlots);
      mSlots.assign(previous.empty() ? 256u : previous.size() * 2u, Slot{});
      mSize = 0u;
      for (const Slot& slot : previous) {
        if (slot.stamp == mStamp) {
          (void)Place(slot.shape);
        }
      }
    }

    std::vector<Slot> mSlots;
    std::uint32_t mStamp = 0u;
    std::size_t mSize = 0u;
  };

  thread_local GatherVisitSet tGatherVisits;

  /**
   * Claims `shape` for the current gather.
   */
  [[nodiscard]] bool ClaimGatherShape(
    moho::CollisionShapeBase* const shape,
    const bool useSharedMarks
  )
  {
    if (useSharedMarks) {
      if (shape->mMarked != 0u) {
        return false;
      }
      shape->mMarked = 1u;
      return true;
    }
    return tGatherVisits.Insert(shape);
  }

  /**
   * Added in our engine implementation: whether the step to come is along an axis whose end is out of reach. The choice
   * of axis then never changes again, and neither edge ever passes its end.
   */
  [[nodiscard]] bool GridTraversalNeverEnds(
    const GridTraversalLine& line
  ) noexcept
  {
    GridTraversalLine next = line;
    AdvanceGridTraversalEdge(next);
    return !GridTraversalReaches(next.xEdge != line.xEdge ? line.x1 : line.z1);
  }

  /**
   * Walks the occupancy grid along a 2-D line between (lineEnd.x, lineStart.z) and (lineStart.x, lineEnd.z), gathering
   * each unmarked `CollisionShapeBase*` it visits into `outSpans`.
   */
  std::int32_t MarchLineAndGatherCollisionSpans(
    moho::EntityOccupationManager& manager,
    scfa::core::FastVectorInline<moho::CollisionShapeBase*>& outSpans,
    const moho::math::Vector3f& lineStart,
    const moho::math::Vector3f& lineEnd
  )
  {
    outSpans.ResetStorageToInline();

    GridTraversalLine line{};
    InitGridTraversalLine(
      line,
      1,
      lineEnd.x * kWorldToOccupancyCellScale,
      lineStart.x * kWorldToOccupancyCellScale,
      lineStart.z * kWorldToOccupancyCellScale,
      lineEnd.z * kWorldToOccupancyCellScale
    );

    moho::EntityCollisionCellNode** const entityBuckets = manager.mEntityBuckets;
    moho::EntityCollisionCellNode** const unitBuckets = manager.mUnitBuckets;

    // Pool workers must not write `mMarked` on shared shapes; see `GatherVisitSet`.
    const bool useSharedMarks = !moho::IsSimWorkerThread();
    if (!useSharedMarks) {
      tGatherVisits.Begin();
    }

    // An entity a script sent to infinity: the walk goes only as far as it can end.
    const bool bothEndsInReach = GridTraversalReaches(line.x1) && GridTraversalReaches(line.z1);
    while (!IsGridTraversalBeyondEnd(line)) {
      std::int32_t cellX = 0;
      std::int32_t cellZ = 0;
      GetGridTraversalCell(line, cellX, cellZ);

      const std::int32_t bucketIndex = manager.mLastIndex & (cellX + (cellZ << manager.mGridWidthShift));
      if (entityBuckets != nullptr) {
        for (moho::EntityCollisionCellNode* node = entityBuckets[bucketIndex]; node != nullptr; node = node->next) {
          moho::CollisionShapeBase* const shape = node->owner;
          if ((shape->mBucketFlags & kLineQueryEntitySpanTypeMask) == 0u || !ClaimGatherShape(shape, useSharedMarks)) {
            continue;
          }

          outSpans.PushBack(shape);
        }
      }

#if SCFA_ARCH_64BIT
      if (manager.mUnitCells.IsOn()) { // sim_GridUnitCells
        if (moho::sim_GridUnitCellsCheck) {
          manager.CheckUnitCell(bucketIndex);
        }
        manager.ForEachUnitShape(bucketIndex, [&](moho::CollisionShapeBase* const shape) {
          if (ClaimGatherShape(shape, useSharedMarks)) {
            outSpans.PushBack(shape);
          }
        });
      } else
#endif
        if (unitBuckets != nullptr) {
        for (moho::EntityCollisionCellNode* node = unitBuckets[bucketIndex]; node != nullptr; node = node->next) {
          moho::CollisionShapeBase* const shape = node->owner;
          if (!ClaimGatherShape(shape, useSharedMarks)) {
            continue;
          }

          outSpans.PushBack(shape);
        }
      }

      if (!bothEndsInReach && GridTraversalNeverEnds(line)) {
        break;
      }
      AdvanceGridTraversalEdge(line);
    }

    const std::int32_t count = static_cast<std::int32_t>(outSpans.end_ - outSpans.start_);
    if (useSharedMarks) {
      for (std::int32_t index = 0; index < count; ++index) {
        outSpans.start_[index]->mMarked = 0u;
      }
    }
    return count;
  }

  /**
   * Here the shapes go into a vector of their own, and the owners into the
   * caller's.
   */
  using GatheredShapes = scfa::core::FastVectorN<moho::CollisionShapeBase*, 20>;

  std::int32_t CopyGatheredOwners(
    const GatheredShapes& shapes,
    scfa::core::FastVectorInline<moho::Entity*>& outEntities
  )
  {
    outEntities.ResetStorageToInline();
    for (moho::CollisionShapeBase* const* shape = shapes.start_; shape != shapes.end_; ++shape) {
      outEntities.PushBack(moho::CollisionShape<moho::Entity>::OwnerOf(*shape));
    }
    return static_cast<std::int32_t>(outEntities.end_ - outEntities.start_);
  }

  /**
   * Runs `MarchLineAndGatherCollisionSpans` on the caller's own vector, then rewrites each `CollisionShapeBase*` in
   * place as its owning `Entity*` (`add reg, -4Ch`, the `CollisionShape<Entity>` base offset).
   */
  std::int32_t GatherUnmarkedEntitiesInLine(
    moho::EntityOccupationManager& manager,
    scfa::core::FastVectorInline<moho::Entity*>& outEntities,
    const moho::math::Vector3f& lineStart,
    const moho::math::Vector3f& lineEnd
  )
  {
    GatheredShapes shapes;
    (void)MarchLineAndGatherCollisionSpans(manager, shapes, lineStart, lineEnd);
    return CopyGatheredOwners(shapes, outEntities);
  }

  using TypeInfo = moho::COGridTypeInfo;

  [[nodiscard]] TypeInfo& GetCOGridTypeInfo() noexcept
  {
    static TypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] std::uint32_t GetCoGridMapWidthMinusOne(
    const moho::Sim* const sim
  ) noexcept
  {
    const moho::CHeightField* const field = sim->mMapData->GetHeightField();
    return static_cast<std::uint32_t>(field->width - 1);
  }

  [[nodiscard]] std::uint32_t GetCoGridMapHeightMinusOne(
    const moho::Sim* const sim
  ) noexcept
  {
    const moho::CHeightField* const field = sim->mMapData->GetHeightField();
    return static_cast<std::uint32_t>(field->height - 1);
  }

  [[nodiscard]] std::uint16_t ClampCollisionCellStartToU16(
    const int value
  ) noexcept
  {
    if (value <= 0) {
      return 0u;
    }
    if (value >= 0xFFFF) {
      return 0xFFFFu;
    }
    return static_cast<std::uint16_t>(value);
  }

  [[nodiscard]] std::uint16_t ClampCollisionCellExtentToU16(
    const int extentCandidate,
    const std::uint16_t startCell
  ) noexcept
  {
    const int maxExtent = 0xFFFF - static_cast<int>(startCell);
    int extent = extentCandidate;
    if (extent >= maxExtent) {
      extent = maxExtent;
    }
    if (extent < 0) {
      extent = 0;
    }
    return static_cast<std::uint16_t>(extent);
  }

} // namespace

namespace moho
{
  COGrid::COGrid(
    Sim* const simArg
  )
    : sim(simArg)
    , mEntityOccupationManager(GetCoGridMapWidthMinusOne(simArg), GetCoGridMapHeightMinusOne(simArg))
    , terrainOccupation(GetCoGridMapWidthMinusOne(simArg), GetCoGridMapHeightMinusOne(simArg))
    , waterOccupation(GetCoGridMapWidthMinusOne(simArg), GetCoGridMapHeightMinusOne(simArg))
    , mOccupation(GetCoGridMapWidthMinusOne(simArg), GetCoGridMapHeightMinusOne(simArg))
  {}

  EntityOccupationManager::EntityOccupationManager(
    const std::uint32_t width,
    const std::uint32_t height
  )
    : mWidth(static_cast<std::int32_t>(width >> 2))
    , mHeight(static_cast<std::int32_t>(height >> 2))
    , mLastIndex(0)
    , mGridWidthShift(
        mWidth > 0 ? static_cast<std::int32_t>(std::bit_width(static_cast<std::uint32_t>(mWidth)) - 1u) : -1
      )
    , mUnitBuckets(nullptr)
    , mPropBuckets(nullptr)
    , mEntityBuckets(nullptr)
    , mFreeNodeHead(nullptr)
    , mFreeNodeCount(0)
  {
    mLastIndex =
      static_cast<std::int32_t>((static_cast<std::uint32_t>(mWidth) * static_cast<std::uint32_t>(mHeight)) - 1u);

    const std::size_t bucketCount = static_cast<std::size_t>(mLastIndex + 1);
    const std::size_t bucketBytes = bucketCount * sizeof(void*);

    mUnitBuckets = static_cast<EntityCollisionCellNode**>(::operator new[](bucketBytes));
    mPropBuckets = static_cast<EntityCollisionCellNode**>(::operator new[](bucketBytes));
    mEntityBuckets = static_cast<EntityCollisionCellNode**>(::operator new[](bucketBytes));

    std::memset(mUnitBuckets, 0, bucketBytes);
    std::memset(mPropBuckets, 0, bucketBytes);
    std::memset(mEntityBuckets, 0, bucketBytes);

#if SCFA_ARCH_64BIT // sim_GatherOccupiedCells
    for (std::vector<std::uint64_t>& bits : mOccupiedBits) {
      bits.assign((bucketCount + 63u) / 64u, 0u);
    }
    mUnitArmyBits.assign(bucketCount, 0u);
    mProjectileNodes.assign(bucketCount, 0u);
    mProjectileBits.assign((bucketCount + 63u) / 64u, 0u);
    SettleUnitCells();
#endif
  }

#if SCFA_ARCH_64BIT // sim_GatherOccupiedCells
  int EntityOccupationManager::OccupiedFamily(
    const EntityCollisionCellNode* const* const bucketHeads
  ) const noexcept
  {
    return bucketHeads == mUnitBuckets ? 0 : (bucketHeads == mPropBuckets ? 1 : 2);
  }

  void EntityOccupationManager::RebuildOccupiedBits()
  {
    ++gPropPlaceGeneration; // sim_PatrolCandidates: every bucket was relinked at once
    EntityCollisionCellNode* const* const families[] = {mUnitBuckets, mPropBuckets, mEntityBuckets};
    for (int family = 0; family < 3; ++family) {
      std::vector<std::uint64_t>& bits = mOccupiedBits[family];
      std::fill(bits.begin(), bits.end(), 0u);
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
        if (family == 0 ? CellHasUnits(bucket) : families[family][bucket] != nullptr) {
          const auto bit = static_cast<std::uint32_t>(bucket);
          bits[bit >> 6u] |= 1ull << (bit & 63u);
        }
      }
    }
    std::fill(mProjectileBits.begin(), mProjectileBits.end(), 0u);
    for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
      std::uint16_t projectiles = 0u;
      for (const EntityCollisionCellNode* node = mEntityBuckets[bucket]; node != nullptr; node = node->next) {
        projectiles += (node->owner->mBucketFlags & ENTITYTYPE_Projectile) != 0u ? 1u : 0u;
      }
      const auto bit = static_cast<std::uint32_t>(bucket);
      mProjectileNodes[bit] = projectiles;
      if (projectiles != 0u) {
        mProjectileBits[bit >> 6u] |= 1ull << (bit & 63u);
      }
    }
  }

  std::uint64_t EntityOccupationManager::UnitArmyBit(
    const CollisionShapeBase* const shape
  ) noexcept
  {
    const Entity* const owner = CollisionShape<Entity>::OwnerOf(const_cast<CollisionShapeBase*>(shape));
    const CArmyImpl* const army = owner->ArmyRef;
    if (army == nullptr) {
      return 1ull << 63u;
    }
    const auto index = static_cast<std::uint32_t>(army->mConstDat.mArmyIndex);
    return index < 63u ? (1ull << index) : (1ull << 63u);
  }

  void EntityOccupationManager::RebuildUnitArmyBits()
  {
    for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
      std::uint64_t armies = 0u;
      ForEachUnitShape(bucket, [&armies](const CollisionShapeBase* const shape) {
        armies |= UnitArmyBit(shape);
      });
      mUnitArmyBits[static_cast<std::size_t>(bucket)] = armies;
    }
  }
#endif

  COGrid::~COGrid() = default;

  /**
   * Marks `mOccupation` set over `rect` by filling the rectangle extents.
   */
  void COGrid::OccupyRect(
    const scfa::Rect2i& rect
  )
  {
    mOccupation.FillRect(rect, true);
  }

  /**
   * Clears `mOccupation` bits over `rect`.
   */
  void COGrid::VacateRect(
    const scfa::Rect2i& rect
  )
  {
    mOccupation.FillRect(rect, false);
  }

  /**
   * Returns whether any `mOccupation` bit over `rect` is set.
   */
  bool COGrid::IsRectOccupied(
    const scfa::Rect2i& rect
  ) const
  {
    return mOccupation.GetRectOr(rect.x0, rect.z0, rect.x1 - rect.x0, rect.z1 - rect.z0, true);
  }

  EntityOccupationManager::~EntityOccupationManager()
  {
    ::operator delete[](mUnitBuckets);
    ::operator delete[](mPropBuckets);
    ::operator delete[](mEntityBuckets);

    // ; the vector's own storage is released by ~vector.
    const int blockCount = static_cast<int>(mAllBlocks.size());
    for (int index = 0; index < blockCount; ++index) {
      ::operator delete[](mAllBlocks[index]);
    }
  }

  /**
   * Ensures free-node list contains at least `requiredFreeNodes` entries by
   * allocating 0x2000-node chunks (0x10000 bytes each) and linking them.
   */
  void EntityOccupationManager::EnsureSize(
    const int requiredFreeNodes
  )
  {
    while (mFreeNodeCount < requiredFreeNodes) {
      // 0x2000 nodes: 0x10000 bytes on x86.
      auto* chunk = static_cast<EntityCollisionCellNode*>(::operator new[](0x2000u * sizeof(EntityCollisionCellNode)));
      for (int i = 0; i < 0x1FFF; ++i) {
        chunk[i].next = &chunk[i + 1];
      }

      chunk[0x1FFF].next = mFreeNodeHead;
      mFreeNodeHead = chunk;

      mAllBlocks.push_back(chunk);
      mFreeNodeCount += 0x2000;
    }
  }

  /**
   * Chooses the bucket array for a shape's family bits: units, props, then
   * entities/projectiles; shared by `AddColShapeAt` and `RemoveColShapeAt`.
   */
  static EntityCollisionCellNode** SelectBucketArray(
    EntityOccupationManager& grid,
    const std::uint32_t bucketFlags
  ) noexcept
  {
    if ((bucketFlags & 0x100u) != 0u) {
      return grid.mUnitBuckets;
    }
    if ((bucketFlags & 0x200u) != 0u) {
      return grid.mPropBuckets;
    }
    if ((bucketFlags & 0x0C00u) != 0u) {
      return grid.mEntityBuckets;
    }
    return nullptr;
  }

  /**
   * Pops one node from the grid free-list, tags ownership to `shape`, then
   * prepends it to the selected collision bucket chain.
   */
  void EntityOccupationManager::AddColShapeAt(
    CollisionShapeBase* const shape,
    const int bucketIndex
#if SCFA_ARCH_64BIT // sim_GridUnitCells
    ,
    const CUnitCells::SUnit* const unit
#endif
  )
  {
    if ((shape->mBucketFlags & 0x0F00u) == 0u) {
      return;
    }

    EntityCollisionCellNode** const bucketHeads = SelectBucketArray(*this, shape->mBucketFlags);
    if (bucketHeads == mUnitBuckets) {
      // Added in our engine implementation (sim_ParallelPath): path searches running ahead
      // read the unit buckets.
      PATH_AheadBarrier(EPathAheadWrite::UnitGrid);
      STEER_BeforeOther(); // sim_SteeringAhead
    }
#if SCFA_ARCH_64BIT
    if (unit != nullptr) {
      mUnitCells.Add(bucketIndex, UnitInCell(*unit, bucketIndex));
    }
    const bool listed = bucketHeads != mUnitBuckets || mUnitListsOn; // sim_GridUnitCells
#else
    constexpr bool listed = true;
#endif
    if (listed) {
      EntityCollisionCellNode* const node = mFreeNodeHead;
      mFreeNodeHead = node->next;
      node->owner = shape;
      node->next = bucketHeads[bucketIndex];
      bucketHeads[bucketIndex] = node;
      --mFreeNodeCount;
    }
#if SCFA_ARCH_64BIT
    if (bucketHeads == mPropBuckets) {
      StampPropCell(bucketIndex); // sim_PatrolCandidates
    }
    const auto bit = static_cast<std::uint32_t>(bucketIndex);
    mOccupiedBits[OccupiedFamily(bucketHeads)][bit >> 6u] |= 1ull << (bit & 63u);
    if ((shape->mBucketFlags & ENTITYTYPE_Projectile) != 0u && bucketHeads == mEntityBuckets) {
      if (mProjectileNodes[bit]++ == 0u) {
        mProjectileBits[bit >> 6u] |= 1ull << (bit & 63u);
      }
    }
    if (bucketHeads == mUnitBuckets) {
      mUnitArmyBits[static_cast<std::size_t>(bucketIndex)] |=
        unit != nullptr ? std::uint64_t{1} << unit->mArmy : UnitArmyBit(shape);
    }
    if (mAreaStampsOn && bucketHeads != mEntityBuckets) {
      StampAreaCell(bucketIndex, bucketHeads == mUnitBuckets ? 0 : 1); // sim_GatherAreaStamps
    }
#endif

    gUnitPlacesVersion += (shape->mBucketFlags >> 8u) & 1u;
#if SCFA_ARCH_64BIT
    gCollidePlacesVersion += (shape->mBucketFlags & 0x300u) != 0u ? 1u : 0u; // sim_MotionPrepass
#endif
  }

  void EntityOccupationManager::SaveBucketOrder(
    scfa::WriteArchive* const archive,
    const EntityDB& entities
  ) const
  {
    int entityCount = 0;
    for (const auto& [id, entity] : entities.mAllUnits) {
      entityCount += entity != nullptr ? 1 : 0;
    }
    archive->WriteInt(entityCount);
    for (const auto& [id, entity] : entities.mAllUnits) {
      if (entity != nullptr) {
        CollisionDBRect rect = *static_cast<const CollisionShape<Entity>*>(entity);
        archive->WriteUInt(id);
        archive->WriteBytes(&rect, sizeof(rect));
      }
    }

    const auto idOf = [](const CollisionShapeBase* const shape) {
      const Entity* const entity = static_cast<const Entity*>(static_cast<const CollisionShape<Entity>*>(shape));
      return static_cast<unsigned int>(entity->id_);
    };
    EntityCollisionCellNode* const* const families[] = {mUnitBuckets, mPropBuckets, mEntityBuckets};
    for (EntityCollisionCellNode* const* const buckets : families) {
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
#if SCFA_ARCH_64BIT
        if (buckets == mUnitBuckets && mUnitCells.IsOn()) { // sim_GridUnitCells
          if (mUnitCells.HasUnits(bucket)) {
            archive->WriteInt(bucket);
            int units = 0;
            ForEachUnitShape(bucket, [&units](const CollisionShapeBase*) {
              ++units;
            });
            archive->WriteInt(units);
            ForEachUnitShape(bucket, [&](const CollisionShapeBase* const shape) {
              archive->WriteUInt(idOf(shape));
            });
          }
          continue;
        }
#endif
        if (buckets[bucket] == nullptr) {
          continue;
        }

        archive->WriteInt(bucket);
        int count = 0;
        for (const EntityCollisionCellNode* node = buckets[bucket]; node != nullptr; node = node->next) {
          ++count;
        }
        archive->WriteInt(count);
        for (const EntityCollisionCellNode* node = buckets[bucket]; node != nullptr; node = node->next) {
          archive->WriteUInt(idOf(node->owner));
        }
      }
      archive->WriteInt(-1);
    }
  }

  void EntityOccupationManager::LoadBucketOrder(
    scfa::ReadArchive* const archive,
    const EntityDB& entities
  )
  {
#if SCFA_ARCH_64BIT
    mUnitCells.Stop(); // sim_GridUnitCells: read into lists, as they were saved
    mUnitListsOn = true;
#endif
    EntityCollisionCellNode** const families[] = {mUnitBuckets, mPropBuckets, mEntityBuckets};
    for (EntityCollisionCellNode** const buckets : families) {
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
        for (EntityCollisionCellNode* node = buckets[bucket]; node != nullptr;) {
          EntityCollisionCellNode* const next = node->next;
          node->owner = nullptr;
          node->next = mFreeNodeHead;
          mFreeNodeHead = node;
          ++mFreeNodeCount;
          node = next;
        }
        buckets[bucket] = nullptr;
      }
    }

    int entityCount = 0;
    archive->ReadInt(&entityCount);
    for (int index = 0; index < entityCount; ++index) {
      unsigned int id = 0u;
      archive->ReadUInt(&id);
      CollisionDBRect rect{};
      archive->ReadBytes(&rect, sizeof(rect));

      const auto found = entities.mAllUnits.find(id);
      if (found == entities.mAllUnits.end() || found->second == nullptr) {
        throw scfa::SerializationError("Keyframe: an entity with a saved grid rect was not loaded");
      }
      static_cast<CollisionDBRect&>(*static_cast<CollisionShape<Entity>*>(found->second)) = rect;
    }

    for (EntityCollisionCellNode** const buckets : families) {
      for (;;) {
        int bucket = -1;
        archive->ReadInt(&bucket);
        if (bucket < 0) {
          break;
        }
        if (bucket > mLastIndex) {
          throw scfa::SerializationError("Keyframe: a saved grid bucket is out of range");
        }

        int count = 0;
        archive->ReadInt(&count);
        archive->CheckCount(count);
        EnsureSize(count);
        EntityCollisionCellNode** link = &buckets[bucket];
        for (int index = 0; index < count; ++index) {
          unsigned int id = 0u;
          archive->ReadUInt(&id);

          const auto found = entities.mAllUnits.find(id);
          if (found == entities.mAllUnits.end() || found->second == nullptr) {
            throw scfa::SerializationError("Keyframe: an entity in a saved grid bucket was not loaded");
          }

          EntityCollisionCellNode* const node = mFreeNodeHead;
          mFreeNodeHead = node->next;
          --mFreeNodeCount;
          node->owner = static_cast<CollisionShape<Entity>*>(found->second);
          node->next = nullptr;
          *link = node;
          link = &node->next;
        }
      }
    }
#if SCFA_ARCH_64BIT        // sim_GatherOccupiedCells
    RebuildOccupiedBits(); // every bucket was cleared and relinked above
    RebuildUnitArmyBits();
    SettleUnitCells();
    EndAreaStamps(); // sim_GatherAreaStamps: no gather prepared before this load is good any more
#endif
    ++gUnitPlacesVersion;
    ++gCollidePlacesVersion; // sim_MotionPrepass
  }

  /**
   * Removes `shape`'s node from the selected bucket chain and returns the node
   * to the grid free-list.
   */
  void EntityOccupationManager::RemoveColShapeAt(
    const int bucketIndex,
    CollisionShapeBase* const shape
  )
  {
    if ((shape->mBucketFlags & 0x0F00u) == 0u) {
      return;
    }

    EntityCollisionCellNode** const bucketHeads = SelectBucketArray(*this, shape->mBucketFlags);
    if (bucketHeads == mUnitBuckets) {
      // Added in our engine implementation (sim_ParallelPath): path searches running ahead
      // read the unit buckets.
      PATH_AheadBarrier(EPathAheadWrite::UnitGrid);
      STEER_BeforeOther(); // sim_SteeringAhead
    }
#if SCFA_ARCH_64BIT
    const bool inUnitCells = bucketHeads == mUnitBuckets && mUnitCells.IsOn(); // sim_GridUnitCells
    const std::uint64_t otherArmies = inUnitCells ? mUnitCells.Remove(bucketIndex, shape->Place()) : 0u;
    const bool listed = bucketHeads != mUnitBuckets || mUnitListsOn;
#else
    constexpr bool listed = true;
#endif
    if (listed) {
      EntityCollisionCellNode** link = &bucketHeads[bucketIndex];
      EntityCollisionCellNode* node = *link;
      while (node->owner != shape) {
        link = &node->next;
        node = node->next;
      }
      *link = node->next;
      node->owner = nullptr;
      node->next = mFreeNodeHead;
      ++mFreeNodeCount;
      mFreeNodeHead = node;
    }
#if SCFA_ARCH_64BIT
    if (bucketHeads == mPropBuckets) {
      StampPropCell(bucketIndex); // sim_PatrolCandidates
    }
    if (inUnitCells ? otherArmies == 0u : bucketHeads[bucketIndex] == nullptr) {
      const auto bit = static_cast<std::uint32_t>(bucketIndex);
      mOccupiedBits[OccupiedFamily(bucketHeads)][bit >> 6u] &= ~(1ull << (bit & 63u));
    }
    if ((shape->mBucketFlags & ENTITYTYPE_Projectile) != 0u && bucketHeads == mEntityBuckets) {
      const auto bit = static_cast<std::uint32_t>(bucketIndex);
      if (--mProjectileNodes[bit] == 0u) {
        mProjectileBits[bit >> 6u] &= ~(1ull << (bit & 63u));
      }
    }
    if (bucketHeads == mUnitBuckets) {
      // The removed unit's army may still have another unit here: the mask is the cell's remaining units' armies.
      std::uint64_t armies = otherArmies;
      if (!inUnitCells) {
        for (const EntityCollisionCellNode* rest = bucketHeads[bucketIndex]; rest != nullptr; rest = rest->next) {
          armies |= UnitArmyBit(rest->owner);
        }
      }
      mUnitArmyBits[static_cast<std::size_t>(bucketIndex)] = armies;
    }
    if (mAreaStampsOn && bucketHeads != mEntityBuckets) {
      StampAreaCell(bucketIndex, bucketHeads == mUnitBuckets ? 0 : 1); // sim_GatherAreaStamps
    }
#endif
    gUnitPlacesVersion += (shape->mBucketFlags >> 8u) & 1u;
#if SCFA_ARCH_64BIT
    gCollidePlacesVersion += (shape->mBucketFlags & 0x300u) != 0u ? 1u : 0u; // sim_MotionPrepass
#endif
  }

#if SCFA_ARCH_64BIT // sim_GridUnitCells
  namespace
  {
    std::atomic<std::uint64_t> gGridCellsChecked{0u};
    std::atomic<std::uint64_t> gGridCellsWrong{0u};

  } // namespace

  void EntityOccupationManager::NoteUnitCells(
    const bool same,
    const char* const what,
    const CollisionDBRect& rect
  )
  {
    gGridCellsChecked.fetch_add(1u, std::memory_order_relaxed);
    if (!same && gGridCellsWrong.fetch_add(1u, std::memory_order_relaxed) < 20u) {
      scfa::Logf(
        "GRIDCELLS mismatch: %s, cells %u %u and %u x %u", what, rect.mStartX, rect.mStartZ, rect.mWidth, rect.mHeight
      );
    }
  }

  std::uint64_t EntityOccupationManager::UnitCellMismatches() noexcept
  {
    return gGridCellsWrong.load(std::memory_order_relaxed);
  }

  CUnitCells::SUnit EntityOccupationManager::UnitInCell(
    CUnitCells::SUnit unit,
    const int bucketIndex
  ) const noexcept
  {
    const CollisionDBRect& rect = *mUnitCells.PlaceOf(unit).mShape;
    if (rect.mStartX + rect.mWidth > mWidth || rect.mStartZ + rect.mHeight > mHeight) {
      unit.mMarks = CUnitCells::kWraps;
      return unit;
    }
    unit.mMarks = static_cast<std::uint8_t>(
      ((bucketIndex & (mWidth - 1)) == rect.mStartX ? CUnitCells::kFirstColumn : 0u) |
      ((bucketIndex >> mGridWidthShift) == rect.mStartZ ? CUnitCells::kFirstRow : 0u)
    );
    return unit;
  }

  void EntityOccupationManager::SettleUnitCells()
  {
    if (sim_GridUnitCellsCheck) {
      static std::uint32_t sSteps = 0u;
      if (++sSteps % 100u == 0u) {
        scfa::Logf(
          "GRIDCELLS checked %llu searches, %llu mismatches",
          static_cast<unsigned long long>(gGridCellsChecked.load(std::memory_order_relaxed)),
          static_cast<unsigned long long>(gGridCellsWrong.load(std::memory_order_relaxed))
        );
      }
    }

    // A cell count that is no power of two links some shapes into the buckets of other cells.
    const bool regular = mWidth > 0 && mHeight > 0 && mWidth == 1 << mGridWidthShift &&
      std::has_single_bit(static_cast<std::uint32_t>(mLastIndex) + 1u);
    const bool inCells = sim_GridUnitCells && regular;
    const bool listed = !inCells || sim_GridUnitCellsCheck;
    if (inCells == mUnitCells.IsOn() && listed == mUnitListsOn) {
      return;
    }

    PATH_AheadBarrier(EPathAheadWrite::UnitGrid);
    STEER_BeforeOther(); // sim_SteeringAhead
    std::vector<CollisionShapeBase*> shapes;
    const auto shapesOf = [&](const int bucket) -> const std::vector<CollisionShapeBase*>& {
      shapes.clear();
      ForEachUnitShape(bucket, [&shapes](CollisionShapeBase* const shape) {
        shapes.push_back(shape);
      });
      return shapes;
    };
    if (listed && !mUnitListsOn) {
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
        EntityCollisionCellNode** link = &mUnitBuckets[bucket];
        for (CollisionShapeBase* const shape : shapesOf(bucket)) {
          EnsureSize(1);
          EntityCollisionCellNode* const node = mFreeNodeHead;
          mFreeNodeHead = node->next;
          --mFreeNodeCount;
          node->owner = shape;
          node->next = nullptr;
          *link = node;
          link = &node->next;
        }
      }
      mUnitListsOn = true;
    }
    if (!inCells) {
      mUnitCells.Stop();
    } else if (!mUnitCells.IsOn()) {
      CUnitCells cells;
      cells.Start(static_cast<std::size_t>(mLastIndex) + 1u);
      std::swap(cells, mUnitCells);
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
        shapes.clear();
        for (const EntityCollisionCellNode* node = mUnitBuckets[bucket]; node != nullptr; node = node->next) {
          shapes.push_back(node->owner);
        }
        for (std::size_t index = shapes.size(); index != 0u; --index) {
          mUnitCells.Add(bucket, UnitInCell(mUnitCells.Describe(*shapes[index - 1u]), bucket));
        }
      }
    }
    if (!listed) {
      for (int bucket = 0; bucket <= mLastIndex; ++bucket) {
        while (EntityCollisionCellNode* const node = mUnitBuckets[bucket]) {
          mUnitBuckets[bucket] = node->next;
          node->owner = nullptr;
          node->next = mFreeNodeHead;
          mFreeNodeHead = node;
          ++mFreeNodeCount;
        }
      }
      mUnitListsOn = false;
    }
  }

  void EntityOccupationManager::RefreshUnits()
  {
    if (mUnitCells.IsOn()) {
      mUnitCells.Refresh();
    }
    RebuildUnitArmyBits();
  }

  bool EntityOccupationManager::UnitCellAsListed(
    const int bucketIndex
  ) const noexcept
  {
    const EntityCollisionCellNode* node = mUnitBuckets[bucketIndex];
    std::uint64_t armies = 0u;
    bool same = true;
    mUnitCells.Visit(bucketIndex, [&](const CUnitCells::SUnit& unit) {
      const CUnitCells::SPlace& place = mUnitCells.PlaceOf(unit);
      const Entity& entity = *CollisionShape<Entity>::OwnerOf(place.mShape);
      const std::uint32_t kind =
        entity.BluePrint != nullptr ? static_cast<std::uint32_t>(entity.BluePrint->mBlueprintOrdinal) : ~0u;
      armies |= std::uint64_t{1} << unit.mArmy;
      same = same && node != nullptr && node->owner == place.mShape &&
        std::memcmp(&place.mBounds, &entity.mAABox, sizeof(place.mBounds)) == 0 &&
        std::uint64_t{1} << unit.mArmy == UnitArmyBit(place.mShape) &&
        unit.mKind == std::min<std::uint32_t>(kind, CUnitCells::kKindUnknown);
      node = node != nullptr ? node->next : nullptr;
    });
    // The searches pass over a cell by these bits without a look at its units.
    const auto bit = static_cast<std::uint32_t>(bucketIndex);
    const bool occupied = ((mOccupiedBits[0][bit >> 6u] >> (bit & 63u)) & 1u) != 0u;
    return same && node == nullptr && occupied == (armies != 0u) && mUnitArmyBits[bit] == armies;
  }

  void EntityOccupationManager::CheckUnitCell(
    const int bucketIndex
  ) const
  {
    if (!mUnitListsOn || !mUnitCells.IsOn()) {
      return; // the switch came on in this step
    }
    CollisionDBRect cell{};
    cell.mStartX = static_cast<std::uint16_t>(bucketIndex & (mWidth - 1));
    cell.mStartZ = static_cast<std::uint16_t>(bucketIndex >> mGridWidthShift);
    cell.mWidth = cell.mHeight = 1u;
    NoteUnitCells(UnitCellAsListed(bucketIndex), "the units of one cell", cell);
  }

  void EntityOccupationManager::CheckUnitCells(
    const CollisionDBRect& rect
  ) const
  {
    if (!mUnitListsOn) {
      return; // the switch came on in this step
    }
    std::vector<const CollisionShapeBase*> listed;
    std::vector<const CollisionShapeBase*> kept;
    CUnitCells::CWrapped wrapped;
    bool same = true;
    const int endX = std::min(rect.mStartX + rect.mWidth, mWidth);
    const int endZ = std::min(rect.mStartZ + rect.mHeight, mHeight);
    tGatherVisits.Begin();
    for (int z = rect.mStartZ; z < endZ; ++z) {
      for (int x = rect.mStartX; x < endX; ++x) {
        const int bucket = x + (z << mGridWidthShift);
        same = same && UnitCellAsListed(bucket);
        for (const EntityCollisionCellNode* node = mUnitBuckets[bucket]; node != nullptr; node = node->next) {
          if (tGatherVisits.Insert(node->owner)) {
            listed.push_back(node->owner);
          }
        }
        const auto edge = static_cast<std::uint8_t>(
          (x == rect.mStartX ? CUnitCells::kFirstColumn : 0u) | (z == rect.mStartZ ? CUnitCells::kFirstRow : 0u)
        );
        mUnitCells.VisitNew(bucket, edge, wrapped, [&](const CUnitCells::SUnit& unit) {
          kept.push_back(mUnitCells.PlaceOf(unit).mShape);
        });
      }
    }
    NoteUnitCells(
      same && listed == kept,
      same ? "other units or another order" : "a cell with other units, or another box, army or blueprint",
      rect
    );
  }
#endif

  CollisionShapeBase::~CollisionShapeBase()
  {
    if (mSpatialGrid != nullptr) {
      Remove();
#if SCFA_ARCH_64BIT
      mSpatialGrid->mUnitCells.Forget(*this); // sim_GridUnitCells
#endif
    }
  }

  namespace
  {
    struct CellSpan
    {
      int width;
      int height;
    };

    /**
     * Added in our engine implementation: the cells a shape is linked into. Cells past the grid wrap round to the same
     * buckets, so a shape of more cells than the grid goes into each bucket once: a gather takes it once anyway.
     */
    [[nodiscard]] CellSpan LinkedCells(
      const CollisionDBRect& rect,
      const EntityOccupationManager& grid
    ) noexcept
    {
      const CellSpan cells{static_cast<int>(rect.mWidth), static_cast<int>(rect.mHeight)};
      const std::int64_t buckets = static_cast<std::int64_t>(grid.mLastIndex) + 1;
      if (static_cast<std::int64_t>(cells.width) * cells.height <= buckets) {
        return cells;
      }

      const std::int64_t period = std::bit_ceil(static_cast<std::uint64_t>(buckets));
      const std::int64_t rowCells = std::max(grid.mWidth, 1);
      if (cells.width >= rowCells) { // the rows join into one run of cells
        const std::int64_t run = ((cells.height - 1) * rowCells) + cells.width;
        return {.width = static_cast<int>(std::min(run, period)), .height = 1};
      }
      const std::int64_t rows = period >> std::countr_zero(static_cast<std::uint64_t>(rowCells));
      return {.width = cells.width, .height = static_cast<int>(std::min<std::int64_t>(cells.height, rows))};
    }
  } // namespace

  /**
   * Adds current shape membership into collision buckets for all covered cells.
   */
  void CollisionShapeBase::Add()
  {
    EntityOccupationManager& grid = *mSpatialGrid;
    const CellSpan cells = LinkedCells(*this, grid);
#if SCFA_ARCH_64BIT
    const bool isUnit = (mBucketFlags & ENTITYTYPE_Unit) != 0u;
    CUnitCells::SUnit unitInCells{};
    const CUnitCells::SUnit* unit = nullptr;
    if (isUnit && grid.mUnitCells.IsOn() && cells.width * cells.height > 0) { // sim_GridUnitCells
      PATH_AheadBarrier(EPathAheadWrite::UnitGrid);
      STEER_BeforeOther(); // sim_SteeringAhead
      unitInCells = grid.mUnitCells.Describe(*this);
      unit = &unitInCells;
    }
    if (!isUnit || grid.mUnitListsOn) {
      grid.EnsureSize(cells.width * cells.height);
    }
#else
    grid.EnsureSize(cells.width * cells.height);
#endif

    int rowBase = static_cast<int>(mStartX) + (static_cast<int>(mStartZ) << grid.mGridWidthShift);
    for (int row = 0; row < cells.height; ++row) {
      for (int col = 0; col < cells.width; ++col) {
#if SCFA_ARCH_64BIT // sim_GridUnitCells
        grid.AddColShapeAt(this, (rowBase + col) & static_cast<int>(grid.mLastIndex), unit);
#else
        grid.AddColShapeAt(this, (rowBase + col) & static_cast<int>(grid.mLastIndex));
#endif
      }
      rowBase += grid.mWidth;
    }
  }

  /**
   * Removes current shape membership from collision buckets for all covered cells.
   */
  void CollisionShapeBase::Remove()
  {
    EntityOccupationManager& grid = *mSpatialGrid;
    const CellSpan cells = LinkedCells(*this, grid);
    int rowBase = static_cast<int>(mStartX) + (static_cast<int>(mStartZ) << grid.mGridWidthShift);
    for (int row = 0; row < cells.height; ++row) {
      for (int col = 0; col < cells.width; ++col) {
        grid.RemoveColShapeAt((rowBase + col) & static_cast<int>(grid.mLastIndex), this);
      }
      rowBase += grid.mWidth;
    }
  }

  namespace
  {
    /**
     * Added in our engine implementation (sim_ParallelCoords): this thread's relink deferral slot,
     * see DeferredRelink.
     */
    thread_local CollisionShapeBase::DeferredRelink* tDeferredRelink = nullptr;
  } // namespace

  void CollisionShapeBase::SetDeferredRelinkSlot(
    DeferredRelink* const slot
  ) noexcept
  {
    tDeferredRelink = slot;
  }

  void CollisionShapeBase::RelinkTo(
    const CollisionDBRect& rect
  )
  {
    if (tDeferredRelink != nullptr) {
      // Added in our engine implementation: held back for the owner thread
      // (sim_ParallelCoords).
      tDeferredRelink->shape = this;
      tDeferredRelink->rect = rect;
      return;
    }
#if SCFA_ARCH_64BIT
    // sim_PatrolCandidates: a prop's collision shape changes only on its way here (UpdateRect); its blocks are stamped
    // even when it keeps its cells (a cell change stamps them through the unlink and link below anyway).
    if (
      mSpatialGrid != nullptr && !mSpatialGrid->mPropBlockStamps.empty() && (mBucketFlags & 0x100u) == 0u &&
      (mBucketFlags & 0x200u) != 0u
    ) {
      const CellSpan cells = LinkedCells(*this, *mSpatialGrid);
      int rowBase = static_cast<int>(mStartX) + (static_cast<int>(mStartZ) << mSpatialGrid->mGridWidthShift);
      for (int row = 0; row < cells.height; ++row) {
        for (int col = 0; col < cells.width; ++col) {
          mSpatialGrid->StampPropCell((rowBase + col) & static_cast<int>(mSpatialGrid->mLastIndex));
        }
        rowBase += mSpatialGrid->mWidth;
      }
    }
#endif
    if (!rect.NotEqual(*this)) {
      return;
    }

    Remove();
    static_cast<CollisionDBRect&>(*this) = rect;
    Add();
  }

  /**
   * Reads primitive AABB, rebuilds quantized shape rectangle, and if changed:
   * removes old bucket membership, writes new rectangle, then re-adds membership.
   */
  void CollisionShapeBase::UpdateRect(
    const CColPrimitiveBase* const primitive
  )
  {
    CollisionDBRect rect{};
    if (primitive != nullptr) {
      (void)func_AABoxToRect(&rect, primitive->GetBoundingBox());
    }
    RelinkTo(rect);
  }

  /**
   * Rebuilds quantized collision-cell rectangle directly from bounds and
   * relinks bucket membership only when the rectangle changed.
   */
  void CollisionShapeBase::UpdateRect(
    const moho::math::AxisAlignedBox3f& bounds
  )
  {
    CollisionDBRect rect{};
    (void)func_AABoxToRect(&rect, bounds);
    RelinkTo(rect);
  }

  /**
   * Added in our engine implementation: the occupation gather loads the next list node and the
   * next cell's first node while it handles the current one (same results, same order).
   */
  bool sim_GatherPrefetch = true;
  TConVar<bool> gTConVar_sim_GatherPrefetch(
    "sim_GatherPrefetch",
    "Occupation-grid gathers load the next cell's nodes ahead of time (same results, same order).",
    &sim_GatherPrefetch
  );

  /**
   * Added in our engine implementation (64-bit builds): the occupation gather visits only the cells whose
   * buckets hold an entity (`EntityOccupationManager::mOccupiedBits`); same results, same order. x86 always
   * walks every cell.
   */
  std::uint64_t gUnitPlacesVersion = 0u;

  bool sim_GatherOccupiedCells = true;
  TConVar<bool> gTConVar_sim_GatherOccupiedCells(
    "sim_GatherOccupiedCells",
    "Occupation-grid gathers skip cells with no entities, found 64 at a time (64-bit builds; same results, same "
    "order).",
    &sim_GatherOccupiedCells
  );

  bool sim_GridUnitCells = true;
  TConVar<bool> gTConVar_sim_GridUnitCells(
    "sim_GridUnitCells",
    "64-bit: the occupation grid keeps the units of each cell side by side, with their army and blueprint, and the "
    "bounds of all units in one table, so that a search reads only the units that it returns (same results, same "
    "order).",
    &sim_GridUnitCells
  );
  bool sim_GridUnitCellsCheck = false;
  TConVar<bool> gTConVar_sim_GridUnitCellsCheck(
    "sim_GridUnitCellsCheck",
    "With sim_GridUnitCells: keeps the cells' lists too, compares both in every search and logs a GRIDCELLS mismatch "
    "(slow; for tests).",
    &sim_GridUnitCellsCheck
  );

  bool sim_GatherProjectileCells = true;
  TConVar<bool> gTConVar_sim_GatherProjectileCells(
    "sim_GatherProjectileCells",
    "64-bit, with sim_GatherOccupiedCells: a gather for projectiles alone visits only cells that hold one, not every "
    "cell under a shield (same results, same order).",
    &sim_GatherProjectileCells
  );

  bool sim_TargetSkipAllyCells = true;
  TConVar<bool> gTConVar_sim_TargetSkipAllyCells(
    "sim_TargetSkipAllyCells",
    "64-bit: a unit's target search skips grid cells whose units all belong to its army's allies (the search drops "
    "those units anyway; same targets, same order).",
    &sim_TargetSkipAllyCells
  );
  bool sim_TargetSkipAllyCellsCheck = false;

  std::uint64_t COGRID_AllyArmyBits(
    const BVIntSet& allies
  ) noexcept
  {
    std::uint64_t bits = 0u;
    std::uint32_t word = allies.mFirstWordIndex;
    for (const unsigned int* value = allies.mWords.start_; value != allies.mWords.end_; ++value, ++word) {
      const std::uint32_t base = word << 5u;
      if (base >= 63u) {
        break;
      }
      bits |= static_cast<std::uint64_t>(*value) << base;
    }
    return bits & ~(1ull << 63u);
  }
  TConVar<bool> gTConVar_sim_TargetSkipAllyCellsCheck(
    "sim_TargetSkipAllyCellsCheck",
    "With sim_TargetSkipAllyCells, also gather every cell and log a TARGETSKIP mismatch when the non-ally units differ "
    "(slow; for tests).",
    &sim_TargetSkipAllyCellsCheck
  );

  /**
   * AABB overlap as CollectEntitiesInBox. Written as `!(a > b)`, not `a <= b`,
   * so that a NaN bound compares unordered and passes.
   */
  [[nodiscard]] static bool BoundsOverlap(
    const moho::math::AxisAlignedBox3f& bounds,
    const moho::math::AxisAlignedBox3f& other
  ) noexcept
  {
    return !(bounds.Min.x > other.Max.x) && !(other.Min.x > bounds.Max.x) && !(bounds.Min.y > other.Max.y) &&
      !(other.Min.y > bounds.Max.y) && !(bounds.Min.z > other.Max.z) && !(other.Min.z > bounds.Max.z);
  }

  int GatherUnmarkedInRect(
    EntityOccupationManager& manager,
    scfa::core::FastVectorInline<CollisionShapeBase*>& outSpans,
    const CollisionDBRect& rect,
    const EEntityType flags,
    [[maybe_unused]] const std::uint64_t skipArmies = 0u,
    [[maybe_unused]] const moho::math::AxisAlignedBox3f* const within = nullptr
  )
  {
    outSpans.ResetStorageToInline();

    const int startX = static_cast<int>(rect.mStartX);
    const int startZ = static_cast<int>(rect.mStartZ);
    int currentRowBase = startX + (startZ << manager.mGridWidthShift);

    int xCount = static_cast<int>(rect.mWidth);
    const int maxXCount = manager.mWidth - startX;
    if (xCount >= maxXCount) {
      xCount = maxXCount;
    }

    int zCount = manager.mHeight - startZ;
    const int requestedZCount = static_cast<int>(rect.mHeight);
    if (requestedZCount < zCount) {
      zCount = requestedZCount;
    }

    EntityCollisionCellNode** const unitBuckets = manager.mUnitBuckets;
    EntityCollisionCellNode** const propBuckets = manager.mPropBuckets;
    EntityCollisionCellNode** const entityBuckets = manager.mEntityBuckets;

    // Pool workers must not write `mMarked` on shared shapes; see `GatherVisitSet`.
    const bool useSharedMarks = !IsSimWorkerThread();
    if (!useSharedMarks) {
      tGatherVisits.Begin();
    }

    const std::uint32_t flagBits = std::to_underlying(flags);
    const bool includeUnits = (flagBits & ENTITYTYPE_Unit) != 0u && unitBuckets != nullptr;
    const bool includeProps = (flagBits & ENTITYTYPE_Prop) != 0u && propBuckets != nullptr;
    const bool includeDynamic =
      (flagBits & (ENTITYTYPE_Projectile | ENTITYTYPE_Entity)) != 0u && entityBuckets != nullptr;
    const bool prefetch = sim_GatherPrefetch;

    // One cell: its units, then its props, then its entities and projectiles. `nextIndex` is the
    // cell visited next (-1: none), whose unit list the prefetch loads ahead.
#if SCFA_ARCH_64BIT
    const bool unitCells = includeUnits && manager.mUnitCells.IsOn(); // sim_GridUnitCells
    CUnitCells::CWrapped wrapped;
    if (unitCells && sim_GridUnitCellsCheck) {
      manager.CheckUnitCells(rect);
    }
    const int cellMask = (1 << manager.mGridWidthShift) - 1;
#endif
    const auto visitCell = [&](const int bucketIndex, const int nextIndex) {
#if SCFA_ARCH_64BIT // sim_GridUnitCells
      if (unitCells) {
        if (nextIndex >= 0) {
          manager.mUnitCells.PrefetchCell(nextIndex);
        }
        const auto edge = static_cast<std::uint8_t>(
          ((bucketIndex & cellMask) == startX ? CUnitCells::kFirstColumn : 0u) |
          ((bucketIndex >> manager.mGridWidthShift) == startZ ? CUnitCells::kFirstRow : 0u)
        );
        manager.mUnitCells.VisitNew(bucketIndex, edge, wrapped, [&](const CUnitCells::SUnit& unit) {
          const CUnitCells::SPlace& place = manager.mUnitCells.PlaceOf(unit);
          if (((skipArmies >> unit.mArmy) & 1u) == 0u && (within == nullptr || BoundsOverlap(*within, place.mBounds))) {
            outSpans.PushBack(place.mShape);
          }
        });
      } else
#endif
        if (includeUnits) {
        if (prefetch && nextIndex >= 0) {
          __builtin_prefetch(unitBuckets[nextIndex]);
        }
        for (EntityCollisionCellNode* node = unitBuckets[bucketIndex]; node; node = node->next) {
          if (prefetch && node->next != nullptr) {
            __builtin_prefetch(node->next);
          }
          CollisionShapeBase* const shape = node->owner;
          if (ClaimGatherShape(shape, useSharedMarks)) {
            outSpans.PushBack(shape);
          }
        }
      }

      if (includeProps) {
        for (EntityCollisionCellNode* node = propBuckets[bucketIndex]; node; node = node->next) {
          CollisionShapeBase* const shape = node->owner;
          if (ClaimGatherShape(shape, useSharedMarks)) {
            outSpans.PushBack(shape);
          }
        }
      }

      if (includeDynamic) {
        if (prefetch && nextIndex >= 0) {
          __builtin_prefetch(entityBuckets[nextIndex]);
        }
        for (EntityCollisionCellNode* node = entityBuckets[bucketIndex]; node; node = node->next) {
          if (prefetch && node->next != nullptr) {
            __builtin_prefetch(node->next);
          }
          CollisionShapeBase* const shape = node->owner;
          if (((flagBits & shape->mBucketFlags) != 0u) && ClaimGatherShape(shape, useSharedMarks)) {
            outSpans.PushBack(shape);
          }
        }
      }
    };

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_GatherOccupiedCells): only the cells whose included buckets hold
    // a node, found 64 at a time in `mOccupiedBits`, in the same ascending order. A skipped cell has empty
    // buckets for every included family, so it adds nothing and the result is the same, element for element.
    // Rows whose cells would wrap through `mLastIndex` take the walk below.
    const bool occupiedOnly = sim_GatherOccupiedCells && zCount > 0 && xCount > 0 &&
      currentRowBase + (zCount - 1) * manager.mWidth + (xCount - 1) <= manager.mLastIndex;
    if (occupiedOnly) {
      const std::uint64_t* const unitBits = includeUnits ? manager.mOccupiedBits[0].data() : nullptr;
      const std::uint64_t* const propBits = includeProps ? manager.mOccupiedBits[1].data() : nullptr;
      const bool projectilesOnly = sim_GatherProjectileCells && (flagBits & ENTITYTYPE_Entity) == 0u;
      const std::uint64_t* const entityBits = !includeDynamic ? nullptr
        : projectilesOnly                                     ? manager.mProjectileBits.data()
                                                              : manager.mOccupiedBits[2].data();
      // Added in our engine implementation (sim_TargetSkipAllyCells): a units-only gather that drops `skipArmies`'
      // units skips a cell whose units are all theirs. Every unit that could come out of the gather and survive
      // the caller sits in a visited cell, and the visited cells keep their order, so those units come out in the
      // same order.
      const std::uint64_t* const armyBits =
        (skipArmies != 0u && includeUnits && !includeProps && !includeDynamic) ? manager.mUnitArmyBits.data() : nullptr;
      const std::uint64_t keepArmies = ~skipArmies;
      const auto occupiedWord = [&](const int word) {
        return (unitBits != nullptr ? unitBits[word] : 0u) | (propBits != nullptr ? propBits[word] : 0u) |
          (entityBits != nullptr ? entityBits[word] : 0u);
      };
      for (int row = 0; row < zCount; ++row) {
        const int rowStart = currentRowBase + row * manager.mWidth;
        const int rowEnd = rowStart + xCount; // one past the row's last cell
        int pending = -1;                     // an occupied cell found, visited once the next one is known
        for (int word = rowStart >> 6; (word << 6) < rowEnd; ++word) {
          std::uint64_t bits = occupiedWord(word);
          const int wordStart = word << 6;
          if (wordStart < rowStart) {
            bits &= ~0ull << (rowStart - wordStart);
          }
          if (rowEnd - wordStart < 64) {
            bits &= (1ull << (rowEnd - wordStart)) - 1u;
          }
          while (bits != 0u) {
            const int cell = wordStart + std::countr_zero(bits);
            bits &= bits - 1u;
            if (armyBits != nullptr && (armyBits[cell] & keepArmies) == 0u) {
              continue;
            }
            if (pending >= 0) {
              visitCell(pending, cell);
            }
            pending = cell;
          }
        }
        if (pending >= 0) {
          visitCell(pending, -1);
        }
      }
    } else
#endif
      if (zCount > 0) {
      do {
        if (xCount > 0) {
          int position = currentRowBase;
          int remainingX = xCount;
          do {
            const int bucketIndex = position & manager.mLastIndex;
            visitCell(bucketIndex, remainingX > 1 ? ((position + 1) & manager.mLastIndex) : -1);
            ++position;
            --remainingX;
          } while (remainingX != 0);
        }

        currentRowBase += manager.mWidth;
        --zCount;
      } while (zCount != 0);
    }

    const int count = static_cast<int>(outSpans.end_ - outSpans.start_);
#if SCFA_ARCH_64BIT // sim_GridUnitCells
    if (unitCells && !includeProps && !includeDynamic) {
      return count; // none has a mark
    }
#endif
    if (useSharedMarks) {
      for (int index = 0; index < count; ++index) {
        outSpans.start_[index]->mMarked = 0u;
      }
    }

    return count;
  }

  int EntityOccupationManager::GatherUnmarkedUnitsInRect(
    scfa::core::FastVectorInline<CollisionShapeBase*>& outSpans,
    const CollisionDBRect& rect,
    const EEntityType flags,
    const std::uint64_t skipArmies,
    const moho::math::AxisAlignedBox3f* const within
  )
  {
    return GatherUnmarkedInRect(*this, outSpans, rect, flags, skipArmies, within);
  }

  int EntityOccupationManager::GatherUnmarkedEntities(
    scfa::core::FastVectorInline<Entity*>& outEntities,
    const CollisionDBRect& rect,
    const EEntityType flags,
    const std::uint64_t skipArmies,
    const moho::math::AxisAlignedBox3f* const within
  )
  {
    GatheredShapes shapes;
    (void)GatherUnmarkedUnitsInRect(shapes, rect, flags, skipArmies, within);
    return CopyGatheredOwners(shapes, outEntities);
  }

  COGridTypeInfo::COGridTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(COGrid), this);
  }

  COGridTypeInfo::~COGridTypeInfo() = default;

  const char* COGridTypeInfo::GetName() const
  {
    return "COGrid";
  }

  void COGridTypeInfo::Init()
  {
    size_ = sizeof(COGrid);
    scfa::RType::Init();
    Finish();
  }

  void register_COGridTypeInfo()
  {
    (void)GetCOGridTypeInfo();
  }

  namespace
  {
    /**
     * Expose the mask explicitly so behavior code can keep using named bits
     * instead of raw hex.
     */
    constexpr std::uint8_t kTerrainOccupancyMask = std::to_underlying(EOccupancyCaps::OC_LAND) |
      std::to_underlying(EOccupancyCaps::OC_SEABED) | std::to_underlying(EOccupancyCaps::OC_SUB);
  } // namespace

  /**
   * Sets the occupancy bits for `rect` in the terrain and/or water bitmaps selected by `caps`, then asks the sim path
   * tables to mark every path-cluster covering `rect` dirty so future path queries see the newly occupied cells.
   */
  void COGrid::ExecuteOccupy(
    const EOccupancyCaps caps,
    const scfa::Rect2i& rect
  )
  {
    const std::uint8_t capsBits = std::to_underlying(caps);
    const int rectWidth = rect.x1 - rect.x0;
    const int rectHeight = rect.z1 - rect.z0;

    PATH_AheadBarrier(EPathAheadWrite::ClusterMap); // the searches running ahead read these bits
    NAV_AheadEnd();
    if ((capsBits & kTerrainOccupancyMask) != 0u) {
      terrainOccupation.FillRect(rect.x0, rect.z0, rectWidth, rectHeight, true);
    }
    if ((capsBits & std::to_underlying(EOccupancyCaps::OC_WATER)) != 0u) {
      waterOccupation.FillRect(rect.x0, rect.z0, rectWidth, rectHeight, true);
    }
    mFootprintFits.Forget(rect);
    sim->mPathTables->DirtyClusters(rect);
    UNIT_NoteGround(rect);
  }

  /**
   * Mirror of `ExecuteOccupy` — clears the same occupancy bits over `rect` and dirties the covering path clusters.
   * Freed cells become available for future construction / pathing again.
   */
  void COGrid::ReleaseOccupy(
    const EOccupancyCaps caps,
    const scfa::Rect2i& rect
  )
  {
    const std::uint8_t capsBits = std::to_underlying(caps);
    const int rectWidth = rect.x1 - rect.x0;
    const int rectHeight = rect.z1 - rect.z0;

    PATH_AheadBarrier(EPathAheadWrite::ClusterMap); // the searches running ahead read these bits
    NAV_AheadEnd();
    if ((capsBits & kTerrainOccupancyMask) != 0u) {
      terrainOccupation.FillRect(rect.x0, rect.z0, rectWidth, rectHeight, false);
    }
    if ((capsBits & std::to_underlying(EOccupancyCaps::OC_WATER)) != 0u) {
      waterOccupation.FillRect(rect.x0, rect.z0, rectWidth, rectHeight, false);
    }
    mFootprintFits.Forget(rect);
    sim->mPathTables->DirtyClusters(rect);
    UNIT_NoteGround(rect);
  }

  namespace
  {
    /**
     * The footprint's cells at `origin`: (x, z, x + mSizeX, z + mSizeZ), from
     * the 16-bit origin words and the footprint's two size bytes.
     */
    [[nodiscard]] scfa::Rect2i FootprintRectAt(
      const SOCellPos& origin,
      const SFootprint& footprint
    ) noexcept
    {
      const int x0 = origin.x;
      const int z0 = origin.z;
      return scfa::Rect2i{x0, z0, x0 + footprint.mSizeX, z0 + footprint.mSizeZ};
    }
  } // namespace

  /**
   * Occupies the footprint's cells at `origin` with its own occupancy caps.
   */
  void COGrid::ExecuteOccupy(
    const SOCellPos& origin,
    const SFootprint& footprint
  )
  {
    ExecuteOccupy(footprint.mOccupancyCaps, FootprintRectAt(origin, footprint));
  }

  /**
   * Releases the footprint's cells at `origin`.
   */
  void COGrid::ReleaseOccupy(
    const SOCellPos& origin,
    const SFootprint& footprint
  )
  {
    ReleaseOccupy(footprint.mOccupancyCaps, FootprintRectAt(origin, footprint));
  }

  /**
   * Converts one world-space collision bounds lane into a quantized collision-cell rectangle and gathers unmarked
   * entity owners of `flags` from this grid's occupation manager into `outEntities`.
   */
  int COGrid::GatherUnmarkedEntities(
    const moho::math::AxisAlignedBox3f& bounds,
    const EEntityType flags,
    scfa::core::FastVectorInline<Entity*>& outEntities,
    const bool touchingOnly
  )
  {
    CollisionDBRect rect{};
    (void)func_AABoxToRect(&rect, bounds);
    return mEntityOccupationManager.GatherUnmarkedEntities(
      outEntities, rect, flags, 0u, touchingOnly ? &bounds : nullptr
    );
  }

  bool sim_GatherLargeBuffers = true;
  TConVar<bool> gTConVar_sim_GatherLargeBuffers(
    "sim_GatherLargeBuffers",
    "Give grid gathers large stack buffers so dense queries stay off the heap (same results).",
    &sim_GatherLargeBuffers
  );

  bool sim_SweptProbeEarlyOut = true;
  TConVar<bool> gTConVar_sim_SweptProbeEarlyOut(
    "sim_SweptProbeEarlyOut",
    "Swept path probes test units before the box overlap and stop at the first blocker (same results).",
    &sim_SweptProbeEarlyOut
  );

  bool sim_GatherReserve = true;
  TConVar<bool> gTConVar_sim_GatherReserve(
    "sim_GatherReserve",
    "Size EntitiesAroundPoint's result list once for every gathered entity instead of growing it (same results).",
    &sim_GatherReserve
  );

  namespace
  {
    /**
     * Inline window of the stack-local gather buffers below. A gather fills the
     * buffer in the same order whatever its capacity (the inline/heap choice
     * only decides where the elements live), so a larger window changes nothing
     * but the malloc/free pair. These locals are not part of any struct layout.
     */
    constexpr std::size_t kGatherInlineCapacity = 256u;
    constexpr std::size_t kGatherBinaryCapacity = 20u;
    /**
     * `UnitIsBlocked`'s `CollisionResult` buffer (10 inline slots).
     */
    constexpr std::size_t kUnitBlockedInlineCapacity = 32u;

    /**
     * A gather's stack buffer: the large inline window. Both are built; `Get` hands out the one
     * in use.
     */
    template <class T, std::size_t LargeCapacity, std::size_t BinaryCapacity>
    struct GatherScratch
    {
      scfa::core::FastVectorN<T, LargeCapacity> large{};
      scfa::core::FastVectorN<T, BinaryCapacity> binary{};

      [[nodiscard]] scfa::core::FastVectorInline<T>& Get() noexcept
      {
        if (sim_GatherLargeBuffers) {
          return large;
        }
        return binary;
      }
    };
  } // namespace

  [[nodiscard]] static moho::math::AxisAlignedBox3f BuildAxisAlignedBoundsFromOrientedBox(
    const moho::math::Box3f& box
  ) noexcept
  {
    return moho::AxisAlignedBoundsFromBox(box);
  }

  /**
   * Added in our engine implementation: a collect loop loads ahead what it reads per
   * candidate: the bounds four candidates on, the collision primitive two on (same results,
   * same order).
   */
  bool sim_CollectPrefetch = true;
  TConVar<bool> gTConVar_sim_CollectPrefetch(
    "sim_CollectPrefetch",
    "Entity collision collects load each candidate's bounds and primitive ahead of time (same results).",
    &sim_CollectPrefetch
  );

  static void PrefetchCollectCandidates(
    Entity* const* const candidates,
    const int index,
    const int count
  ) noexcept
  {
    if (index + 4 < count) {
      if (const Entity* const ahead = candidates[index + 4]; ahead != nullptr) {
        __builtin_prefetch(&ahead->mAABox);
      }
    }
    if (index + 2 < count) {
      if (const Entity* const closer = candidates[index + 2]; closer != nullptr) {
        __builtin_prefetch(closer->CollisionExtents);
      }
    }
  }

  [[nodiscard]] static bool AxisAlignedBoundsOverlapEntityBounds(
    const moho::math::AxisAlignedBox3f& bounds,
    const Entity& entity
  ) noexcept
  {
    return BoundsOverlap(bounds, entity.mAABox);
  }

  [[nodiscard]] static moho::math::AxisAlignedBox3f BuildAxisAlignedBoundsFromSphere(
    const moho::math::Sphere3f& sphere
  ) noexcept
  {
    moho::math::AxisAlignedBox3f bounds{};
    bounds.Min.x = sphere.Center.x - sphere.Radius;
    bounds.Min.y = sphere.Center.y - sphere.Radius;
    bounds.Min.z = sphere.Center.z - sphere.Radius;
    bounds.Max.x = sphere.Center.x + sphere.Radius;
    bounds.Max.y = sphere.Center.y + sphere.Radius;
    bounds.Max.z = sphere.Center.z + sphere.Radius;
    return bounds;
  }

  /**
   * Gathers unmarked candidate entities in one query box's collision-cell range, prefilters by cached per-entity AABB
   * overlap, then appends primitive `CollideBox` hits to `outCollisions`.
   */
  void COGrid::CollectEntitiesInBox(
    scfa::core::FastVectorN<CollisionResult, 10>& outCollisions,
    const EEntityType flags,
    const moho::math::Box3f& box
  )
  {
    const moho::math::AxisAlignedBox3f queryBounds = BuildAxisAlignedBoundsFromOrientedBox(box);

    GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<Entity*>& gatheredEntities = gatherScratch.Get();
    const int gatheredCount = GatherUnmarkedEntities(queryBounds, flags, gatheredEntities, true);

    outCollisions.ResetStorageToInline();

    // The original initializes this result once before traversing candidates.
    // A primitive that leaves a lane unwritten retains the preceding value.
    CollisionResult collisionResult{};
    const bool prefetch = sim_CollectPrefetch;
    for (int index = 0; index < gatheredCount; ++index) {
      if (prefetch) {
        PrefetchCollectCandidates(gatheredEntities.start_, index, gatheredCount);
      }
      Entity* const candidate = gatheredEntities.start_[index];
      if (candidate == nullptr || !AxisAlignedBoundsOverlapEntityBounds(queryBounds, *candidate)) {
        continue;
      }

      CColPrimitiveBase* const collisionPrimitive = candidate->CollisionExtents;
      if (collisionPrimitive == nullptr) {
        continue;
      }

      if (!collisionPrimitive->CollideBox(&box, &collisionResult)) {
        continue;
      }

      collisionResult.sourceEntity = candidate;
      outCollisions.PushBack(collisionResult);
    }
  }

#if SCFA_ARCH_64BIT
  bool sim_PatrolCandidates = true;
  TConVar<bool> gTConVar_sim_PatrolCandidates(
    "sim_PatrolCandidates",
    "64-bit: a patrolling unit's reclaim/attack search looks at the props block by block from the nearest on, in a "
    "table that all patrols share, stops when no block can hold a nearer one, gathers only units it could pick, and "
    "tests a candidate's shape against the box only when it is nearer than the best so far (same answer).",
    &sim_PatrolCandidates
  );
  bool sim_PatrolCandidatesCheck = false;
  TConVar<bool> gTConVar_sim_PatrolCandidatesCheck(
    "sim_PatrolCandidatesCheck",
    "With sim_PatrolCandidates: every answer and the props read for it are compared with the full gather's (PATROLCAND "
    "mismatch lines; counts every 4096 searches).",
    &sim_PatrolCandidatesCheck
  );

  bool sim_PatrolUnitBlocks = true;
  TConVar<bool> gTConVar_sim_PatrolUnitBlocks(
    "sim_PatrolUnitBlocks",
    "64-bit, with sim_PatrolCandidates: when many patrols search in one step, they share a table of the standing units "
    "of each block of the map and look at the nearest blocks first, instead of gathering every unit in their boxes "
    "(same answer).",
    &sim_PatrolUnitBlocks
  );

  std::uint32_t gPropPlaceSerial = 0u;
  std::atomic<std::uint32_t> gPropPlaceGeneration = 0u;

  namespace
  {
    /**
     * What `sim_PatrolCandidatesCheck` counts.
     */
    struct SPatrolCheckStats
    {
      std::uint64_t mChecked = 0;
      std::uint64_t mMismatches = 0;
      std::uint64_t mReadProps = 0;
      std::uint64_t mHits = 0;
    };
    SPatrolCheckStats gPatrolCheckStats;

    /**
     * The cells a gather of `rect` walks (GatherUnmarkedInRect's clamps); false when the walk would wrap.
     */
    [[nodiscard]] bool PatrolWalkRect(
      const EntityOccupationManager& manager,
      const CollisionDBRect& rect,
      int& startX,
      int& startZ,
      int& countX,
      int& countZ
    ) noexcept
    {
      startX = static_cast<int>(rect.mStartX);
      startZ = static_cast<int>(rect.mStartZ);
      countX = std::min(static_cast<int>(rect.mWidth), manager.mWidth - startX);
      countZ = std::min(static_cast<int>(rect.mHeight), manager.mHeight - startZ);
      if (countX <= 0 || countZ <= 0 || manager.mWidth != 1 << manager.mGridWidthShift) {
        return false;
      }
      const int rowBase = startX + (startZ << manager.mGridWidthShift);
      return rowBase + (countZ - 1) * manager.mWidth + (countX - 1) <= manager.mLastIndex;
    }

    /**
     * Where in the walk a gather of the walk rect takes `shape`: its first cell inside the rect, row by row.
     */
    [[nodiscard]] bool PatrolFirstCell(
      const EntityOccupationManager& manager,
      const CollisionShapeBase& shape,
      const int startX,
      const int startZ,
      const int countX,
      std::uint32_t& walkIndex
    ) noexcept
    {
      const int x0 = static_cast<int>(shape.mStartX);
      const int z0 = static_cast<int>(shape.mStartZ);
      if (
        x0 + static_cast<int>(shape.mWidth) > manager.mWidth || z0 + static_cast<int>(shape.mHeight) > manager.mHeight
      ) {
        return false; // its cells wrap: leave it to the full gather
      }
      const int x = std::max(x0, startX);
      const int z = std::max(z0, startZ);
      walkIndex = static_cast<std::uint32_t>((z - startZ) * countX + (x - startX));
      return true;
    }

    /**
     * A prop-family shape (SelectBucketArray: not a unit, a prop).
     */
    [[nodiscard]] bool IsPropShape(
      const CollisionShapeBase& shape
    ) noexcept
    {
      return (shape.mBucketFlags & 0x100u) == 0u && (shape.mBucketFlags & 0x200u) != 0u;
    }

    /**
     * `count` (at most 8) bits of `bits` from `first` on.
     */
    [[nodiscard]] std::uint32_t CellBits(
      const std::vector<std::uint64_t>& bits,
      const int first,
      const int count
    ) noexcept
    {
      const auto word = static_cast<std::size_t>(first >> 6);
      const int shift = first & 63;
      std::uint64_t value = bits[word] >> shift;
      if (shift + count > 64) {
        value |= bits[word + 1u] << (64 - shift);
      }
      return static_cast<std::uint32_t>(value) & ((1u << count) - 1u);
    }
  } // namespace

  bool COGRID_FirstCellWalkIndex(
    const EntityOccupationManager& manager,
    const CollisionDBRect& query,
    const CollisionShapeBase& shape,
    std::uint32_t& walkIndex
  ) noexcept
  {
    int startX = 0;
    int startZ = 0;
    int countX = 0;
    int countZ = 0;
    return PatrolWalkRect(manager, query, startX, startZ, countX, countZ) &&
      PatrolFirstCell(manager, shape, startX, startZ, countX, walkIndex);
  }

  bool COGRID_BoxHitsEntity(
    const moho::math::Box3f& box,
    const moho::math::AxisAlignedBox3f& bounds,
    const Entity& entity
  )
  {
    CollisionResult result{};
    return AxisAlignedBoundsOverlapEntityBounds(bounds, entity) && entity.CollisionExtents != nullptr &&
      entity.CollisionExtents->CollideBox(&box, &result);
  }

  bool COGRID_BoxMayHitWithin(
    const moho::math::Box3f& box,
    const moho::math::AxisAlignedBox3f& shapes
  ) noexcept
  {
    constexpr float kRoom = 1.0f; // far more than the rounding of coordinates on the largest map
    const moho::math::Vector3f half = (shapes.Max - shapes.Min) * 0.5f;
    const moho::math::Vector3f apart = (shapes.Max + shapes.Min) * 0.5f - box.Center;
    for (const int axis : {0, 2}) {
      const moho::math::Vector3f& along = box.Axis[axis];
      const float distance = platform::Abs(along.x * apart.x + along.y * apart.y + along.z * apart.z);
      const float reach = box.Extent[axis] + platform::Abs(along.x) * half.x + platform::Abs(along.y) * half.y +
        platform::Abs(along.z) * half.z + kRoom;
      if (distance > reach) { // never with a bound that is no number
        return false;
      }
    }
    return true;
  }

  bool EntityOccupationManager::PatrolAreaOf(
    const moho::math::Box3f& box,
    SPatrolArea& area
  ) const
  {
    area.mBox = box;
    area.mBounds = BuildAxisAlignedBoundsFromOrientedBox(box);
    (void)func_AABoxToRect(&area.mRect, area.mBounds);
    // A cell count that is no power of two links some shapes into the buckets of other cells.
    return std::has_single_bit(static_cast<std::uint32_t>(mLastIndex) + 1u) &&
      PatrolWalkRect(*this, area.mRect, area.mStartX, area.mStartZ, area.mCountX, area.mCountZ);
  }

  void EntityOccupationManager::BeginPropBlocks()
  {
    EnsurePropBlockStamps();
    const std::uint32_t generation = gPropPlaceGeneration.load(std::memory_order_relaxed);
    if (mPropBlocks.size() != mPropBlockStamps.size()) {
      mPropBlocks.assign(mPropBlockStamps.size(), {});
      mBlockProps.resize(mPropBlockStamps.size());
    } else if (mPropBlockGeneration != generation) {
      for (SPropBlock& block : mPropBlocks) {
        block.mFilled = false;
      }
    }
    mPropBlockGeneration = generation;
  }

  bool EntityOccupationManager::BeginUnitBlocks()
  {
    const bool again = mUnitSearchVersion == gUnitPlacesVersion;
    mUnitSearchVersion = gUnitPlacesVersion;
    if (!again || !sim_PatrolUnitBlocks) {
      return false;
    }
    if (mUnitBlocks.empty()) {
      const int blocksZ = (mHeight + (1 << kPropBlockShift) - 1) >> kPropBlockShift;
      mUnitBlocks.resize(static_cast<std::size_t>(PropBlocksInRow()) * static_cast<std::size_t>(blocksZ));
      mBlockUnits.resize(mUnitBlocks.size());
    }
    return true;
  }

  void EntityOccupationManager::FillUnitBlock(
    const std::uint32_t index,
    const UnitCountsFn counts
  )
  {
    const int blocksX = PropBlocksInRow();
    const int startX = (static_cast<int>(index) % blocksX) << kPropBlockShift;
    const int startZ = (static_cast<int>(index) / blocksX) << kPropBlockShift;
    const int countX = std::min(1 << kPropBlockShift, mWidth - startX);
    const int endZ = std::min(startZ + (1 << kPropBlockShift), mHeight);

    std::vector<SBlockUnit>& units = mBlockUnits[index];
    units.clear();
    constexpr float kMost = std::numeric_limits<float>::infinity();
    SUnitBlock block{.mPositions = {{kMost, kMost, kMost}, {-kMost, -kMost, -kMost}}, .mVersion = gUnitPlacesVersion};
    for (int z = startZ; z < endZ; ++z) {
      const int rowStart = startX + (z << mGridWidthShift);
      for (std::uint32_t cells = CellBits(mOccupiedBits[0], rowStart, countX); cells != 0u; cells &= cells - 1u) {
        const int cell = rowStart + std::countr_zero(cells);
        if (sim_GridUnitCellsCheck) {
          CheckUnitCell(cell);
        }
        ForEachUnitShape(cell, [&](CollisionShapeBase* const shape) {
          std::uint32_t first = 0u;
          if (
            PatrolFirstCell(*this, *shape, startX, startZ, countX, first) &&
            first != static_cast<std::uint32_t>((z - startZ) * countX + (cell - rowStart))
          ) {
            return; // taken at an earlier cell; one whose cells wrap is taken at each of them
          }
          Entity* const entity = CollisionShape<Entity>::OwnerOf(shape);
          if (!counts(*entity)) {
            return;
          }
          const moho::math::Vector3f& position = entity->mVarDat.mCurTransform.pos_;
          units.push_back({entity, position});
          block.mArmies |= mUnitArmyBits[static_cast<std::size_t>(cell)];
          // A coordinate that is no number moves nothing here; such a position is never the nearest.
          moho::math::AxisAlignedBox3f& places = block.mPositions;
          places.Min.x = position.x < places.Min.x ? position.x : places.Min.x;
          places.Min.y = position.y < places.Min.y ? position.y : places.Min.y;
          places.Min.z = position.z < places.Min.z ? position.z : places.Min.z;
          places.Max.x = position.x > places.Max.x ? position.x : places.Max.x;
          places.Max.y = position.y > places.Max.y ? position.y : places.Max.y;
          places.Max.z = position.z > places.Max.z ? position.z : places.Max.z;
        });
      }
    }
    mUnitBlocks[index] = block;
  }

  void EntityOccupationManager::FillPropBlock(
    const std::uint32_t index,
    const PropKindsFn kindsOf
  )
  {
    const int blocksX = PropBlocksInRow();
    const int startX = (static_cast<int>(index) % blocksX) << kPropBlockShift;
    const int startZ = (static_cast<int>(index) / blocksX) << kPropBlockShift;
    const int countX = std::min(1 << kPropBlockShift, mWidth - startX);
    const int endZ = std::min(startZ + (1 << kPropBlockShift), mHeight);

    std::vector<SBlockProp>& props = mBlockProps[index];
    props.clear();
    constexpr float kMost = std::numeric_limits<float>::infinity();
    constexpr moho::math::AxisAlignedBox3f kNothing{{kMost, kMost, kMost}, {-kMost, -kMost, -kMost}};
    SPropBlock block{.mPositions = kNothing, .mShapes = kNothing};
    // A bound that is no number moves nothing here; such a position is never the nearest.
    const auto widen = [](moho::math::AxisAlignedBox3f& bounds, const moho::math::Vector3f& low, const auto& high) {
      bounds.Min.x = low.x < bounds.Min.x ? low.x : bounds.Min.x;
      bounds.Min.y = low.y < bounds.Min.y ? low.y : bounds.Min.y;
      bounds.Min.z = low.z < bounds.Min.z ? low.z : bounds.Min.z;
      bounds.Max.x = high.x > bounds.Max.x ? high.x : bounds.Max.x;
      bounds.Max.y = high.y > bounds.Max.y ? high.y : bounds.Max.y;
      bounds.Max.z = high.z > bounds.Max.z ? high.z : bounds.Max.z;
    };
    for (int z = startZ; z < endZ; ++z) {
      const int rowStart = startX + (z << mGridWidthShift);
      for (std::uint32_t cells = CellBits(mOccupiedBits[1], rowStart, countX); cells != 0u; cells &= cells - 1u) {
        const int cell = rowStart + std::countr_zero(cells);
        for (const EntityCollisionCellNode* node = mPropBuckets[cell]; node != nullptr; node = node->next) {
          CollisionShapeBase* const shape = node->owner;
          std::uint32_t first = 0u;
          if (
            PatrolFirstCell(*this, *shape, startX, startZ, countX, first) &&
            first != static_cast<std::uint32_t>((z - startZ) * countX + (cell - rowStart))
          ) {
            continue; // taken at an earlier cell; one whose cells wrap is taken at each of them
          }
          Entity* const entity = CollisionShape<Entity>::OwnerOf(shape);
          const moho::math::Vector3f& position = entity->mVarDat.mCurTransform.pos_;
          const moho::math::AxisAlignedBox3f& bounds = entity->mAABox;
          const std::uint32_t kinds = kindsOf(*entity);
          if (kinds == 0u) {
            continue; // no patrol ever wants it
          }
          props.push_back({entity, position, kinds});
          block.mKinds |= kinds;
          widen(block.mPositions, position, position);
          if (bounds.Min.x <= bounds.Max.x && bounds.Min.y <= bounds.Max.y && bounds.Min.z <= bounds.Max.z) {
            widen(block.mShapes, bounds.Min, bounds.Max);
          } else { // no such box: never left out
            block.mShapes = {{-kMost, -kMost, -kMost}, {kMost, kMost, kMost}};
          }
        }
      }
    }
    block.mSerial = gPropPlaceSerial;
    block.mFilled = true;
    mPropBlocks[index] = block;
  }

  bool EntityOccupationManager::GatherMeetsPropFirst(
    const SPatrolArea& area,
    const Entity& a,
    const Entity& b
  ) const noexcept
  {
    std::uint32_t walkA = 0u;
    std::uint32_t walkB = 0u;
    (void)PatrolFirstCell(*this, a, area.mStartX, area.mStartZ, area.mCountX, walkA);
    (void)PatrolFirstCell(*this, b, area.mStartX, area.mStartZ, area.mCountX, walkB);
    if (walkA != walkB) {
      return walkA < walkB;
    }
    // In one cell the order of its list decides.
    const int cell = area.mStartX + static_cast<int>(walkA) % area.mCountX +
      ((area.mStartZ + static_cast<int>(walkA) / area.mCountX) << mGridWidthShift);
    const EntityCollisionCellNode* node = mPropBuckets[cell];
    const CollisionShapeBase* const shapeA = &a;
    const CollisionShapeBase* const shapeB = &b;
    while (node != nullptr && node->owner != shapeA && node->owner != shapeB) {
      node = node->next;
    }
    return node != nullptr && node->owner == shapeA;
  }

  void EntityOccupationManager::EnsurePropBlockStamps()
  {
    if (!mPropBlockStamps.empty()) {
      return;
    }
    const int blocksX = PropBlocksInRow();
    const int blocksZ = (mHeight + (1 << kPropBlockShift) - 1) >> kPropBlockShift;
    mPropBlockStamps.assign(static_cast<std::size_t>(blocksX) * static_cast<std::size_t>(blocksZ), 0u);
  }

  void EntityOccupationManager::StampPropCell(
    const int bucketIndex
  ) noexcept
  {
    if (mPropBlockStamps.empty() || mWidth <= 0) {
      return;
    }
    const int x = bucketIndex % mWidth;
    const int z = bucketIndex / mWidth;
    const int blocksX = PropBlocksInRow();
    const std::size_t index =
      static_cast<std::size_t>(z >> kPropBlockShift) * blocksX + static_cast<std::size_t>(x >> kPropBlockShift);
    if (index < mPropBlockStamps.size()) {
      mPropBlockStamps[index] = ++gPropPlaceSerial;
    }
  }

  bool sim_GatherAreaStamps = true;
  TConVar<bool> gTConVar_sim_GatherAreaStamps(
    "sim_GatherAreaStamps",
    "64-bit, with sim_MotionPrepass: a gather prepared on a sim worker is used while no unit or prop it could read "
    "changed in the blocks of grid cells it walked; off, any change on the map makes every unit gather again (same "
    "results).",
    &sim_GatherAreaStamps
  );

  SGatherStart EntityOccupationManager::BeginAreaStamps()
  {
    if (!sim_GatherAreaStamps || mWidth <= 0 || mHeight <= 0 || mWidth != 1 << mGridWidthShift) {
      EndAreaStamps();
      return {};
    }
    constexpr std::uint32_t kLastSerial = 1u << 30u; // far more room than one beat's changes need
    static std::uint32_t sPeriod = 0u;               // over all grids, so that no two periods look alike
    sPeriod += sPeriod == ~0u ? 2u : 1u;
    mAreaPeriod = sPeriod;
    mAreaRowShift = std::max(mGridWidthShift - kAreaBlockShift, 0);
    const std::size_t rows = (static_cast<std::size_t>(mHeight) + (1u << kAreaBlockShift) - 1u) >> kAreaBlockShift;
    const std::size_t stamps = (rows << mAreaRowShift) * 2u;
    if (mAreaStamps.size() != stamps || mAreaSerial >= kLastSerial) {
      mAreaStamps.assign(stamps, 0u);
      mAreaLast[0] = mAreaLast[1] = mAreaSerial = 0u;
    }
    mAreaStampsOn = true;
    return {.mPeriod = mAreaPeriod, .mSerial = mAreaSerial};
  }

  void EntityOccupationManager::StampAreaOf(
    const CollisionShapeBase& shape
  ) noexcept
  {
    if (!mAreaStampsOn || (shape.mBucketFlags & 0x300u) == 0u) {
      return;
    }
    const int kind = (shape.mBucketFlags & 0x100u) != 0u ? 0 : 1;
    const CellSpan cells = LinkedCells(shape, *this);
    int rowBase = static_cast<int>(shape.mStartX) + (static_cast<int>(shape.mStartZ) << mGridWidthShift);
    for (int row = 0; row < cells.height; ++row) {
      for (int col = 0; col < cells.width; ++col) {
        StampAreaCell((rowBase + col) & mLastIndex, kind);
      }
      rowBase += mWidth;
    }
  }

  SGatherArea EntityOccupationManager::AreaOf(
    const CollisionDBRect& rect
  ) const noexcept
  {
    int startX = 0;
    int startZ = 0;
    int countX = 0;
    int countZ = 0;
    if (!PatrolWalkRect(*this, rect, startX, startZ, countX, countZ)) {
      return {};
    }
    return {
      .mFirstX = startX >> kAreaBlockShift,
      .mFirstZ = startZ >> kAreaBlockShift,
      .mLastX = (startX + countX - 1) >> kAreaBlockShift,
      .mLastZ = (startZ + countZ - 1) >> kAreaBlockShift,
      .mKnown = true,
    };
  }

  bool EntityOccupationManager::AreaUnchanged(
    const SGatherArea& area,
    const EEntityType flags,
    const SGatherStart& start
  ) const noexcept
  {
    const std::uint32_t kinds = std::to_underlying(flags);
    if (!mAreaStampsOn || start.mPeriod != mAreaPeriod || !area.mKnown || (kinds & ~0x300u) != 0u) {
      return false; // the entity and projectile family has no stamps
    }
    const bool units = (kinds & 0x100u) != 0u && mAreaLast[0] > start.mSerial;
    const bool props = (kinds & 0x200u) != 0u && mAreaLast[1] > start.mSerial;
    if (!units && !props) {
      return true;
    }
    for (int z = area.mFirstZ; z <= area.mLastZ; ++z) {
      const std::uint32_t* const row = &mAreaStamps[(static_cast<std::size_t>(z) << mAreaRowShift) * 2u];
      for (int x = area.mFirstX; x <= area.mLastX; ++x) {
        if ((units && row[x * 2] > start.mSerial) || (props && row[(x * 2) + 1] > start.mSerial)) {
          return false;
        }
      }
    }
    return true;
  }

  SGatherArea COGrid::AreaOfBox(
    const moho::math::Box3f& box
  ) const noexcept
  {
    CollisionDBRect rect{};
    (void)func_AABoxToRect(&rect, BuildAxisAlignedBoundsFromOrientedBox(box));
    return mEntityOccupationManager.AreaOf(rect);
  }

  void COGrid::CheckPatrolSearch(
    const SPatrolArea& area,
    const scfa::core::FastVectorN<CollisionResult, 10>& fullHits,
    const EntityOccupationManager::PropKindsFn kindsOf,
    const bool readProps,
    const bool sameAnswer
  )
  {
    SPatrolCheckStats& stats = gPatrolCheckStats;
    EntityOccupationManager& manager = mEntityOccupationManager;
    int wrong = 0;
    // Every prop the full gather hits has to be in its first cell's block, as it is now, in a block a search looks at.
    for (const CollisionResult& hit : fullHits) {
      Entity& entity = *hit.sourceEntity;
      if (!readProps || !IsPropShape(entity) || kindsOf(entity) == 0u) {
        continue;
      }
      std::uint32_t walk = 0u;
      if (!PatrolFirstCell(manager, entity, area.mStartX, area.mStartZ, area.mCountX, walk)) {
        continue; // the search leaves it to the full gather
      }
      ++stats.mHits;
      constexpr int kShift = EntityOccupationManager::kPropBlockShift;
      const int x = area.mStartX + static_cast<int>(walk) % area.mCountX;
      const int z = area.mStartZ + static_cast<int>(walk) / area.mCountX;
      const auto index = static_cast<std::uint32_t>((z >> kShift) * manager.PropBlocksInRow() + (x >> kShift));
      const SPropBlock& block = manager.mPropBlocks[index];
      const moho::math::Vector3f& position = entity.mVarDat.mCurTransform.pos_;
      const auto kept = std::ranges::find(manager.mBlockProps[index], &entity, &SBlockProp::mEntity);
      const auto outside = [](const float value, const float low, const float high) {
        return value < low || value > high;
      };
      if (
        !block.mFilled || manager.mPropBlockStamps[index] > block.mSerial || kept == manager.mBlockProps[index].end() ||
        std::memcmp(&kept->mPosition, &position, sizeof(position)) != 0 || kept->mKinds != kindsOf(entity) ||
        (kept->mKinds & ~block.mKinds) != 0u || !COGRID_BoxMayHitWithin(area.mBox, block.mShapes) ||
        outside(position.x, block.mPositions.Min.x, block.mPositions.Max.x) ||
        outside(position.y, block.mPositions.Min.y, block.mPositions.Max.y) ||
        outside(position.z, block.mPositions.Min.z, block.mPositions.Max.z)
      ) {
        ++wrong;
      }
    }
    if (wrong != 0 || !sameAnswer) {
      ++stats.mMismatches;
      scfa::Logf(
        "PATROLCAND mismatch: %d of the full gather's %d hits are not kept as they are, %s answer",
        wrong,
        static_cast<int>(fullHits.end() - fullHits.begin()),
        sameAnswer ? "the same" : "another"
      );
    }
    stats.mReadProps += readProps ? 1 : 0;
    if ((++stats.mChecked & 0xFFFu) == 0u) {
      scfa::Logf(
        "PATROLCAND stats checked=%llu mismatches=%llu with-props=%llu hits=%llu unit-blocks=%llu",
        static_cast<unsigned long long>(stats.mChecked),
        static_cast<unsigned long long>(stats.mMismatches),
        static_cast<unsigned long long>(stats.mReadProps),
        static_cast<unsigned long long>(stats.mHits),
        static_cast<unsigned long long>(manager.mUnitBlockAnswers)
      );
    }
  }
#endif

  /**
   * Coarse AABB spatial query: gathers unmarked unit entities whose cached collision AABB overlaps `box` and appends
   * one CollisionResult (sourceEntity = entity) per hit.
   */
  void GatherUnmarkedUnitsInBox(
    COGrid& grid,
    const moho::math::AxisAlignedBox3f& box,
    scfa::core::FastVectorInline<CollisionResult>& into
  )
  {
    GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<Entity*>& gatheredEntities = gatherScratch.Get();
    const int gatheredCount = grid.GatherUnmarkedEntities(box, ENTITYTYPE_Unit, gatheredEntities, true);

    into.ResetStorageToInline();

    for (int index = 0; index < gatheredCount; ++index) {
      Entity* const candidate = gatheredEntities.start_[index];
      if (!AxisAlignedBoundsOverlapEntityBounds(box, *candidate)) {
        continue;
      }

      CollisionResult result{};
      result.sourceEntity = candidate;
      into.PushBack(result);
    }
  }

  /**
   * See the header declaration — footprint-AABB gather + per-candidate oriented
   * box intersection, first confirmed blocker wins.
   */
  bool COGrid::UnitIsBlocked(
    const SOCellPos& cellPos,
    COGrid& grid,
    Unit* const unit,
    const int mode
  )
  {
    // Query unit footprint drives both the gather AABB span and the later
    // oriented-box half-extents.
    const SFootprint& queryFootprint = unit->GetFootprint();
    const std::uint8_t sizeX = queryFootprint.mSizeX;
    const std::uint8_t sizeZ = queryFootprint.mSizeZ;
    const std::uint8_t maxSpan = (sizeX <= sizeZ) ? sizeZ : sizeX;

    moho::math::AxisAlignedBox3f box{};
    box.Min.x = static_cast<float>(cellPos.x);
    box.Max.x = static_cast<float>(cellPos.x + maxSpan);
    box.Min.y = -1000.0f;
    box.Max.y = 1000.0f;
    box.Min.z = static_cast<float>(cellPos.z);
    box.Max.z = static_cast<float>(cellPos.z + maxSpan);

    GatherScratch<CollisionResult, kUnitBlockedInlineCapacity, 10> nearbyScratch{};
    scfa::core::FastVectorInline<CollisionResult>& nearbyUnits = nearbyScratch.Get();
    GatherUnmarkedUnitsInBox(grid, box, nearbyUnits);
    if (nearbyUnits.empty()) {
      return false; // the loop below would not run; skip building the query box
    }

    // Loop-invariant, but every input is fixed for the whole loop - `box` is
    // local, and nothing in the loop writes `unit`'s blueprint or alt-footprint
    // flags, so `unit->GetFootprint()` (a pure read; it already succeeded
    // above) returns this same `queryFootprint`. The float expressions are
    // unchanged.
    const bool queryIgnoresStructures = (static_cast<std::uint8_t>(queryFootprint.mFlags) &
                                         static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) != 0u;

    // Precise oriented-box intersection using the query unit's footprint
    // half-extents (X, 1000, Z), centered on the query box XZ midpoint.
    const moho::math::Vector3f boxCenter{(box.Max.x + box.Min.x) * 0.5f, 0.0f, (box.Max.z + box.Min.z) * 0.5f};
    const moho::math::Box3f queryBox(
      boxCenter,
      moho::math::Vector3f{1.0f, 0.0f, 0.0f},
      moho::math::Vector3f{0.0f, 1.0f, 0.0f},
      moho::math::Vector3f{0.0f, 0.0f, 1.0f},
      static_cast<float>(queryFootprint.mSizeX) * 0.5f,
      1000.0f,
      static_cast<float>(queryFootprint.mSizeZ) * 0.5f
    );

    for (const CollisionResult& hit : nearbyUnits) {
      Entity* const source = hit.sourceEntity;
      Unit* const candidate = source ? source->IsUnit() : nullptr;
      if (candidate == nullptr) {
        continue;
      }

      const ELayer candidateLayer = candidate->mVarDat.mLayerMask;
      if (candidateLayer == LAYER_Land) {
        // Land candidate: skip only when the query ignores structures but the
        // candidate does not (asymmetric ignore); otherwise run the pair test.
        const bool candidateIgnoresStructures =
          (static_cast<std::uint8_t>(candidate->GetFootprint().mFlags) &
           static_cast<std::uint8_t>(EFootprintFlags::FPFLAG_IgnoreStructures)) != 0u;
        if (queryIgnoresStructures && !candidateIgnoresStructures) {
          continue;
        }
      } else if (candidateLayer == LAYER_Air || candidateLayer == LAYER_Sub) {
        // Airborne / submerged candidates never block a footprint placement.
        continue;
      }

      Unit* const other = candidate->IsUnit();
      const bool formationDiffers = unit->IsUnitState(UNITSTATE_Attacking) || other->IsUnitState(UNITSTATE_Attacking) ||
        !unit->mInfoCache.HasFormation() || unit->mInfoCache.FormationKey() != other->mInfoCache.FormationKey();
      if (!formationDiffers || func_IsSourceUnit(mode, *unit, other)) {
        continue;
      }

      // Immobile / tiny-footprint candidates block outright.
      if (!other->IsMobile()) {
        return true;
      }
      if (other->GetMaxFootprintSize() <= 1) {
        return true;
      }

      CollisionResult pairResult{};
      if (other->Intersects(queryBox, &pairResult)) {
        return true;
      }
    }

    return false;
  }

  /**
   * Rotates a vector by a quaternion (defined in Sim.cpp) — same free helper the
   * sibling manipulator/formation TUs forward-declare.
   */
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);

  /**
   * Quaternion rotating a movement direction 90 degrees about +Y (built from a
   * 45-degree half-angle) — quat_45deg1 (register_quat_45deg1). Stored (w, x,
   * y, z): cos(pi/4)=sin(pi/4)=0.70710677.
   */
  constexpr moho::math::Quaternionf kSweptPathCrossRotation{0.70710677f, 0.0f, 0.70710677f, 0.0f};

  /**
   * Sweeps the moving unit's footprint from `fromCenter` to `toCenter` as an oriented box (width = blueprint size,
   * length = segment length, cross axis = direction rotated 90 degrees about Y) and reports whether any nearby mobile.
   */
  [[nodiscard]] bool SweptPathBlockedByUnit(
    COGrid& grid,
    Unit* const unit,
    const moho::math::Vector3f& fromCenter,
    const moho::math::Vector3f& toCenter,
    const int mode
  )
  {
    assert(unit != nullptr && "SweptPathBlockedByUnit: the moving unit is required");
    if (fromCenter == toCenter) {
      // Endpoints coincide — nothing to sweep.
      return false;
    }

    // `NormalizeVectorInto` -- zero only at length 0.
    const moho::math::Vector3f segment{toCenter.x - fromCenter.x, 0.0f, toCenter.z - fromCenter.z};
    moho::math::Vector3f direction{};
    (void)NormalizeVectorInto(&direction, segment);

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const moho::math::Vector3f center{
      (fromCenter.x + toCenter.x) * 0.5f, (fromCenter.y + toCenter.y) * 0.5f, (fromCenter.z + toCenter.z) * 0.5f
    };

    moho::math::Vector3f crossAxis;
    (void)MultQuadVec(&crossAxis, &direction, &kSweptPathCrossRotation);

    const float dx = fromCenter.x - toCenter.x;
    const float dz = fromCenter.z - toCenter.z;
    const float halfLength = std::sqrt((dz * dz) + (dx * dx)) * 0.5f;

    const moho::math::Box3f sweptBox(
      center,
      crossAxis,
      moho::math::Vector3f{0.0f, 1.0f, 0.0f},
      direction,
      static_cast<float>(blueprint->mSizeX) * 0.55555558f,
      1000.0f,
      halfLength
    );

    // Changed in our engine implementation (sim_SweptProbeEarlyOut): the answer is "some
    // candidate passes every test", and every test below only reads state, so the cheap unit
    // tests run before the box overlap and the first blocker ends the scan. Same candidates, same
    // tests, same answer as collecting every hit through CollectEntitiesInBox first.
    if (sim_SweptProbeEarlyOut) {
      const moho::math::AxisAlignedBox3f queryBounds = BuildAxisAlignedBoundsFromOrientedBox(sweptBox);
      GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
      scfa::core::FastVectorInline<Entity*>& gathered = gatherScratch.Get();
      const int gatheredCount = grid.GatherUnmarkedEntities(queryBounds, ENTITYTYPE_Unit, gathered, true);
      CollisionResult collisionResult{};
      for (int index = 0; index < gatheredCount; ++index) {
        Entity* const source = gathered.start_[index];
        if (source == nullptr || !AxisAlignedBoundsOverlapEntityBounds(queryBounds, *source)) {
          continue;
        }
        CColPrimitiveBase* const collisionPrimitive = source->CollisionExtents;
        Unit* const candidate = source->IsUnit();
        if (collisionPrimitive == nullptr || candidate == nullptr) {
          continue;
        }
        const ELayer candidateLayer = candidate->mVarDat.mLayerMask;
        if (candidateLayer == LAYER_Air || candidateLayer == LAYER_Sub) {
          continue;
        }
        if (unit->IsSameFormationLayerWith(candidate) || func_IsSourceUnit(mode, *unit, candidate)) {
          continue;
        }
        if (collisionPrimitive->CollideBox(&sweptBox, &collisionResult)) {
          return true;
        }
      }
      return false;
    }

    scfa::core::FastVectorN<CollisionResult, 10> hits{};
    grid.CollectEntitiesInBox(hits, ENTITYTYPE_Unit, sweptBox);

    for (const CollisionResult& hit : hits) {
      Entity* const source = hit.sourceEntity;
      Unit* const candidate = source ? source->IsUnit() : nullptr;
      if (candidate == nullptr) {
        continue;
      }
      const ELayer candidateLayer = candidate->mVarDat.mLayerMask;
      if (candidateLayer == LAYER_Air || candidateLayer == LAYER_Sub) {
        continue;
      }
      if (!unit->IsSameFormationLayerWith(candidate) && !func_IsSourceUnit(mode, *unit, candidate)) {
        return true;
      }
    }

    return false;
  }

  /**
   * Tests whether `unit` can occupy the transition from `fromCell` to `toCell`. For a same-cell move it defers to
   * COGrid::UnitIsBlocked; otherwise it sweeps the footprint between the two cell centres (SweptPathBlockedByUnit).
   */
  bool PathTransitionBlocked(
    const SOCellPos& toCell,
    const SOCellPos& fromCell,
    COGrid& grid,
    Unit* const unit,
    const int mode
  )
  {
    if (fromCell.x == toCell.x && fromCell.z == toCell.z) {
      return COGrid::UnitIsBlocked(fromCell, grid, unit, mode);
    }

    const SFootprint& footprint = unit->GetFootprint();
    const float halfSizeX = static_cast<float>(footprint.mSizeX) * 0.5f;
    const float halfSizeZ = static_cast<float>(footprint.mSizeZ) * 0.5f;

    const moho::math::Vector3f fromCenter{
      halfSizeX + static_cast<float>(fromCell.x), 0.0f, halfSizeZ + static_cast<float>(fromCell.z)
    };
    const moho::math::Vector3f toCenter{
      halfSizeX + static_cast<float>(toCell.x), 0.0f, halfSizeZ + static_cast<float>(toCell.z)
    };

    return SweptPathBlockedByUnit(grid, unit, fromCenter, toCenter, mode);
  }

  /**
   * Gathers unmarked candidate entities in one sphere bounds lane, then appends per-entity sphere collision results.
   * For larger radii, first accepts entities whose cached bounds overlap a reduced inner box (0.707r).
   */
  void COGrid::ForAllEntitiesIterator(
    scfa::core::FastVectorInline<CollisionResult>& outCollisions,
    const EEntityType flags,
    const moho::math::Sphere3f& sphere
  )
  {
    const moho::math::AxisAlignedBox3f queryBounds = BuildAxisAlignedBoundsFromSphere(sphere);
    constexpr float kInnerBoundsScale = 0.70700002f;
#if SCFA_ARCH_64BIT
    if (flags == ENTITYTYPE_Unit && mEntityOccupationManager.mUnitCells.IsOn()) { // sim_GridUnitCells
      outCollisions.ResetStorageToInline();
      const auto around = [&sphere](const float reach) {
        return BuildAxisAlignedBoundsFromSphere({sphere.Center, reach});
      };
      const moho::math::AxisAlignedBox3f inner = around(sphere.Radius * kInnerBoundsScale);
      const moho::math::AxisAlignedBox3f outer = around(sphere.Radius + 1.0f); // far more than the rounding
      CollisionDBRect rect{};
      (void)func_AABoxToRect(&rect, queryBounds);
      CollisionResult result{};
      const auto test = [&](const CUnitCells::SUnit&, const CUnitCells::SPlace& place) {
        Entity* const candidate = CollisionShape<Entity>::OwnerOf(place.mShape);
        if (!(sphere.Radius > 3.0f) || !BoundsOverlap(inner, place.mBounds)) {
          const bool apart = !BoundsOverlap(outer, place.mBounds);
          if (apart && !sim_GridUnitCellsCheck) {
            return;
          }
          const CColPrimitiveBase* const primitive = candidate->CollisionExtents;
          if (primitive == nullptr || !primitive->CollideSphere(&sphere, &result)) {
            return;
          }
          if (apart) {
            EntityOccupationManager::NoteUnitCells(false, "a unit apart from a sphere touches it", rect);
          }
        }
        result.sourceEntity = candidate;
        outCollisions.PushBack(result);
      };
      (void)mEntityOccupationManager.ForEachUnitInRect(rect, 0u, test);
      return;
    }
#endif

    GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<Entity*>& gatheredEntities = gatherScratch.Get();
    const int gatheredCount = GatherUnmarkedEntities(queryBounds, flags, gatheredEntities);

    outCollisions.ResetStorageToInline();

    CollisionResult collisionResult{};
    if (!(sphere.Radius > 3.0f)) {
      for (int index = 0; index < gatheredCount; ++index) {
        Entity* const candidate = gatheredEntities.start_[index];
        if (candidate == nullptr) {
          continue;
        }

        CColPrimitiveBase* const collisionPrimitive = candidate->CollisionExtents;
        if (collisionPrimitive == nullptr || !collisionPrimitive->CollideSphere(&sphere, &collisionResult)) {
          continue;
        }

        collisionResult.sourceEntity = candidate;
        outCollisions.PushBack(collisionResult);
      }
      return;
    }

    const float innerRadius = sphere.Radius * kInnerBoundsScale;
    moho::math::AxisAlignedBox3f innerBounds{};
    innerBounds.Min.x = sphere.Center.x - innerRadius;
    innerBounds.Min.y = sphere.Center.y - innerRadius;
    innerBounds.Min.z = sphere.Center.z - innerRadius;
    innerBounds.Max.x = sphere.Center.x + innerRadius;
    innerBounds.Max.y = sphere.Center.y + innerRadius;
    innerBounds.Max.z = sphere.Center.z + innerRadius;

    for (int index = 0; index < gatheredCount; ++index) {
      Entity* const candidate = gatheredEntities.start_[index];
      if (candidate == nullptr) {
        continue;
      }

      // (This site used to test containment)
      if (AxisAlignedBoundsOverlapEntityBounds(innerBounds, *candidate)) {
        collisionResult.sourceEntity = candidate;
        outCollisions.PushBack(collisionResult);
        continue;
      }

      CColPrimitiveBase* const collisionPrimitive = candidate->CollisionExtents;
      if (collisionPrimitive == nullptr || !collisionPrimitive->CollideSphere(&sphere, &collisionResult)) {
        continue;
      }

      collisionResult.sourceEntity = candidate;
      outCollisions.PushBack(collisionResult);
    }
  }

  void COGrid::GetEntityCollisionsInLine(
    scfa::core::FastVectorN<EntityLineCollision, 10>& outCollisions,
    const moho::math::Vector3f& lineStart,
    const moho::math::Vector3f& lineEnd
  )
  {
    GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<Entity*>& gatheredEntities = gatherScratch.Get();
    const std::int32_t gatheredCount =
      GatherUnmarkedEntitiesInLine(mEntityOccupationManager, gatheredEntities, lineStart, lineEnd);

    outCollisions.ResetStorageToInline();

    for (std::int32_t index = 0; index < gatheredCount; ++index) {
      Entity* const candidate = gatheredEntities.start_[index];
      if (candidate == nullptr) {
        continue;
      }

      CColPrimitiveBase* const collisionPrimitive = candidate->CollisionExtents;
      if (collisionPrimitive == nullptr) {
        continue;
      }

      CollisionSegmentResult collisionResult{};
      if (!collisionPrimitive->CollideLine(&lineStart, &lineEnd, &collisionResult)) {
        continue;
      }

      EntityLineCollision resultEntry{};
      resultEntry.entity = candidate;
      resultEntry.direction = collisionResult.direction;
      resultEntry.position = collisionResult.position;
      resultEntry.distanceFromLineStart = collisionResult.distanceFromLineStart;
      outCollisions.PushBack(resultEntry);
    }
  }

  /**
   * Returns `true` when `this` and `other` differ in any lane.
   */
  bool CollisionDBRect::NotEqual(
    const CollisionDBRect& other
  ) const noexcept
  {
    return other.mStartX != mStartX || other.mWidth != mWidth || other.mStartZ != mStartZ || other.mHeight != mHeight;
  }

  /**
   * Quantizes a world-space `scfa::Rect2f` into a 16-bit cell-space `CollisionDBRect` by right-shifting each corner by
   * 2 (4-world-unit cells: `kWorldToCollisionCellShift`), clamping the start corners into `[0, 0xFFFF]`.
   */
  CollisionDBRect* func_Rect2fToInt16(
    CollisionDBRect* const out,
    const scfa::Rect2f& rect
  )
  {
    constexpr int kCollisionCellMaxValue = 0xFFFF;

    int startX = fa::TruncateToInt(rect.x0) >> 2;
    int startZ = fa::TruncateToInt(rect.z0) >> 2;
    int endX = (fa::TruncateToInt(rect.x1) + 3) >> 2;
    int endZ = (fa::TruncateToInt(rect.z1) + 3) >> 2;

    if (startX >= kCollisionCellMaxValue) {
      startX = kCollisionCellMaxValue;
    }
    if (startX < 0) {
      startX = 0;
    }
    out->mStartX = static_cast<std::uint16_t>(startX);

    if (startZ >= kCollisionCellMaxValue) {
      startZ = kCollisionCellMaxValue;
    }
    if (startZ < 0) {
      startZ = 0;
    }
    out->mStartZ = static_cast<std::uint16_t>(startZ);

    int widthRemaining = kCollisionCellMaxValue - startX;
    int widthRequested = endX - startX;
    if (widthRequested >= widthRemaining) {
      widthRequested = widthRemaining;
    }
    if (widthRequested < 1) {
      widthRequested = 1;
    }
    out->mWidth = static_cast<std::uint16_t>(widthRequested);

    int heightRemaining = kCollisionCellMaxValue - startZ;
    int heightRequested = endZ - startZ;
    if (heightRequested >= heightRemaining) {
      heightRequested = heightRemaining;
    }
    if (heightRequested < 1) {
      heightRequested = 1;
    }
    out->mHeight = static_cast<std::uint16_t>(heightRequested);

    return out;
  }

  /**
   * Quantizes the X/Z footprint of a world-space axis-aligned box into a cell-space `CollisionDBRect`. Only the X and Z
   * lanes are read; the Y extent plays no part.
   */
  CollisionDBRect* func_AABoxToRect(
    CollisionDBRect* const out,
    const moho::math::AxisAlignedBox3f& box
  )
  {
    const int minCellX = fa::FloorToIntX87(box.Min.x) >> kWorldToCollisionCellShift;
    const int minCellZ = fa::FloorToIntX87(box.Min.z) >> kWorldToCollisionCellShift;
    const int maxCellX = (fa::CeilToIntX87(box.Max.x) + 3) >> kWorldToCollisionCellShift;
    const int maxCellZ = (fa::CeilToIntX87(box.Max.z) + 3) >> kWorldToCollisionCellShift;

    out->mStartX = ClampCollisionCellStartToU16(minCellX);
    out->mStartZ = ClampCollisionCellStartToU16(minCellZ);
    out->mWidth = ClampCollisionCellExtentToU16(maxCellX - static_cast<int>(out->mStartX), out->mStartX);
    out->mHeight = ClampCollisionCellExtentToU16(maxCellZ - static_cast<int>(out->mStartZ), out->mStartZ);
    return out;
  }

  /**
   * Returns `true` when `rect` intersects any live non-mobile unit's skirt rectangle, the boolean is "has blocking
   * unit", not "rect is free".
   */
  bool COGrid_RectHasBlockingUnit(
    const scfa::Rect2f& rect,
    COGrid& grid
  )
  {
    CollisionDBRect cellRect{};
    (void)func_Rect2fToInt16(&cellRect, rect);

    GatherScratch<CollisionShapeBase*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<CollisionShapeBase*>& gatheredSpans = gatherScratch.Get();
    (void)grid.mEntityOccupationManager.GatherUnmarkedUnitsInRect(gatheredSpans, cellRect, ENTITYTYPE_Unit);

    // Each gathered shape is the `CollisionShape<Entity>` base of its entity.
    const int gatheredCount = static_cast<int>(gatheredSpans.end_ - gatheredSpans.start_);
    for (int index = 0; index < gatheredCount; ++index) {
      auto* const spanPtr = gatheredSpans.start_[index];
      if (spanPtr == nullptr) {
        continue;
      }

      Entity* const ownerEntity = CollisionShape<Entity>::OwnerOf(spanPtr);

      Unit* const ownerUnit = ownerEntity->IsUnit();
      if (ownerUnit == nullptr) {
        continue;
      }
      if (ownerUnit->IsMobile()) {
        continue;
      }

      const moho::math::Vector3f& unitPosition = ownerUnit->GetPosition();
      const SCoordsVec2 unitPosXZ{unitPosition.x, unitPosition.z};
      const RUnitBlueprint* const unitBlueprint = ownerUnit->GetBlueprint();
      const scfa::Rect2f unitSkirtRect = unitBlueprint->GetSkirtRect(unitPosXZ);

      if (
        unitSkirtRect.x1 > rect.x0 && rect.x1 > unitSkirtRect.x0 && unitSkirtRect.z1 > rect.z0 &&
        rect.z1 > unitSkirtRect.z0 && rect.x1 > rect.x0 && !(rect.z0 >= rect.z1) &&
        unitSkirtRect.x1 > unitSkirtRect.x0 && !(unitSkirtRect.z0 >= unitSkirtRect.z1)
      ) {
        return true;
      }
    }
    return false;
  }

  CollisionDBRect COGRID_AroundPointRect(
    const moho::math::Vector3f& center,
    const float radius
  )
  {
    const moho::math::AxisAlignedBox3f queryBounds{
      moho::math::Vector3f{center.x - radius, -10000.0f, center.z - radius},
      moho::math::Vector3f{center.x + radius, 10000.0f, center.z + radius},
    };
    CollisionDBRect rect{};
    (void)func_AABoxToRect(&rect, queryBounds);
    return rect;
  }

// GUARDED(sim-parity): equal results, shown by OccupationManagerGather.AroundPointCellsHoldTheUnitsAGatherFinds
#if SCFA_ARCH_64BIT
  bool COGRID_AroundPointCells(
    const EntityOccupationManager& grid,
    const moho::math::Vector3f& center,
    const float radius,
    SAroundPointCells& cells
  )
  {
    cells.mGrid = &grid;
    return PatrolWalkRect(
      grid, COGRID_AroundPointRect(center, radius), cells.mStartX, cells.mStartZ, cells.mCountX, cells.mCountZ
    );
  }

  std::size_t SAroundPointCells::CountWithUnits(
    const std::size_t limit
  ) const noexcept
  {
    std::size_t count = 0u;
    const std::vector<std::uint64_t>& bits = mGrid->mOccupiedBits[0];
    for (int row = 0; row < mCountZ && count < limit; ++row) {
      const int first = mStartX + ((mStartZ + row) << mGrid->mGridWidthShift);
      const int end = first + mCountX;
      for (int word = first >> 6; (word << 6) < end; ++word) {
        std::uint64_t cells = bits[static_cast<std::size_t>(word)];
        const int wordStart = word << 6;
        if (wordStart < first) {
          cells &= ~0ull << (first - wordStart);
        }
        if (end - wordStart < 64) {
          cells &= (1ull << (end - wordStart)) - 1u;
        }
        count += static_cast<std::size_t>(std::popcount(cells));
      }
    }
    return count;
  }
#else
  bool COGRID_AroundPointCells(
    const EntityOccupationManager&,
    const moho::math::Vector3f&,
    float,
    SAroundPointCells&
  )
  {
    return false;
  }

  std::size_t SAroundPointCells::CountWithUnits(
    std::size_t
  ) const noexcept
  {
    return 0u;
  }
#endif

  bool SAroundPointCells::HoldUnit(
    const CollisionShapeBase& shape
  ) const noexcept
  {
    if (shape.mSpatialGrid != mGrid || (shape.mBucketFlags & 0x100u) == 0u) {
      return false;
    }
    // Cell by cell, as Add links them: a unit past the map's edge has cells that wrap into other rows.
    for (int row = 0; row < static_cast<int>(shape.mHeight); ++row) {
      for (int col = 0; col < static_cast<int>(shape.mWidth); ++col) {
        const int cell = (static_cast<int>(shape.mStartX) + col +
                          ((static_cast<int>(shape.mStartZ) + row) << mGrid->mGridWidthShift)) &
          mGrid->mLastIndex;
        const int x = (cell & (mGrid->mWidth - 1)) - mStartX;
        const int z = (cell >> mGrid->mGridWidthShift) - mStartZ;
        if (x >= 0 && x < mCountX && z >= 0 && z < mCountZ) {
          return true;
        }
      }
    }
    return false;
  }

  /**
   * Collects entities of `type` whose XZ distance to `center` is within `radius` into `outResults` (one
   * `CollisionResult` per hit, `sourceEntity` set).
   */
  void EntitiesAroundPoint(
    scfa::core::FastVectorN<CollisionResult, 10>& outResults,
    const float radius,
    COGrid& grid,
    const EEntityType type,
    const moho::math::Vector3f& center,
    const std::uint64_t skipArmies
  )
  {
    const float radiusSquared = radius * radius;

    const CollisionDBRect gatherRect = COGRID_AroundPointRect(center, radius);

#if SCFA_ARCH_64BIT
    if (type == ENTITYTYPE_Unit && grid.mEntityOccupationManager.mUnitCells.IsOn()) { // sim_GridUnitCells
      outResults.ResetStorageToInline();
      CollisionResult result{};
      const auto take = [&](const CUnitCells::SUnit&, const CUnitCells::SPlace& place) {
        result.sourceEntity = CollisionShape<Entity>::OwnerOf(place.mShape);
        const moho::math::Vector3f& position = result.sourceEntity->mVarDat.mCurTransform.pos_;
        const float deltaX = position.x - center.x;
        const float deltaZ = position.z - center.z;
        if (radiusSquared > (deltaX * deltaX) + (deltaZ * deltaZ)) {
          outResults.push_back(result);
        }
      };
      (void)grid.mEntityOccupationManager.ForEachUnitInRect(gatherRect, skipArmies, take);
      return;
    }
#endif

    GatherScratch<Entity*, kGatherInlineCapacity, kGatherBinaryCapacity> gatherScratch{};
    scfa::core::FastVectorInline<Entity*>& gatheredEntities = gatherScratch.Get();
    grid.mEntityOccupationManager.GatherUnmarkedEntities(gatheredEntities, gatherRect, type, skipArmies);

    // Release any escaped heap storage and rebind to the inline window before
    // repopulating (binary frees the heap buffer and restores the inline
    // start/cap sentinel, then sets end == start).
    outResults.ResetStorageToInline();
    // Changed in our engine implementation: room for every gathered entity up front, so a
    // dense blob fills one block instead of growing 10, 20, 40, ... with a copy each time. The
    // results are the same; only the allocations differ (as with kGatherInlineCapacity).
    if (sim_GatherReserve) {
      outResults.reserve(gatheredEntities.size());
    }

    CollisionResult hit{};
    for (Entity* const entity : gatheredEntities) {
      const float deltaX = entity->mVarDat.mCurTransform.pos_.x - center.x;
      const float deltaZ = entity->mVarDat.mCurTransform.pos_.z - center.z;
      if (!(radiusSquared > (deltaX * deltaX) + (deltaZ * deltaZ))) {
        continue;
      }

      hit.sourceEntity = entity;
      outResults.push_back(hit);
    }
  }
} // namespace moho

namespace
{
  struct COGridTypeInfoBootstrap
  {
    COGridTypeInfoBootstrap()
    {
      (void)moho::register_COGridTypeInfo();
    }
  };

  [[maybe_unused]] COGridTypeInfoBootstrap gCOGridTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_COGridTypeInfo_dc0e5e,
  moho::register_COGridTypeInfo
)
