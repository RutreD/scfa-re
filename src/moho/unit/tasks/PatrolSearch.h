// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "moho/sim/COGrid.h"
#include "moho/sim/IArmy.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/utils/Global.h"

#if SCFA_ARCH_64BIT
namespace moho
{
  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): the `UnitArmyBit`s of the armies whose units `army`'s
   * patrols always refuse: neutral ones, and its own and allied ones unless `alliesCount` (damaged allies get help).
   */
  [[nodiscard]] inline std::uint64_t PATROL_RefusedArmies(
    const IArmy& army,
    const bool alliesCount
  ) noexcept
  {
    const auto own = static_cast<std::uint32_t>(army.mConstDat.mArmyIndex);
    const std::uint64_t ownBit = own < 63u ? 1ull << own : 0u;
    // As GetAllianceWith tests them: its own army first, then the neutrals before the allies.
    const std::uint64_t neutrals = COGRID_AllyArmyBits(army.mVarDat.mNeutrals) & ~ownBit;
    return alliesCount ? neutrals : neutrals | ownBit | COGRID_AllyArmyBits(army.mVarDat.mAllies);
  }

  /**
   * The least weight `SPatrolSweep` gives a unit: an enemy's.
   */
  inline constexpr float kLeastPatrolUnitWeight = 0.5f;

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): the nearest prop that `sweep` accepts and `area`'s box
   * hits, the first a gather meets when several are as near. False when their order can't be told.
   */
  template <class TSweep>
  [[nodiscard]] bool PATROL_FindNearestProp(
    TSweep& sweep,
    EntityOccupationManager& manager,
    const SPatrolArea& area,
    const std::uint32_t wanted,
    Entity*& best,
    float& bestDistanceSq
  )
  {
    constexpr int kShift = EntityOccupationManager::kPropBlockShift;
    manager.BeginPropBlocks();
    std::vector<std::pair<float, std::uint32_t>>& blocks = manager.mNearBlocks;
    blocks.clear();
    const moho::math::Vector3f& from = sweep.From();
    const int lastX = (area.mStartX + area.mCountX - 1) >> kShift;
    const int lastZ = (area.mStartZ + area.mCountZ - 1) >> kShift;
    for (int z = area.mStartZ >> kShift; z <= lastZ; ++z) {
      const int row = z * manager.PropBlocksInRow();
      for (int x = area.mStartX >> kShift; x <= lastX; ++x) {
        const auto index = static_cast<std::uint32_t>(row + x);
        const SPropBlock& block = manager.UpdatePropBlock(index, &TSweep::PropKinds);
        if ((block.mKinds & wanted) == 0u) {
          continue;
        }
        // The distance to the nearest place its props' positions leave open. Each step of the sum rounds the same way
        // for a larger term, so no prop's own distance comes out below it.
        const moho::math::AxisAlignedBox3f& places = block.mPositions;
        const moho::math::Vector3f nearest{
          std::min(std::max(from.x, places.Min.x), places.Max.x),
          std::min(std::max(from.y, places.Min.y), places.Max.y),
          std::min(std::max(from.z, places.Min.z), places.Max.z)
        };
        const float leastSq = sweep.WeightedDistanceSq(nearest, 1.0f); // a prop's weight
        blocks.emplace_back(leastSq >= 0.0f ? leastSq : 0.0f, index);
      }
    }
    const auto later = [](const auto& a, const auto& b) {
      return a.first > b.first;
    };
    std::make_heap(blocks.begin(), blocks.end(), later);
    for (; !blocks.empty() && !(blocks.front().first > bestDistanceSq); blocks.pop_back()) {
      const std::uint32_t index = blocks.front().second;
      std::pop_heap(blocks.begin(), blocks.end(), later);
      if (!COGRID_BoxMayHitWithin(area.mBox, manager.mPropBlocks[index].mShapes)) {
        continue;
      }
      for (const SBlockProp& prop : manager.mBlockProps[index]) {
        const float distanceSq = sweep.WeightedDistanceSq(prop.mPosition, 1.0f);
        const bool nearer = bestDistanceSq > distanceSq;
        const bool asNear = best != nullptr && distanceSq == bestDistanceSq && prop.mEntity != best;
        float weight = 1.0f;
        if (
          (prop.mKinds & wanted) == 0u || (!nearer && !asNear) || !sweep.Accepts(prop.mEntity, weight) ||
          !COGRID_BoxHitsEntity(area.mBox, area.mBounds, *prop.mEntity)
        ) {
          continue;
        }
        const CollisionShapeBase& cells = *prop.mEntity;
        if (cells.mStartX + cells.mWidth > manager.mWidth || cells.mStartZ + cells.mHeight > manager.mHeight) {
          return false; // its cells wrap: the full gather knows which it meets
        }
        if (
          cells.mStartX + cells.mWidth <= area.mStartX || cells.mStartX >= area.mStartX + area.mCountX ||
          cells.mStartZ + cells.mHeight <= area.mStartZ || cells.mStartZ >= area.mStartZ + area.mCountZ
        ) {
          continue; // in the block, but in none of the box's cells
        }
        if (nearer || manager.GatherMeetsPropFirst(area, *prop.mEntity, *best)) {
          bestDistanceSq = distanceSq;
          best = prop.mEntity;
        }
      }
    }
    return true;
  }

  /**
   * Added in our engine implementation (`sim_PatrolUnitBlocks`): `best` and `bestDistanceSq` after the units too, from
   * the blocks of units that all patrols share. False, with nothing changed, when only a gather can tell.
   */
  template <class TSweep>
  [[nodiscard]] bool PATROL_FindNearestUnit(
    TSweep& sweep,
    EntityOccupationManager& manager,
    const SPatrolArea& area,
    Entity*& best,
    float& bestDistanceSq
  )
  {
    constexpr int kShift = EntityOccupationManager::kPropBlockShift;
    std::vector<std::pair<float, std::uint32_t>>& blocks = manager.mNearBlocks;
    blocks.clear();
    const std::uint64_t asked = ~sweep.RefusedArmies();
    const moho::math::Vector3f& from = sweep.From();
    const int lastX = (area.mStartX + area.mCountX - 1) >> kShift;
    const int lastZ = (area.mStartZ + area.mCountZ - 1) >> kShift;
    for (int z = area.mStartZ >> kShift; z <= lastZ; ++z) {
      const int row = z * manager.PropBlocksInRow();
      for (int x = area.mStartX >> kShift; x <= lastX; ++x) {
        const auto index = static_cast<std::uint32_t>(row + x);
        const SUnitBlock& block = manager.UpdateUnitBlock(index, &TSweep::UnitMayCount);
        if ((block.mArmies & asked) == 0u) {
          continue;
        }
        const moho::math::AxisAlignedBox3f& places = block.mPositions; // as for the props
        const moho::math::Vector3f nearest{
          std::min(std::max(from.x, places.Min.x), places.Max.x),
          std::min(std::max(from.y, places.Min.y), places.Max.y),
          std::min(std::max(from.z, places.Min.z), places.Max.z)
        };
        const float leastSq = sweep.WeightedDistanceSq(nearest, kLeastPatrolUnitWeight);
        if (!(leastSq > bestDistanceSq)) {
          blocks.emplace_back(leastSq >= 0.0f ? leastSq : 0.0f, index);
        }
      }
    }
    const auto later = [](const auto& a, const auto& b) {
      return a.first > b.first;
    };
    std::make_heap(blocks.begin(), blocks.end(), later);
    Entity* closest = best;
    float nearSq = bestDistanceSq;
    bool nearIsUnit = false;
    for (; !blocks.empty() && !(blocks.front().first > nearSq); blocks.pop_back()) {
      const std::uint32_t index = blocks.front().second;
      std::pop_heap(blocks.begin(), blocks.end(), later);
      for (const SBlockUnit& unit : manager.mBlockUnits[index]) {
        float weight = 1.0f;
        if (
          unit.mEntity == closest || sweep.WeightedDistanceSq(unit.mPosition, kLeastPatrolUnitWeight) > nearSq ||
          !sweep.Accepts(unit.mEntity, weight)
        ) {
          continue;
        }
        const float distanceSq = sweep.WeightedDistanceSq(unit.mPosition, weight);
        const bool nearer = nearSq > distanceSq;
        if (
          (!nearer && (closest == nullptr || distanceSq != nearSq)) ||
          !COGRID_BoxHitsEntity(area.mBox, area.mBounds, *unit.mEntity)
        ) {
          continue;
        }
        const CollisionShapeBase& cells = *unit.mEntity;
        if (cells.mStartX + cells.mWidth > manager.mWidth || cells.mStartZ + cells.mHeight > manager.mHeight) {
          return false; // its cells wrap: the gather knows whether it meets them
        }
        if (
          cells.mStartX + cells.mWidth <= area.mStartX || cells.mStartX >= area.mStartX + area.mCountX ||
          cells.mStartZ + cells.mHeight <= area.mStartZ || cells.mStartZ >= area.mStartZ + area.mCountZ
        ) {
          continue; // in the block, but in none of the box's cells
        }
        if (!nearer) {
          // As near as the one found: the first that the gather meets, and in one cell a unit before a prop.
          std::uint32_t walk = 0u;
          std::uint32_t nearWalk = 0u;
          if (
            !COGRID_FirstCellWalkIndex(manager, area.mRect, *unit.mEntity, walk) ||
            !COGRID_FirstCellWalkIndex(manager, area.mRect, *closest, nearWalk) || (nearIsUnit && walk == nearWalk)
          ) {
            return false;
          }
          if (walk > nearWalk) {
            continue;
          }
        }
        closest = unit.mEntity;
        nearSq = distanceSq;
        nearIsUnit = true;
      }
    }
    best = closest;
    bestDistanceSq = nearSq;
    ++manager.mUnitBlockAnswers;
    return true;
  }

  /**
   * Added in our engine implementation (`sim_PatrolCandidates`): the full gather's first nearest accepted hit in `box`,
   * with the box test last. False when a tie's order can't be told. What `sweep` answers may not depend on the order
   * of asking.
   */
  template <class TSweep>
  [[nodiscard]] bool PATROL_FindNearest(
    TSweep& sweep,
    EntityOccupationManager& manager,
    const moho::math::Box3f& box,
    SPatrolArea& area,
    Entity*& best
  )
  {
    best = nullptr;
    float bestDistanceSq = scfa::pInf;
    if (!manager.PatrolAreaOf(box, area)) {
      return false;
    }
    if (
      const std::uint32_t wanted = sweep.WantedProps();
      wanted != 0u && !PATROL_FindNearestProp(sweep, manager, area, wanted, best, bestDistanceSq)
    ) {
      return false;
    }
    if (manager.BeginUnitBlocks() && PATROL_FindNearestUnit(sweep, manager, area, best, bestDistanceSq)) {
      return true;
    }
    const Entity* bestProp = best;

    scfa::core::FastVectorN<CollisionShapeBase*, 256> units;
    const int unitCount = manager.GatherUnmarkedUnitsInRect(units, area.mRect, ENTITYTYPE_Unit, sweep.RefusedArmies());
    for (int index = 0; index < unitCount; ++index) {
      if (index + 4 < unitCount) {
        __builtin_prefetch(&CollisionShape<Entity>::OwnerOf(units.start_[index + 4])->mVarDat.mCurTransform.pos_);
      }
      Entity* const candidate = CollisionShape<Entity>::OwnerOf(units.start_[index]);
      const moho::math::Vector3f& position = candidate->mVarDat.mCurTransform.pos_;
      float weight = 1.0f;
      if (sweep.WeightedDistanceSq(position, kLeastPatrolUnitWeight) > bestDistanceSq) {
        continue; // too far away with any weight
      }
      if (!sweep.Accepts(candidate, weight)) {
        continue;
      }
      const float distanceSq = sweep.WeightedDistanceSq(position, weight);
      if (!(bestDistanceSq > distanceSq)) {
        if (bestProp == nullptr || distanceSq != bestDistanceSq) {
          continue;
        }
        // As near as the best prop: the one the full gather meets first wins, in one cell the unit.
        std::uint32_t walk = 0u;
        std::uint32_t propWalk = 0u;
        if (
          !COGRID_FirstCellWalkIndex(manager, area.mRect, *candidate, walk) ||
          !COGRID_FirstCellWalkIndex(manager, area.mRect, *bestProp, propWalk)
        ) {
          return false;
        }
        if (walk > propWalk) {
          continue;
        }
      }
      if (!COGRID_BoxHitsEntity(area.mBox, area.mBounds, *candidate)) {
        continue;
      }
      bestDistanceSq = distanceSq;
      best = candidate;
      bestProp = nullptr;
    }
    return true;
  }
} // namespace moho
#endif
