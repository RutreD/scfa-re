// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CSquad.h"
#include "moho/console/CConCommand.h"
#include <utility>
#include <cmath>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>

#include "moho/containers/TDatList.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiBrain.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/String.h"

namespace moho
{
  scfa::RType* CSquad::sType = nullptr;

  namespace
  {
    [[nodiscard]] EOccupancyCaps ClearSubCapsForWaterLayer(
      EOccupancyCaps caps,
      const ELayer layer
    ) noexcept
    {
      if (layer != LAYER_Water) {
        return caps;
      }

      return static_cast<EOccupancyCaps>(std::to_underlying(caps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
    }
  } // namespace

  bool sim_SquadUnitSearch = true;
  TConVar<bool> gTConVar_sim_SquadUnitSearch(
    "sim_SquadUnitSearch",
    "Find a unit in a platoon squad by binary search on its id-sorted set instead of a linear scan (same results).",
    &sim_SquadUnitSearch
  );

  /**
   * `this` arrives on the stack (`ret 4`).
   */
  CSquad::CSquad()
    : mSim(nullptr)
    , mSquadClass(ESquadClass::Unassigned)
  {}

  /**
   * Initializes the squad's unit-set storage to its inline state, captures the squad-class tag and optional name.
   */
  CSquad::CSquad(
    const ESquadClass squadClass,
    Sim* const sim,
    const char* const name
  )
    : mSim(sim)
    , mSquadClass(squadClass)
  {
    mUnits.ListResetLinks();
    if (name != nullptr) {
      mName.assign(name, std::strlen(name));
    }

    // Insert this squad's unit set at the back of the sim's registered
    // entity-set ring.
    mUnits.ListLinkBefore(&sim->mEntityDB->mRegisteredEntitySets);
  }

  /**
   * The fastvector and string members destruct in declaration order; this destructor only needs to clear the category
   * vector and unlink the intrusive unit-set node.
   */
  CSquad::~CSquad() = default;

  /**
   * Heap-allocates one squad object, runs the constructor with the parent platoon's `mSim`, and pushes the new squad
   * pointer onto the platoon's `mSquadList` fastvector (growing it via the legacy InsertAt path when at capacity).
   */
  CSquad* CSquad::AllocateOnPlatoon(
    CPlatoon* const parentPlatoon,
    const ESquadClass squadClass,
    const char* const name
  )
  {
    parentPlatoon->mHasLuaList = false;

    void* const storage = ::operator new(sizeof(CSquad));
    auto* const newSquad = ::new (storage) CSquad(squadClass, parentPlatoon->mSim, name);

    parentPlatoon->mSquadList.PushBack(newSquad);
    return newSquad;
  }

  /**
   * Linear scan of `mUnits` for `unit`, inlined at its three platoon callers.
   */
  bool CSquad::HasUnit(
    const Unit* const unit
  ) const
  {
    // Changed in our engine implementation (sim_SquadUnitSearch): the set is kept sorted by
    // entity id, so its own binary search answers the same question.
    if (sim_SquadUnitSearch && unit != nullptr) {
      return mUnits.Contains(unit);
    }
    for (Entity* const entity : mUnits.mVec) {
      if (static_cast<const Unit*>(entity) == unit) {
        return true;
      }
    }
    return false;
  }

  /**
   * Erases the first entry that is `unit`; later entries move down one slot.
   */
  void CSquad::RemoveUnit(
    Unit* const unit
  )
  {
    auto& entries = mUnits.mVec;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
      if (static_cast<Unit*>(*it) == unit) {
        (void)entries.erase(it);
        return;
      }
    }
  }

  /**
   * Removes each unit of `units` from this squad.
   */
  void CSquad::RemoveUnits(
    const EntitySetTemplate<Unit>& units
  )
  {
    for (Entity* const entity : units.mVec) {
      RemoveUnit(static_cast<Unit*>(entity));
    }
  }

  /**
   * Counts every live squad unit whose blueprint id matches `blueprintId`
   * case-insensitively.
   */
  int CSquad::CountUnitsWithBP(
    const char* const blueprintId
  ) const
  {
    int count = 0;
    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead() || unit->DestroyQueued() || unit->IsBeingBuilt()) {
        continue;
      }

