// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/BitArray2D.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Vector.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/sim/CollisionShape.h"
#include "moho/sim/FootprintFits.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/UnitCells.h"
#include "platform/PlatformDefines.h"
#include "moho/math/Sphere3.h"
#include "moho/math/Vector3.h"
#include "moho/math/AxisAlignedBox3.h"

namespace moho
{
  class Entity;
  class Unit;
  struct SOCellPos;
  class Sim;

  enum EEntityType : std::uint32_t
  {
    ENTITYTYPE_Unit = 0x0100,
    ENTITYTYPE_Prop = 0x0200,
    /**
     * `Projectile::Projectile` passes 0x400 to the Entity ctor and
     * `CAiAttackerImpl::TrackToTarget` gathers projectiles with 0x400; the
     * script-created `Entity(LuaObject, ...)` ctor registers 0x800.
     */
    ENTITYTYPE_Projectile = 0x0400,
    ENTITYTYPE_Entity = 0x0800,
  };

  struct EntityLineCollision
  {
    Entity* entity;
    moho::math::Vector3f direction;
    moho::math::Vector3f position;
    float distanceFromLineStart;
  };

  /**
   * Added in our engine implementation (`sim_ParallelTargetGather`): counts what could change which units a gather
   * finds: a unit entering or leaving a grid cell, and an entity's position advancing. Sim thread only.
   */
  extern std::uint64_t gUnitPlacesVersion;

  /**
   * Added in our engine implementation (64-bit builds): a target search skips grid cells whose units all belong
   * to its army's allies.
   */
  extern bool sim_TargetSkipAllyCells;
  /**
   * With sim_TargetSkipAllyCells, also gather in full and log a TARGETSKIP mismatch when the non-ally units differ.
   */
  extern bool sim_TargetSkipAllyCellsCheck;

  /**
   * Added in our engine implementation (64-bit builds): the grid keeps the units of its cells in `CUnitCells` instead
   * of a list for each cell.
   */
  extern bool sim_GridUnitCells;
  /**
   * With sim_GridUnitCells, keep the lists too and compare both in every search (GRIDCELLS mismatch lines).
   */
  extern bool sim_GridUnitCellsCheck;