      const fa::string& bpId = unit->GetBlueprint()->mBlueprintId;
      const char* const bpIdData = (bpId.myRes < 0x10u) ? &bpId.bx.buf[0] : bpId.bx.ptr;
      if (scfa::STR_EqualsNoCase(bpIdData, blueprintId)) {
        ++count;
      }
    }
    return count;
  }

  /**
   * Counts every live squad unit whose blueprint category bit belongs to
   * `categorySet`.
   */
  int CSquad::CountUnitsInCategory(
    const EntityCategorySet* const categorySet
  ) const
  {
    int count = 0;
    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead() || unit->DestroyQueued() || unit->IsBeingBuilt()) {
        continue;
      }

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      if (categorySet->Bits().Contains(blueprint->mBlueprintOrdinal)) {
        ++count;
      }
    }
    return count;
  }

  /**
   * Walks the squad's live unit list and returns true as soon as one unit's attacker controller reports that it can
   * pick the supplied target entity. Dead units and units without attacker controllers are skipped.
   */
  bool CSquad::CanAttackTarget(
    Unit* const target
  )
  {
    Entity* const targetEntity = target != nullptr ? static_cast<Entity*>(target) : nullptr;

    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      CAiAttackerImpl* const attacker = unit->AiAttacker;
      if (attacker != nullptr && attacker->PickTarget(targetEntity)) {
        return true;
      }
    }

    return false;
  }

  /**
   * Returns true as soon as one live unit is in `state`.
   */
  bool CSquad::HasUnitWithState(
    const EUnitState state
  ) const
  {
    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      if (unit->IsUnitState(state)) {
        return true;
      }
    }

    return false;
  }

  /**
   * False as soon as a live unit has a command at the head of its queue.
   */
  bool CSquad::IsIdle() const
  {
    for (Entity* const entity : mUnits.mVec) {
      Unit* const unit = static_cast<Unit*>(entity);
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      const CUnitCommandQueue* const commandQueue = unit->CommandQueue;
      if (
        commandQueue != nullptr && !commandQueue->mCommandVec.empty() &&
        commandQueue->mCommandVec.front().GetObjectPtr() != nullptr
      ) {
        return false;
      }
    }
    return true;
  }

  /**
   * Replaces the target-priority categories. Self-assignment is
   * `operator=`'s own first check.
   */
  void CSquad::SetPrioritizedTargetList(
    const fa::vector<EntityCategorySet>& categories
  )
  {
    mCats = categories;
  }

  /**
   * Clears each live unit's command queue and stops its attacker.
   */
  void CSquad::Stop()
  {
    for (Entity* const entity : mUnits.mVec) {
      Unit* const unit = static_cast<Unit*>(entity);
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      unit->CommandQueue->ClearCommandQueue();
      if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
        attacker->Stop();
      }
    }
  }

  /**
   * Iterates this squad's unit-set, filters out dead/destroying/under-build units.
   */
  void CSquad::AppendUnitsWithBP(
    const char* const blueprintId,
    const int maxCount,
    EntitySetTemplate<Unit>& outUnits
  )
  {
    int matchCount = 0;
    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead() || unit->DestroyQueued() || unit->IsBeingBuilt()) {
        continue;
      }

      const fa::string& bpId = unit->GetBlueprint()->mBlueprintId;
      const char* const bpIdData = (bpId.myRes < 0x10u) ? &bpId.bx.buf[0] : bpId.bx.ptr;
      if (!scfa::STR_EqualsNoCase(bpIdData, blueprintId)) {
        continue;
      }

      (void)outUnits.Add(unit);
      if (++matchCount >= maxCount) {
        break;
      }
    }
  }

  /**
   * Iterates this squad's unit list, filters out dead/destroying/under-build units, then appends each unit whose
   * blueprint category bit is set in `categorySet` until `maxCount` accepted units have been added.
   */
  void CSquad::AppendUnitsInCategory(
    const EntityCategorySet* const categorySet,
    const int maxCount,
    EntitySetTemplate<Unit>& outUnits
  )
  {
    int matchCount = 0;
    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead() || unit->DestroyQueued() || unit->IsBeingBuilt()) {
        continue;
      }

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      if (!categorySet->Bits().Contains(blueprint->mBlueprintOrdinal)) {
        continue;
      }

      (void)outUnits.Add(unit);
      if (++matchCount >= maxCount) {
        return;
      }
    }
  }

  /**
   * Iterates all live squad units, computes each unit footprint's origin cell for `position`, and returns false as soon
   * as one unit cannot satisfy its motion-type occupancy-cap requirement.
   */
  bool CSquad::FitsAt(
    const moho::math::Vector3f& position
  ) const
  {
    COGrid* const occupancyGrid = mSim->mOGrid;

    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      const SFootprint& footprint = unit->GetFootprint();
      SOCellPos cellPos{};
      cellPos.x = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(position.x - static_cast<float>(footprint.mSizeX) * 0.5f))
      );
      cellPos.z = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(position.z - static_cast<float>(footprint.mSizeZ) * 0.5f))
      );

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      switch (blueprint->Physics.MotionType) {
      case RULEUMT_Land:
      case RULEUMT_Biped: {
        EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, *occupancyGrid->sim->mMapData, cellPos);
        occupancyCaps = ClearSubCapsForWaterLayer(occupancyCaps, unit->mVarDat.mLayerMask);
        const EOccupancyCaps fitCaps = OCCUPY_FootprintFits(*occupancyGrid, cellPos, footprint, occupancyCaps);
        if ((std::to_underlying(fitCaps) & std::to_underlying(EOccupancyCaps::OC_LAND)) == 0u) {
          return false;
        }
        break;
      }

      case RULEUMT_Water:
      case RULEUMT_SurfacingSub: {
        EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, *occupancyGrid->sim->mMapData, cellPos);
        occupancyCaps = ClearSubCapsForWaterLayer(occupancyCaps, unit->mVarDat.mLayerMask);
        const EOccupancyCaps fitCaps = OCCUPY_FootprintFits(*occupancyGrid, cellPos, footprint, occupancyCaps);
        if ((std::to_underlying(fitCaps) & std::to_underlying(EOccupancyCaps::OC_WATER)) == 0u) {
          return false;
        }
        break;
      }

      case RULEUMT_Amphibious:
      case RULEUMT_Hover:
      case RULEUMT_AmphibiousFloating: {
        const EOccupancyCaps fitCaps = OCCUPY_HoverFootprintFits(
          cellPos,
          *occupancyGrid,
          footprint,
          static_cast<EOccupancyCaps>(static_cast<std::uint8_t>(unit->mVarDat.mLayerMask))
        );
        if (std::to_underlying(fitCaps) == 0u) {
          return false;
        }
        break;
      }

      default:
        break;
      }
    }

    return true;
  }

  /**
   * Zeros the destination vector, sums every unit position in the squad, and divides by the live slot count. Empty
   * squads return the zero vector immediately.
   */
  moho::math::Vector3f* CSquad::GetCenter(
    moho::math::Vector3f* const outPos
  ) const
  {
    const std::ptrdiff_t slotCount = mUnits.mVec.end() - mUnits.mVec.begin();
    outPos->x = 0.0f;
    outPos->y = 0.0f;
    outPos->z = 0.0f;
    if (slotCount == 0) {
      return outPos;
    }

    for (Entity* const* slot = mUnits.mVec.begin(); slot != mUnits.mVec.end(); ++slot) {
      Unit* const unit = static_cast<Unit*>(*slot);
      const moho::math::Vector3f& unitPosition = unit->GetPosition();
      outPos->x += unitPosition.x;
      outPos->y += unitPosition.y;
      outPos->z += unitPosition.z;
    }

    const std::ptrdiff_t finalSlotCount = mUnits.mVec.end() - mUnits.mVec.begin();
    if (finalSlotCount == 0) {
      constexpr float kFloatMax = std::numeric_limits<float>::max();
      outPos->x = kFloatMax;
      outPos->y = kFloatMax;
      outPos->z = kFloatMax;
      return outPos;
    }

    const float inverseCount = 1.0f / static_cast<float>(finalSlotCount);
    outPos->x *= inverseCount;
    outPos->y *= inverseCount;
    outPos->z *= inverseCount;
    return outPos;
  }

  /**
   * Publishes this squad's member set as a Lua array. The whole body is the
   * shared entity-table fill.
   */
  LuaPlus::LuaObject* CSquad::GetUnits(
    LuaPlus::LuaObject* const outTable,
    LuaPlus::LuaState* const state
  ) const
  {
    return FillLuaTableWithEntities(mUnits, outTable, state);
  }
} // namespace moho