  struct BVIntSet;
  /**
   * Added in our engine implementation (sim_TargetSkipAllyCells): the armies of `allies` below index 63 as one bit
   * each, the mask a target gather skips with (bit 63, armies past 62 and units without an army, never skipped).
   */
  [[nodiscard]] std::uint64_t COGRID_AllyArmyBits(const BVIntSet& allies) noexcept;

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): counts the prop changes stamped into
   * `mPropBlockStamps`.
   */
  extern std::uint32_t gPropPlaceSerial;
  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): moves when every kept prop block is out of date at
   * once: the buckets were relinked, or a prop blueprint was registered again.
   */
  extern std::atomic<std::uint32_t> gPropPlaceGeneration;
  extern bool sim_PatrolCandidates;
  extern bool sim_PatrolCandidatesCheck;
  extern bool sim_PatrolUnitBlocks;

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): what a prop's blueprint offers a patrol, as bits.
   */
  enum EPropKind : std::uint32_t
  {
    PROPKIND_Reclaimable = 1u << 0u,
    PROPKIND_Energy = 1u << 1u, // reclaimable, and holds energy
    PROPKIND_Mass = 1u << 2u,   // reclaimable, and holds mass
  };

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): a prop linked into a block of 8 x 8 cells. It can't
   * move or change its shape without a stamp of its blocks, so its position is kept with it.
   */
  struct SBlockProp
  {
    Entity* mEntity;
    moho::math::Vector3f mPosition;
    std::uint32_t mKinds; // EPropKind bits
  };

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): what the props of one block of 8 x 8 cells share.
   */
  struct SPropBlock
  {
    moho::math::AxisAlignedBox3f mPositions; // around their positions
    moho::math::AxisAlignedBox3f mShapes;    // around their collision bounds
    std::uint32_t mKinds = 0u;               // all their EPropKind bits
    std::uint32_t mSerial = 0u;              // `gPropPlaceSerial` when it was filled
    bool mFilled = false;
  };

  /**
   * Added in our engine implementation (`sim_PatrolUnitBlocks`): a unit linked into a block of 8 x 8 cells.
   */
  struct SBlockUnit
  {
    Entity* mEntity;
    moho::math::Vector3f mPosition;
  };

  /**
   * Added in our engine implementation (`sim_PatrolUnitBlocks`): what the units of one block of 8 x 8 cells share.
   */
  struct SUnitBlock
  {
    moho::math::AxisAlignedBox3f mPositions{};  // around their positions
    std::uint64_t mArmies = 0u;                 // their `UnitArmyBit`s; 0: no unit of use
    std::uint64_t mVersion = ~std::uint64_t{0}; // `gUnitPlacesVersion` when it was filled
  };

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): the search box of one patrol leg and its cells.
   */
  struct SPatrolArea
  {
    moho::math::Box3f mBox{};
    moho::math::AxisAlignedBox3f mBounds{};
    CollisionDBRect mRect{};
    int mStartX = 0;
    int mStartZ = 0;
    int mCountX = 0;
    int mCountZ = 0;
  };

  /**
   * Added in our engine implementation (`sim_GatherAreaStamps`): the blocks of cells a gather walks, first to last.
   */
  struct SGatherArea
  {
    std::int32_t mFirstX = 0;
    std::int32_t mFirstZ = 0;
    std::int32_t mLastX = -1;
    std::int32_t mLastZ = -1;
    bool mKnown = false; // false: the walk wraps at the grid's edge
  };

  /**
   * Added in our engine implementation (`sim_GatherAreaStamps`): the moment a gather was prepared.
   */
  struct SGatherStart
  {
    std::uint32_t mPeriod = 0u; // 0: the grid kept no stamps
    std::uint32_t mSerial = 0u;
  };

  /**
   * Added in our engine implementation: a prepared gather stays good while nothing changed in the cells it walked.
   */
  extern bool sim_GatherAreaStamps;

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): `CollectEntitiesInBox`'s two tests of one candidate.
   */
  [[nodiscard]] bool
  COGRID_BoxHitsEntity(const moho::math::Box3f& box, const moho::math::AxisAlignedBox3f& bounds, const Entity& entity);

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): where a row-by-row gather of `query` (with
   * `GatherUnmarkedInRect`'s clamps) takes `shape`: the walk position of the shape's first cell inside the walked rect.
   */
  [[nodiscard]] bool COGRID_FirstCellWalkIndex(
    const EntityOccupationManager& manager,
    const CollisionDBRect& query,
    const CollisionShapeBase& shape,
    std::uint32_t& walkIndex
  ) noexcept;

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): false only when no shape within `shapes` can hit
   * `box`: one of the box's two level axes separates them, with room for rounding.
   */
  [[nodiscard]] bool
  COGRID_BoxMayHitWithin(const moho::math::Box3f& box, const moho::math::AxisAlignedBox3f& shapes) noexcept;
#endif

  struct EntityOccupationManager
  {
    std::int32_t mWidth;
    std::int32_t mHeight;
    std::int32_t mLastIndex;
    std::int32_t mGridWidthShift;
    EntityCollisionCellNode** mUnitBuckets;
    EntityCollisionCellNode** mPropBuckets;
    EntityCollisionCellNode** mEntityBuckets;
    EntityCollisionCellNode* mFreeNodeHead;
    std::int32_t mFreeNodeCount;
    fa::vector<EntityCollisionCellNode*> mAllBlocks;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation, 64-bit builds only (x64 and Apple silicon): one bit per bucket for each
     * family (units, props, entities and projectiles, in `SelectBucketArray`'s order), set while the bucket holds a
     * node. Kept by every write of a bucket head, whatever `sim_GatherOccupiedCells` says, so the switch can change
     * at any tick. `GatherUnmarkedInRect` skips the cells whose bits are clear and visits the rest in the same order.
     */
    std::vector<std::uint64_t> mOccupiedBits[3];

    /**
     * Added in our engine implementation, 64-bit builds only (`sim_GatherProjectileCells`): how many projectile nodes
     * each entity bucket holds, and one bit per bucket that holds any. A shield is an entity in every cell under it, so
     * a gather for projectiles alone would walk far more lists than hold one. Kept like `mOccupiedBits`.
     */
    std::vector<std::uint16_t> mProjectileNodes;
    std::vector<std::uint64_t> mProjectileBits;

    /**
     * The family slot of `mOccupiedBits` for `bucketHeads`, one of the three bucket arrays.
     */
    [[nodiscard]] int OccupiedFamily(const EntityCollisionCellNode* const* bucketHeads) const noexcept;

    /**
     * Sets every bit from the bucket heads as they are now (a keyframe load relinks every bucket at once).
     */
    void RebuildOccupiedBits();

    /**
     * Added in our engine implementation, 64-bit builds only (`sim_TargetSkipAllyCells`): for each cell, one bit per
     * army with a node in the cell's unit bucket (bit `army index`, or bit 63 for an index past 62 and for a unit
     * without an army). Kept by every link and unlink of a unit node, whatever the switch says. A gather for units that
     * leaves out some armies' units skips the cells holding nothing else.
     */
    std::vector<std::uint64_t> mUnitArmyBits;

    /**
     * The army bit of the unit that owns `shape` (see `mUnitArmyBits`).
     */
    [[nodiscard]] static std::uint64_t UnitArmyBit(const CollisionShapeBase* shape) noexcept;

    /**
     * `mUnitArmyBits` from the unit buckets as they are now.
     */
    void RebuildUnitArmyBits();

    /**
     * Added in our engine implementation, 64-bit (`sim_GridUnitCells`): the units of each cell; `mUnitBuckets` is empty
     * while it is on, unless the two are compared.
     */
    CUnitCells mUnitCells;
    bool mUnitListsOn = true;

    /**
     * Takes over what the two switches say now. Only between two steps, or with a grid of one's own.
     */
    void SettleUnitCells();

    /**
     * After a load: a unit may have entered its cells before its army was read.
     */
    void RefreshUnits();

    /**
     * The unit as its cell `bucketIndex` keeps it.
     */
    [[nodiscard]] CUnitCells::SUnit UnitInCell(CUnitCells::SUnit unit, int bucketIndex) const noexcept;

    /**
     * Calls `take` with each unit a gather of `rect` finds, in its order, and the unit's bounds and shape. Leaves out
     * the units of `skipArmies`. False, and nothing called, when the grid keeps lists.
     */
    template <class TTake>
    [[nodiscard]] bool ForEachUnitInRect(
      const CollisionDBRect& rect,
      const std::uint64_t skipArmies,
      TTake&& take
    ) const
    {
      if (!mUnitCells.IsOn()) {
        return false;
      }
      if (sim_GridUnitCellsCheck) {
        CheckUnitCells(rect);
      }
      const int startX = static_cast<int>(rect.mStartX);
      const int startZ = static_cast<int>(rect.mStartZ);
      const int countX = std::min(static_cast<int>(rect.mWidth), mWidth - startX);
      const int countZ = std::min(static_cast<int>(rect.mHeight), mHeight - startZ);
      if (countX <= 0) {
        return true;
      }
      CUnitCells::CWrapped wrapped;
      const auto visit = [&](const int cell, const int row) {
        const auto edge = static_cast<std::uint8_t>(
          (cell == row ? CUnitCells::kFirstColumn : 0u) |
          (row < ((startZ + 1) << mGridWidthShift) ? CUnitCells::kFirstRow : 0u)
        );
        mUnitCells.VisitNew(cell, edge, wrapped, [&](const CUnitCells::SUnit& unit) {
          if (((skipArmies >> unit.mArmy) & 1u) == 0u) {
            take(unit, mUnitCells.PlaceOf(unit));
          }
        });
      };
      for (int z = startZ; z < startZ + countZ; ++z) {
        const int row = startX + (z << mGridWidthShift);
        const int end = row + countX;
        int pending = -1; // visited once the next one is known and on its way
        for (int word = row >> 6; (word << 6) < end; ++word) {
          std::uint64_t cells = mOccupiedBits[0][static_cast<std::size_t>(word)];
          const int wordStart = word << 6;
          if (wordStart < row) {
            cells &= ~0ull << (row - wordStart);
          }
          if (end - wordStart < 64) {
            cells &= (1ull << (end - wordStart)) - 1u;
          }
          for (; cells != 0u; cells &= cells - 1u) {
            const int cell = wordStart + std::countr_zero(cells);
            if (skipArmies != 0u && (mUnitArmyBits[static_cast<std::size_t>(cell)] & ~skipArmies) == 0u) {
              continue;
            }
            mUnitCells.PrefetchCell(cell);
            if (pending >= 0) {
              visit(pending, row);
            }
            pending = cell;
          }
        }
        if (pending >= 0) {
          visit(pending, row);
        }
      }
      return true;
    }

    /**
     * `sim_GridUnitCellsCheck`: the units of `rect` and what is kept of them against the lists and the units; and of
     * one cell, for a walk that isn't over a rectangle.
     */
    void CheckUnitCells(const CollisionDBRect& rect) const;
    void CheckUnitCell(int bucketIndex) const;
    [[nodiscard]] bool UnitCellAsListed(int bucketIndex) const noexcept;

    /**
     * Counts one comparison, and logs a GRIDCELLS mismatch with `what` differs when they aren't the same.
     */
    static void NoteUnitCells(bool same, const char* what, const CollisionDBRect& rect);
    [[nodiscard]] static std::uint64_t UnitCellMismatches() noexcept;

    /**
     * Added in our engine implementation, 64-bit (`sim_PatrolCandidates`): for each block of 8 x 8 cells, the
     * `gPropPlaceSerial` value of the last prop node linked or unlinked there, or of a prop whose collision shape
     * changed while it kept its cells. Empty (and not kept) until a patrol search keeps candidates.
     */
    std::vector<std::uint32_t> mPropBlockStamps;
    void EnsurePropBlockStamps();
    void StampPropCell(int bucketIndex) noexcept;

    /**
     * Added in our engine implementation, 64-bit (`sim_PatrolCandidates`): the props of each block, filled when a
     * patrol first looks there and again once the block is stamped. A prop is in every block it has a cell in.
     */
    static constexpr int kPropBlockShift = 3; // 8 x 8 cells
    std::vector<SPropBlock> mPropBlocks;
    std::vector<std::vector<SBlockProp>> mBlockProps;
    std::vector<std::pair<float, std::uint32_t>> mNearBlocks; // PATROL_FindNearest's working memory
    std::uint32_t mPropBlockGeneration = 0u;

    using PropKindsFn = std::uint32_t (*)(Entity&);

    /**
     * The cells of `box`; false when only the full gather can answer for them.
     */
    [[nodiscard]] bool PatrolAreaOf(const moho::math::Box3f& box, SPatrolArea& area) const;

    /**
     * Makes the block table ready for a search: allocated, and nothing in it from before a relink of all buckets.
     */
    void BeginPropBlocks();

    /**
     * The props of block `index` as they are now.
     */
    const SPropBlock& UpdatePropBlock(
      const std::uint32_t index,
      const PropKindsFn kindsOf
    )
    {
      SPropBlock& block = mPropBlocks[index];
      if (!block.mFilled || mPropBlockStamps[index] > block.mSerial) {
        FillPropBlock(index, kindsOf);
      }
      return block;
    }
    void FillPropBlock(std::uint32_t index, PropKindsFn kindsOf);
    [[nodiscard]] int PropBlocksInRow() const noexcept
    {
      return (mWidth + (1 << kPropBlockShift) - 1) >> kPropBlockShift;
    }

    /**
     * Added in our engine implementation, 64-bit (`sim_PatrolUnitBlocks`): the units of each block, filled when a
     * patrol first looks there and again once `gUnitPlacesVersion` moved. A unit is in every block it has a cell in.
     */
    std::vector<SUnitBlock> mUnitBlocks;
    std::vector<std::vector<SBlockUnit>> mBlockUnits;
    std::uint64_t mUnitSearchVersion = ~std::uint64_t{0}; // `gUnitPlacesVersion` at the last patrol search
    std::uint64_t mUnitBlockAnswers = 0u;                 // searches answered by the blocks

    /**
     * False for a unit that no patrol wants as long as `gUnitPlacesVersion` stays.
     */
    using UnitCountsFn = bool (*)(const Entity&);

    /**
     * True, with the block table allocated, when no unit moved since the last patrol search: one alone isn't worth it.
     */
    [[nodiscard]] bool BeginUnitBlocks();

    /**
     * The units of block `index` as they are now.
     */
    const SUnitBlock& UpdateUnitBlock(
      const std::uint32_t index,
      const UnitCountsFn counts
    )
    {
      SUnitBlock& block = mUnitBlocks[index];
      if (block.mVersion != gUnitPlacesVersion) {
        FillUnitBlock(index, counts);
      }
      return block;
    }
    void FillUnitBlock(std::uint32_t index, UnitCountsFn counts);

    /**
     * Whether a gather of `area` meets prop `a` before prop `b`; both have cells in it that don't wrap.
     */
    [[nodiscard]] bool GatherMeetsPropFirst(const SPatrolArea& area, const Entity& a, const Entity& b) const noexcept;

    /**
     * Added in our engine implementation, 64-bit (`sim_GatherAreaStamps`): for each block of 8 x 8 cells, the number of
     * the last change to what a gather for a box reads there, one for units and one for props: a shape linked or
     * unlinked (also to the same cells: that changes the order), its bounds or collision primitive. A new position
     * alone is not noted. Kept only from `BeginAreaStamps` to `EndAreaStamps`, the motion stage of a beat, and written
     * by the sim thread alone; the workers change shapes only while the beat's coordinates advance, outside that part.
     */
    static constexpr int kAreaBlockShift = 3;
    std::vector<std::uint32_t> mAreaStamps;
    std::uint32_t mAreaSerial = 0u;
    std::uint32_t mAreaLast[2] = {0u, 0u}; // the newest number of each kind in any block
    std::uint32_t mAreaPeriod = 0u;        // which BeginAreaStamps, never 0 while stamps are kept
    int mAreaRowShift = 0;
    bool mAreaStampsOn = false;

    /**
     * Starts keeping stamps and returns now as a gather's start; gathers prepared before are no longer good.
     */
    [[nodiscard]] SGatherStart BeginAreaStamps();
    void EndAreaStamps() noexcept
    {
      mAreaStampsOn = false;
    }

    /**
     * Stamps every cell `shape` is linked into: its bounds or primitive changed.
     */
    void StampAreaOf(const CollisionShapeBase& shape) noexcept;
    void StampAreaCell(
      const int bucketIndex,
      const int kind
    ) noexcept
    {
      const int x = (bucketIndex & (mWidth - 1)) >> kAreaBlockShift;
      const int z = bucketIndex >> (mGridWidthShift + kAreaBlockShift);
      const auto block = (static_cast<std::size_t>(z) << mAreaRowShift) + static_cast<std::size_t>(x);
      mAreaStamps[(block * 2u) + static_cast<std::size_t>(kind)] = ++mAreaSerial;
      mAreaLast[kind] = mAreaSerial;
    }

    /**
     * The blocks a gather of `rect` walks.
     */
    [[nodiscard]] SGatherArea AreaOf(const CollisionDBRect& rect) const noexcept;

    /**
     * True when a gather of `flags` over `area`, prepared at `start`, would read the same now.
     */
    [[nodiscard]] bool
    AreaUnchanged(const SGatherArea& area, EEntityType flags, const SGatherStart& start) const noexcept;
#endif

    [[nodiscard]] bool CellHasUnits(
      const int bucketIndex
    ) const noexcept
    {
#if SCFA_ARCH_64BIT // sim_GridUnitCells
      if (mUnitCells.IsOn()) {
        return mUnitCells.HasUnits(bucketIndex);
      }
#endif
      return mUnitBuckets[bucketIndex] != nullptr;
    }

    /**
     * Calls `take` with the shape of each unit in the cell, in the order of its list.
     */
    template <class TTake>
    void ForEachUnitShape(
      const int bucketIndex,
      TTake&& take
    ) const
    {
#if SCFA_ARCH_64BIT
      if (mUnitCells.IsOn()) { // sim_GridUnitCells
        mUnitCells.Visit(bucketIndex, [&](const CUnitCells::SUnit& unit) {
          take(mUnitCells.PlaceOf(unit).mShape);
        });
        return;
      }
#endif
      for (const EntityCollisionCellNode* node = mUnitBuckets[bucketIndex]; node != nullptr; node = node->next) {
        take(node->owner);
      }
    }

    /**
     * Quantizes world dimensions to 4x4 collision buckets and allocates/zeros
     * unit/prop/entity bucket arrays.
     */
    EntityOccupationManager(std::uint32_t width, std::uint32_t height);

    /**
     * Releases bucket arrays/chunk blocks and resets manager-owned vector lanes.
     */
    ~EntityOccupationManager();

    /**
     * Adds 0x2000-node chunks (0x10000 bytes) to the free list until at least
     * `requiredFreeNodes` are free, recording each chunk in the block vector.
     */
    void EnsureSize(int requiredFreeNodes);

    /**
     * Pops a free node, owns it to `shape` and pushes it onto bucket `bucketIndex` of the shape's family; shapes with
     * no family bits are skipped. `unit`: what `mUnitCells` keeps of it, when it is a unit and they are on.
     */
#if SCFA_ARCH_64BIT // sim_GridUnitCells
    void AddColShapeAt(CollisionShapeBase* shape, int bucketIndex, const CUnitCells::SUnit* unit = nullptr);
#else
    void AddColShapeAt(CollisionShapeBase* shape, int bucketIndex);
#endif

    /**
     * Added in our engine implementation (replay keyframes): every entity's rect and each bucket's list, as entity ids.
     * A bucket is a list in the order its entities last entered it, and area queries report them in that order.
     */
    void SaveBucketOrder(scfa::WriteArchive* archive, const class EntityDB& entities) const;
    void LoadBucketOrder(scfa::ReadArchive* archive, const class EntityDB& entities);

    /**
     * Finds `shape`'s node in bucket `bucketIndex`, unlinks it and returns it
     * to the free list.
     */
    void RemoveColShapeAt(int bucketIndex, CollisionShapeBase* shape);

    /**
     * Gathers unmarked collision-span owners from selected bucket classes in `rect`, marks while collecting, then
     * clears marks before returning. Takes the inline-backed head so callers may size the inline window. May leave out
     * units of `skipArmies` and units whose bounds don't touch `within`, which the caller drops.
     */
    int GatherUnmarkedUnitsInRect(
      scfa::core::FastVectorInline<CollisionShapeBase*>& outSpans,
      const CollisionDBRect& rect,
      EEntityType flags,
      std::uint64_t skipArmies = 0u,
      const moho::math::AxisAlignedBox3f* within = nullptr
    );

    /**
     * Calls `GatherUnmarkedUnitsInRect`, then maps each shape to its owning
     * `Entity` (`CollisionShape<Entity>::OwnerOf`).
     */
    int GatherUnmarkedEntities(
      scfa::core::FastVectorInline<Entity*>& outEntities,
      const CollisionDBRect& rect,
      EEntityType flags,
      std::uint64_t skipArmies = 0u,
      const moho::math::AxisAlignedBox3f* within = nullptr
    );
  };

  /**
   * The 4x4-cell collision bucket grid every entity's `CollisionShape<Entity>`
   * links into.
   */
  class COGrid
  {
  public:
    /**
     * Saves this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<COGrid>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<COGrid>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    inline static scfa::RType* sType = nullptr;

    /**
     * Binds owner sim and initializes occupation managers/bitmaps from map
     * heightfield dimensions.
     */
    explicit COGrid(Sim* sim);

    Sim* sim;
    EntityOccupationManager mEntityOccupationManager;
    scfa::BitArray2D terrainOccupation;
    scfa::BitArray2D waterOccupation;
    scfa::BitArray2D mOccupation;
    CFootprintFits mFootprintFits; // sim_FormationSlotTable: whoever writes the two bitmaps above tells it

    /**
     * Releases the three occupancy bit-arrays and the embedded occupation
     * manager in reverse construction order.
     */
    ~COGrid();

    /**
     * Marks `mOccupation` bits set for the provided grid-space rectangle.
     */
    void OccupyRect(const scfa::Rect2i& rect);

    /**
     * Clears `mOccupation` bits over `rect`; `OccupyRect`'s counterpart.
     */
    void VacateRect(const scfa::Rect2i& rect);

    /**
     * True when any `mOccupation` bit inside `rect` is set (`GetRectOr` with out-of-range cells counted as occupied).
     * Inlined into `Unit::CanReserveOgridRect`.
     */
    [[nodiscard]] bool IsRectOccupied(const scfa::Rect2i& rect) const;

    /**
     * Marks the requested bits set in the terrain and/or water occupancy bitmaps over `rect`, then dirties the owning
     * sim's path cluster cache.
     */
    void ExecuteOccupy(EOccupancyCaps caps, const scfa::Rect2i& rect);

    /**
     * Mirror of `ExecuteOccupy`: clears the same occupancy bits and dirties the sim path cluster cache so the
     * newly-freed cells re-enter pathing consideration.
     */
    void ReleaseOccupy(EOccupancyCaps caps, const scfa::Rect2i& rect);

    /**
     * `ExecuteOccupy` over the footprint's cells at `origin`, with the footprint's own occupancy caps: rect (origin.x,
     * origin.z, origin.x + mSizeX, origin.z + mSizeZ).
     */
    void ExecuteOccupy(const SOCellPos& origin, const SFootprint& footprint);

    /**
     * `ReleaseOccupy` over the same footprint rectangle. Inlined into `~Prop`
     * and `Unit::ReleaseOccupyGround`; no out-of-line callers.
     */
    void ReleaseOccupy(const SOCellPos& origin, const SFootprint& footprint);

    /**
     * Walks occupation buckets along one world-space segment, gathers unique entity owners for visited collision spans,
     * and appends per-entity line-hit payloads for primitives whose `CollideLine` test succeeds.
     */
    void GetEntityCollisionsInLine(
      scfa::core::FastVectorN<EntityLineCollision, 10>& outCollisions,
      const moho::math::Vector3f& lineStart,
      const moho::math::Vector3f& lineEnd
    );

    /**
     * Quantizes `bounds` to collision cells and gathers the unmarked entities of `flags` in them. `touchingOnly`: may
     * leave out units whose own bounds don't touch `bounds`, for a caller that drops them.
     */
    int GatherUnmarkedEntities(
      const moho::math::AxisAlignedBox3f& bounds,
      EEntityType flags,
      scfa::core::FastVectorInline<Entity*>& outEntities,
      bool touchingOnly = false
    );

    /**
     * Gathers unmarked entities matching `flags` within the query box's axis-aligned cell span, then appends
     * box-collision hits into `outCollisions`.
     */
    void CollectEntitiesInBox(
      scfa::core::FastVectorN<CollisionResult, 10>& outCollisions,
      EEntityType flags,
      const moho::math::Box3f& box
    );

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (`sim_PatrolCandidatesCheck`): compares the block table with a full gather's
     * hits in `area` when the search read it, notes whether both gave the same answer, and logs each difference.
     */
    void CheckPatrolSearch(
      const SPatrolArea& area,
      const scfa::core::FastVectorN<CollisionResult, 10>& fullHits,
      EntityOccupationManager::PropKindsFn kindsOf,
      bool readProps,
      bool sameAnswer
    );
#endif

    /**
     * Gathers unmarked entities in one sphere AABB lane, then appends per-entity sphere collision results. For larger
     * spheres, first applies a cheap containment pre-check against each entity cached collision bounds.
     */
    void ForAllEntitiesIterator(
      scfa::core::FastVectorInline<CollisionResult>& outCollisions,
      EEntityType flags,
      const moho::math::Sphere3f& sphere
    );

    /**
     * Tests whether `unit`'s footprint placed at `cellPos` on this occupation grid collides with a nearby mobile unit
     * that is not an ignorable "source" unit (per `func_IsSourceUnit(mode, ...)`).
     */
    [[nodiscard]] static bool UnitIsBlocked(const SOCellPos& cellPos, COGrid& grid, Unit* unit, int mode);

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (`sim_GatherAreaStamps`): the blocks `CollectEntitiesInBox` walks for `box`.
     */
    [[nodiscard]] SGatherArea AreaOfBox(const moho::math::Box3f& box) const noexcept;
#endif
  };

  /**
   * Quantizes a world-space `scfa::Rect2f` into a 16-bit-per-axis `CollisionDBRect` (one collision cell = 4 world
   * units), clamping the start corner into `[0, 0xFFFF]` and clamping width/height to at least 1.
   */
  CollisionDBRect* func_Rect2fToInt16(CollisionDBRect* out, const scfa::Rect2f& rect);

  /**
   * Quantizes a world-space axis-aligned box's X/Z footprint into a 16-bit cell-space `CollisionDBRect` (one collision
   * cell = 4 world units).
   */
  CollisionDBRect* func_AABoxToRect(CollisionDBRect* out, const moho::math::AxisAlignedBox3f& box);

  /**
   * Returns `true` when `rect` overlaps any live non-mobile unit's skirt
   * rectangle.
   */
  [[nodiscard]] bool COGrid_RectHasBlockingUnit(const scfa::Rect2f& rect, COGrid& grid);

  /**
   * Gathers every entity of the requested `type` whose horizontal (XZ) distance from `center` is within `radius`,
   * appending one `CollisionResult` (`sourceEntity` set) per hit into `outResults`.
   */
  void EntitiesAroundPoint(
    scfa::core::FastVectorN<CollisionResult, 10>& outResults,
    float radius,
    COGrid& grid,
    EEntityType type,
    const moho::math::Vector3f& center,
    std::uint64_t skipArmies =
      0u // Added in our engine implementation (sim_TargetSkipAllyCells): armies whose units the caller drops
  );

  /**
   * Added in our engine implementation (`sim_AroundPointUnitList`): the cells `EntitiesAroundPoint` walks, to ask of
   * one unit whether that gather would find it in them (its distance is a test of its own).
   */
  struct SAroundPointCells
  {
    const EntityOccupationManager* mGrid;
    int mStartX;
    int mStartZ;
    int mCountX;
    int mCountZ;

    [[nodiscard]] bool HoldUnit(const CollisionShapeBase& shape) const noexcept;
    /**
     * How many of the cells hold units, counted up to about `limit`.
     */
    [[nodiscard]] std::size_t CountWithUnits(std::size_t limit) const noexcept;
  };

  /**
   * The grid rect of the square around a circle, with an effectively unbounded vertical extent.
   */
  [[nodiscard]] CollisionDBRect COGRID_AroundPointRect(const moho::math::Vector3f& center, float radius);

  /**
   * False when there are no cells, or the walk wraps at the grid's edge, and on x86, whose grid keeps no bit for a
   * cell with units: only the gather itself can answer then.
   */
  [[nodiscard]] bool COGRID_AroundPointCells(
    const EntityOccupationManager& grid,
    const moho::math::Vector3f& center,
    float radius,
    SAroundPointCells& cells
  );

  /**
   * Coarse AABB spatial query: gathers unmarked unit entities whose cached collision AABB overlaps `box` and appends
   * one CollisionResult (sourceEntity = entity) per hit into `into`.
   */
  void GatherUnmarkedUnitsInBox(
    COGrid& grid,
    const moho::math::AxisAlignedBox3f& box,
    scfa::core::FastVectorInline<CollisionResult>& into
  );

  /**
   * Sweeps `unit`'s footprint along the segment `fromCenter`..`toCenter` as an oriented box and reports whether any
   * nearby mobile unit of a different formation layer, that is not an ignorable source unit, lies inside it.
   */
  [[nodiscard]] bool SweptPathBlockedByUnit(
    COGrid& grid,
    Unit* unit,
    const moho::math::Vector3f& fromCenter,
    const moho::math::Vector3f& toCenter,
    int mode
  );

  /**
   * Tests whether `unit` can occupy the cell transition `fromCell`->`toCell`: same-cell defers to
   * COGrid::UnitIsBlocked, otherwise sweeps the footprint between the two cell centres.
   */
  [[nodiscard]] bool
  PathTransitionBlocked(const SOCellPos& toCell, const SOCellPos& fromCell, COGrid& grid, Unit* unit, int mode);

  class COGridTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Constructs and preregisters reflected RTTI ownership for `COGrid`.
     */
    COGridTypeInfo();

    ~COGridTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Materializes startup `COGridTypeInfo` storage and installs process-exit cleanup.
   */
  void register_COGridTypeInfo();
} // namespace moho
