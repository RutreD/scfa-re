// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/path/PathAhead.h"
#include "moho/sim/SimSharedField.h"

#include <utility>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/ai/NavigatorCellMath.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/entity/Entity.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/GridTraversalLine.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaPrimitives.h"

using namespace moho;

/**
 * a path node may lie from the unit's cell and still be taken as the next
 * target point (`TryAdvanceTargetPoint`); Lua sets it through
 * `SetNavigatorPersonalPosMaxDistance`.
 */
float moho::gNavigatorPersonalPosMaxDistance = 50.0f;

namespace
{
  constexpr std::uint64_t kUnitPathFlag = 0x1000000ull;
  constexpr std::uint64_t kUnitPathingBusyFlag = 0x800000ull;
  constexpr std::uint64_t kUnitPatrolStallFlag = 0x2000000ull;

  scfa::RType* gPathFinderType = nullptr;
  scfa::RType* gSimType = nullptr;

  [[nodiscard]] scfa::RType* CachedCAiPathFinderType()
  {
    if (!CAiPathFinder::sType) {
      CAiPathFinder::sType = scfa::CachedLookup<CAiPathFinder>(gPathFinderType);
    }
    return CAiPathFinder::sType;
  }

  [[nodiscard]] scfa::RType* CachedSimType()
  {
    if (!Sim::sType) {
      Sim::sType = scfa::CachedLookup<Sim>(gSimType);
    }
    return Sim::sType;
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& owner
  )
  {
    const scfa::RRef objectRef = scfa::MakeDerivedRef(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, owner);
  }

  /**
   * Writes one `(x, z)` word pair into a packed path-cell payload.
   */
  [[nodiscard]] HPathCell* WritePackedPathCellWordPair(
    HPathCell* const outCell,
    const std::uint16_t x,
    const std::uint16_t z
  ) noexcept
  {
    if (!outCell) {
      return nullptr;
    }

    outCell->x = x;
    outCell->z = z;
    return outCell;
  }

  /**
   * Stores one alt-footprint mode flag byte on a unit/entity object.
   */
  [[nodiscard]] Unit* WriteUnitAltFootprintFlag(
    Unit* const unit,
    const std::uint8_t enabled
  ) noexcept
  {
    if (!unit) {
      return nullptr;
    }

    if (unit->mVarDat.mUsingAltFootprint == enabled) {
      return unit;
    }
#if SCFA_ARCH_64BIT
    if (PATH_WorkWaits()) {
      PATH_FinishArmyWork(); // Added in our engine implementation (sim_PathWorkLater)
    }
#endif
    STEER_BeforeOther();
    SIM_SharedWrite(unit->mVarDat.mUsingAltFootprint, static_cast<std::uint8_t>(enabled)); // searches ahead read it
    UNIT_NoteSeenInput(*unit);                                                             // pushes ask both footprints
    return unit;
  }

  [[nodiscard]] bool HasVectorValue(
    const moho::math::Vector3f& vec
  ) noexcept
  {
    const moho::math::Vector3f zero = moho::math::Vector3f::Zero();
    return vec != zero;
  }

  [[nodiscard]] SOCellPos ToCellPos(
    const moho::math::Vector3f& position,
    const SFootprint& footprint
  ) noexcept
  {
    SOCellPos cell{};
    cell.x = static_cast<std::int16_t>(std::lrintf(position.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    cell.z = static_cast<std::int16_t>(std::lrintf(position.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
    return cell;
  }

  [[nodiscard]] SOCellPos GoalAnchorCell(
    const SAiNavigatorGoal& goal
  ) noexcept
  {
    return {
      static_cast<std::int16_t>(goal.minX),
      static_cast<std::int16_t>(goal.minZ),
    };
  }

  [[nodiscard]] SOCellPos GoalCenterCell(
    const SAiNavigatorGoal& goal
  ) noexcept
  {
    return {
      static_cast<std::int16_t>((goal.minX + goal.maxX) / 2),
      static_cast<std::int16_t>((goal.minZ + goal.maxZ) / 2),
    };
  }

  // UnsignedCellCoord, CellDistance and ManhattanDistance: moho/ai/NavigatorCellMath.h.

  [[nodiscard]] SAiNavigatorGoal BuildSingleCellGoal(
    const SOCellPos& cell
  ) noexcept
  {
    // `movzx` the words, then `+1` for the max edge.
    SAiNavigatorGoal goal{};
    goal.minX = UnsignedCellCoord(cell.x);
    goal.minZ = UnsignedCellCoord(cell.z);
    goal.maxX = UnsignedCellCoord(cell.x) + 1;
    goal.maxZ = UnsignedCellCoord(cell.z) + 1;
    return goal;
  }

  [[nodiscard]] std::uint32_t PackCell(
    const SOCellPos& cell
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(cell);
  }

  /**
   * Compares one pair of heading-delta lanes and returns true when the lane
   * vectors differ.
   */
  [[nodiscard]] bool HeadingDeltaMismatch(
    const std::int32_t lhs[2],
    const std::int32_t rhs[2]
  ) noexcept
  {
    return lhs[0] != rhs[0] || lhs[1] != rhs[1];
  }

  void DetachWeakUnit(
    WeakPtr<Unit>& link
  ) noexcept
  {
    link.ResetFromObject(nullptr);
  }

  [[nodiscard]] Unit* GetOwningUnit(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    return navigator.mPathFinder ? navigator.mPathFinder->mUnit : nullptr;
  }

  [[nodiscard]] const COGrid* GetPathingGrid(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    const auto* const pathFinder = navigator.mPathFinder;
    if (pathFinder && pathFinder->mOGrid) {
      return pathFinder->mOGrid;
    }

    return navigator.mSim ? navigator.mSim->mOGrid : nullptr;
  }

  [[nodiscard]] const Sim* GetPathingSim(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    const auto* const pathFinder = navigator.mPathFinder;
    if (pathFinder && pathFinder->mSim) {
      return pathFinder->mSim;
    }
    return navigator.mSim;
  }

  [[nodiscard]] const SFootprint* GetActiveFootprint(
    const CAiPathNavigator& navigator
  ) noexcept
  {
    const auto* const pathFinder = navigator.mPathFinder;
    if (!pathFinder || !pathFinder->mUnit) {
      return nullptr;
    }
    return pathFinder->GetFootprint();
  }

  /**
   * The unit's current layer: `Entity::mVarDat.mLayerMask`.
   */
  [[nodiscard]] std::uint32_t ReadUnitLayerToken(
    const Unit* const unit
  ) noexcept
  {
    if (!unit) {
      return 0;
    }
    return static_cast<std::uint32_t>(unit->mVarDat.mLayerMask);
  }

  void ClearUnitPathingBusyBit(
    Unit* const unit
  )
  {
    if (!unit) {
      return;
    }
    // Searches running ahead read other units' states (SimSharedField.h).
    SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~kUnitPathingBusyFlag);
  }

  void SetUnitPathBits(
    Unit* const unit,
    const std::uint64_t bits
  )
  {
    if (!unit) {
      return;
    }
    SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | bits); // SimSharedField.h
  }

  /**
   * Resets one nav-path span to empty content while preserving allocated storage and base pointer ownership. Fidelity
   * fix: the real body is a single comparison -- `if (finish != start) finish = start;`.
   */
  void ResetPathContent(
    SNavPath& path
  ) noexcept
  {
    if (path.finish != path.start) {
      path.finish = path.start;
    }
  }

  /**
   * Returns active path-cell count when path storage is allocated; otherwise
   * returns zero.
   */
  [[nodiscard]] std::int32_t CountPathCellsIfAllocated(
    const SNavPath& path
  ) noexcept
  {
    if (path.start == nullptr) {
      return 0;
    }
    return static_cast<std::int32_t>(path.finish - path.start);
  }

  /**
   * Builds one cell projection from `toCell` toward `fromCell` by `distance`
   * units using truncating scalar conversion semantics.
   */
  [[nodiscard]] SOCellPos ProjectCellToward(
    const SOCellPos fromCell,
    const SOCellPos toCell,
    const float distance
  )
  {
    // Both cells' words are taken with `movzx`.
    float deltaX = static_cast<float>(UnsignedCellCoord(fromCell.x) - UnsignedCellCoord(toCell.x));
    float deltaZ = static_cast<float>(UnsignedCellCoord(fromCell.z) - UnsignedCellCoord(toCell.z));
    const float lengthSquared = (deltaX * deltaX) + (deltaZ * deltaZ);

    if (lengthSquared != 0.0f) {
      const float scale = distance / std::sqrt(lengthSquared);
      deltaX *= scale;
      deltaZ *= scale;
    }

    SOCellPos out{};
    out.x = static_cast<std::int16_t>(static_cast<std::int32_t>(toCell.x) + static_cast<std::int32_t>(deltaX));
    out.z = static_cast<std::int16_t>(static_cast<std::int32_t>(toCell.z) + static_cast<std::int32_t>(deltaZ));
    return out;
  }

  std::int32_t ConsumePathPrefix(
    CAiPathNavigator& navigator,
    std::int32_t requestedCount
  )
  {
    SOCellPos* const pathBegin = navigator.mPath.start;
    std::int32_t pathCount = 0;
    if (pathBegin) {
      pathCount = static_cast<std::int32_t>(navigator.mPath.finish - pathBegin);
    }

    std::int32_t consumeCount = requestedCount;
    if (consumeCount >= pathCount) {
      consumeCount = pathCount;
    }
    if (consumeCount < 0) {
      consumeCount = 0;
    }

    SOCellPos* readCursor = pathBegin ? (pathBegin + consumeCount) : nullptr;
    if (pathBegin && readCursor && readCursor != pathBegin) {
      SOCellPos* writeCursor = pathBegin;
      while (readCursor != navigator.mPath.finish) {
        *writeCursor = *readCursor;
        ++writeCursor;
        ++readCursor;
      }
      navigator.mPath.finish = writeCursor;
    }

    if (!navigator.mPath.start || navigator.mPath.finish == navigator.mPath.start) {
      navigator.mPathRetryDelayFrames = 0;
    }

    const std::int32_t updatedIndex = navigator.mLastPathNodeIndex - consumeCount;
    navigator.mLastPathNodeIndex = (updatedIndex <= -1) ? -1 : updatedIndex;
    return updatedIndex;
  }

  /**
   * Appends one cell payload to a nav-path span, using the direct-capacity lane
   * when storage is available.
   */
  void AppendPathCellFast(
    SNavPath& path,
    const SOCellPos& cell
  )
  {
    if (!path.start || path.finish >= path.capacity) {
      path.AppendCell(cell);
      return;
    }

    *path.finish = cell;
    ++path.finish;
  }

  /**
   * Fractional probe points inside a grid cell, used to place the endpoints of a
   * clearance walk. A straight step only has to clear the middle of its lane; a
   * diagonal step has to clear both cells it squeezes between, so it is walked
   * twice with the probe pushed against opposite corners.
   */
  constexpr float kCellProbeLowCorner = 0.1f;
  constexpr float kCellProbeHighCorner = 0.9f;
  constexpr float kCellProbeCentre = 0.5f;

  /**
   * The clearance walk visits every cell the segment crosses, so it steps one
   * whole grid cell at a time.
   */
  constexpr std::int32_t kClearanceWalkStep = 1;

  /**
   * Walks the grid line joining `fromCell` and `toCell` - both displaced by the same fractional in-cell probe point -
   * and returns false at the first cell along it where `unit`'s footprint does not fit.
   */
  [[nodiscard]] bool IsFootprintClearAlongCellLine(
    const Unit& unit,
    const COGrid& grid,
    const SOCellPos fromCell,
    const SOCellPos toCell,
    const float probeOffsetX,
    const float probeOffsetZ
  )
  {
    GridTraversalLine walkLine{};
    InitGridTraversalLine(
      walkLine,
      kClearanceWalkStep,
      static_cast<float>(toCell.x) + probeOffsetX,
      static_cast<float>(fromCell.x) + probeOffsetX,
      static_cast<float>(fromCell.z) + probeOffsetZ,
      static_cast<float>(toCell.z) + probeOffsetZ
    );

    const ELayer unitLayer = unit.mVarDat.mLayerMask;
    const SFootprint& footprint = unit.GetFootprint();

    // Post-tested walk: the starting cell is always probed, even when the
    // segment is already past its end, and the end test only runs after a step.
    for (;;) {
      std::int32_t cellX = 0;
      std::int32_t cellZ = 0;
      GetGridTraversalCell(walkLine, cellX, cellZ);

      SOCellPos walkCell{};
      walkCell.x = static_cast<std::int16_t>(cellX);
      walkCell.z = static_cast<std::int16_t>(cellZ);

      EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, *grid.sim->mMapData, walkCell);
      if (unitLayer == LAYER_Water) {
        const std::uint8_t masked = std::to_underlying(occupancyCaps) & ~std::to_underlying(EOccupancyCaps::OC_SUB);
        occupancyCaps = static_cast<EOccupancyCaps>(masked);
      }

      if (std::to_underlying(OCCUPY_FootprintFits(grid, walkCell, footprint, occupancyCaps)) == 0u) {
        return false;
      }

      AdvanceGridTraversalEdge(walkLine);
      if (IsGridTraversalBeyondEnd(walkLine)) {
        return true;
      }
    }
  }

  /**
   * Clearance test for one `fromCell` -> `toCell` step. An axis-aligned step is cleared by a single walk down the
   * centre of its lane.
   */
  [[nodiscard]] bool IsCellStepClearForUnit(
    const Unit& unit,
    const COGrid& grid,
    const SOCellPos fromCell,
    const SOCellPos toCell
  )
  {
    if (fromCell.x == toCell.x || fromCell.z == toCell.z) {
      return IsFootprintClearAlongCellLine(unit, grid, fromCell, toCell, kCellProbeCentre, kCellProbeCentre);
    }

    const bool movesAlongMainDiagonal =
      (toCell.x > fromCell.x && toCell.z > fromCell.z) || (toCell.x < fromCell.x && toCell.z < fromCell.z);

    if (movesAlongMainDiagonal) {
      if (!IsFootprintClearAlongCellLine(unit, grid, fromCell, toCell, kCellProbeLowCorner, kCellProbeHighCorner)) {
        return false;
      }
      return IsFootprintClearAlongCellLine(unit, grid, fromCell, toCell, kCellProbeHighCorner, kCellProbeLowCorner);
    }

    if (!IsFootprintClearAlongCellLine(unit, grid, fromCell, toCell, kCellProbeLowCorner, kCellProbeLowCorner)) {
      return false;
    }
    return IsFootprintClearAlongCellLine(unit, grid, fromCell, toCell, kCellProbeHighCorner, kCellProbeHighCorner);
  }

  /**
   * Added in our engine implementation (sim_NavigatorsAhead): the answer to a question of the navigator's turn, from
   * those found ahead of it or from `workOut`.
   */
  template <class TWorkOut>
  [[nodiscard]] bool Answer(
    [[maybe_unused]] const CAiPathNavigator& navigator,
    [[maybe_unused]] const ENavQuestion question,
    [[maybe_unused]] const SOCellPos from,
    [[maybe_unused]] const SOCellPos to,
    const TWorkOut& workOut
  )
  {
#if SCFA_ARCH_64BIT // sim_NavigatorsAhead
    if (navigator.mAnswers != nullptr) {
      const std::uint8_t mode = question == ENavQuestion::Fits ? 0u : navigator.mUseExtendedPathProbe != 0u ? 2u : 1u;
      return navigator.mAnswers->Ask({from, to, question, mode, false}, workOut);
    }
#endif
    return workOut();
  }

  /**
   * Tests whether the navigator footprint can occupy `toCell` under current occupancy caps/path-layer rules. Steps
   * longer than one cell fall through to the swept clearance test instead of the single-cell fit.
   */
  [[nodiscard]] bool FitsOnStep(
    const CAiPathNavigator& navigator,
    const SOCellPos fromCell,
    const SOCellPos toCell
  )
  {
    const auto* const pathFinder = navigator.mPathFinder;
    if (!pathFinder || !pathFinder->mUnit) {
      return false;
    }

    const auto* const grid = GetPathingGrid(navigator);

    // A step longer than one cell cannot be answered by a single-cell fit.
    if (ManhattanDistance(fromCell, toCell) > 1) {
      if (!grid) {
        return false;
      }
      return IsCellStepClearForUnit(*pathFinder->mUnit, *grid, fromCell, toCell);
    }

    const auto* const sim = GetPathingSim(navigator);
    if (!grid || !sim || !sim->mMapData) {
      return false;
    }

    const SFootprint& footprint = pathFinder->mUnit->GetFootprint();
    EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, *sim->mMapData, toCell);
    if (pathFinder->mUnit->mVarDat.mLayerMask == LAYER_Water) {
      const std::uint8_t masked = std::to_underlying(occupancyCaps) & ~std::to_underlying(EOccupancyCaps::OC_SUB);
      occupancyCaps = static_cast<EOccupancyCaps>(masked);
    }

    return std::to_underlying(OCCUPY_FootprintFits(*grid, toCell, footprint, occupancyCaps)) != 0u;
  }

  [[nodiscard]] bool CanOccupyTargetCell(
    const CAiPathNavigator& navigator,
    const SOCellPos fromCell,
    const SOCellPos toCell
  )
  {
    return Answer(navigator, ENavQuestion::Fits, fromCell, toCell, [&] {
      return FitsOnStep(navigator, fromCell, toCell);
    });
  }

  /**
   * Evaluates one start->end cell transition with the same mode gate lane used
   * by the navigator direct-transition checks.
   */
  [[nodiscard]] bool IsStepFree(
    const CAiPathNavigator& navigator,
    const SOCellPos fromCell,
    const SOCellPos toCell
  )
  {
    CAiPathFinder* const pathFinder = navigator.mPathFinder;
    if (!pathFinder || !pathFinder->mUnit) {
      return false;
    }

    const COGrid* const grid = GetPathingGrid(navigator);
    if (!grid) {
      return false;
    }

    // Leader / extended-probe transitions use blocker mode 2, all others mode 1.
    const std::int32_t transitionMode = (navigator.mUseExtendedPathProbe != 0u) ? 2 : 1;
    return !PathTransitionBlocked(toCell, fromCell, *const_cast<COGrid*>(grid), pathFinder->mUnit, transitionMode);
  }

  [[nodiscard]] bool CanPathCellTransition(
    const CAiPathNavigator& navigator,
    const SOCellPos fromCell,
    const SOCellPos toCell
  )
  {
    return Answer(navigator, ENavQuestion::Step, fromCell, toCell, [&] {
      return IsStepFree(navigator, fromCell, toCell);
    });
  }

  /**
   * Projects one target cell into world-space, applies the long-step traversal
   * gate, then validates occupancy at that target.
   */
  [[nodiscard]] bool IsWayFree(
    const CAiPathNavigator& navigator,
    const SOCellPos targetCell
  )
  {
    const auto* const pathFinder = navigator.mPathFinder;
    if (!pathFinder || !pathFinder->mUnit) {
      return false;
    }

    const auto* const sim = GetPathingSim(navigator);
    if (!sim || !sim->mMapData) {
      return false;
    }

    const SFootprint& footprint = pathFinder->mUnit->GetFootprint();
    const moho::math::Vector3f targetWorldPos = COORDS_ToWorldPos(
      sim->mMapData, targetCell, static_cast<ELayer>(footprint.mOccupancyCaps), footprint.mSizeX, footprint.mSizeZ
    );
    // This had neither of those: the swept call was replaced by a
    // `CanTraverseCell(targetCell)` endpoint test gated on a `hasSegment`
    // comparison and a Manhattan-distance check. The consequence is that the
    // target-point advance was allowed to skip to a far path node without
    // anything examining the ground between here and there, so a unit
    // string-pulled straight across obstacles the path had routed around.
    COGrid* const grid = const_cast<COGrid*>(GetPathingGrid(navigator));
    if (grid == nullptr) {
      return false;
    }

    const int sweepMode = (navigator.mUseExtendedPathProbe != 0u) ? 2 : 1;
    if (SweptPathBlockedByUnit(*grid, pathFinder->mUnit, pathFinder->mUnit->GetPosition(), targetWorldPos, sweepMode)) {
      return false;
    }

    return IsStepFree(navigator, targetCell, targetCell);
  }

  [[nodiscard]] bool CanReachCellFromCurrent(
    const CAiPathNavigator& navigator,
    const SOCellPos targetCell
  )
  {
    return Answer(navigator, ENavQuestion::Reach, SOCellPos{}, targetCell, [&] {
      return IsWayFree(navigator, targetCell);
    });
  }

  [[nodiscard]] bool UpdateForwardProbeFlag(
    CAiPathNavigator& navigator
  )
  {
    if (!navigator.mPathFinder) {
      navigator.mHasForwardProbe = 0;
      return false;
    }

    // OCCUPY_FootprintFits gets -1 -- OC_ANY, with no water-layer OC_SUB
    // masking.
    const COGrid* const grid = GetPathingGrid(navigator);
    const bool canOccupyCurrent = grid != nullptr && navigator.mPathFinder->mUnit != nullptr &&
      OCCUPY_FootprintFits(
        *grid, navigator.mCurrentPos, navigator.mPathFinder->mUnit->GetFootprint(), EOccupancyCaps::OC_ANY
      ) != static_cast<EOccupancyCaps>(0u);
    const bool canReachForward = CanReachCellFromCurrent(navigator, navigator.mCurrentPos);
    navigator.mHasForwardProbe = (canOccupyCurrent && canReachForward) ? 1u : 0u;
    return navigator.mHasForwardProbe != 0u;
  }

  [[nodiscard]] bool IsUnderwaterRouteCellForUnit(
    const STIMap& map,
    const Unit& unit,
    const SOCellPos& targetCell
  )
  {
    const moho::math::Vector3f worldPos = COORDS_ToWorldPos(&map, targetCell, unit.GetFootprint());
    return !map.AboveWater(worldPos);
  }

  /**
   * Selects alternate-footprint pathing for FAVORSWATER units when current and
   * queued command destinations remain underwater for the coordinating group.
   */
  void UpdateWaterFavorAltFootprintMode(
    CAiPathNavigator& navigator
  )
  {
    constexpr const char* kWaterFavorCategory = "FAVORSWATER";

    CAiPathFinder* const pathFinder = navigator.mPathFinder;
    Unit* const ownerUnit = pathFinder ? pathFinder->mUnit : nullptr;
    if (!ownerUnit || !ownerUnit->IsInCategory(kWaterFavorCategory)) {
      return;
    }

    (void)WriteUnitAltFootprintFlag(ownerUnit, 0u);

    const Sim* const sim = GetPathingSim(navigator);
    const STIMap* const map = sim ? sim->mMapData : nullptr;
    if (!map) {
      return;
    }

    CUnitCommand* const currentCommand =
      (ownerUnit->CommandQueue != nullptr) ? ownerUnit->CommandQueue->GetCurrentCommand() : nullptr;

    if (!currentCommand) {
      if (!map->AboveWater(ownerUnit->GetPosition())) {
        const SOCellPos goalAnchorCell = GoalAnchorCell(navigator.mGoal);
        if (IsUnderwaterRouteCellForUnit(*map, *ownerUnit, goalAnchorCell)) {
          (void)WriteUnitAltFootprintFlag(ownerUnit, 1u);
        }
      }
      return;
    }

    bool hasSurfaceTransitionUnit = false;
    for (Entity* const entry : currentCommand->mUnitSet.mVec) {
      Unit* const candidateUnit = static_cast<Unit*>(entry);
      if (!candidateUnit || candidateUnit->IsDead() || candidateUnit->DestroyQueued()) {
        continue;
      }

      if (!candidateUnit->IsInCategory(kWaterFavorCategory)) {
        continue;
      }

      SOCellPos currentCommandCell{};
      (void)CUnitCommand::GetPosition(currentCommand, candidateUnit, &currentCommandCell);

      const bool unitIsUnderwaterNow = !map->AboveWater(candidateUnit->GetPosition());
      const bool commandCellUnderwater = IsUnderwaterRouteCellForUnit(*map, *candidateUnit, currentCommandCell);

      if (unitIsUnderwaterNow && commandCellUnderwater) {
        CUnitCommand* const nextCommand =
          (candidateUnit->CommandQueue != nullptr) ? candidateUnit->CommandQueue->GetCurrentCommand() : nullptr;
        if (!nextCommand || nextCommand == currentCommand) {
          continue;
        }

        SOCellPos nextCommandCell{};
        (void)CUnitCommand::GetPosition(nextCommand, candidateUnit, &nextCommandCell);
        if (IsUnderwaterRouteCellForUnit(*map, *candidateUnit, nextCommandCell)) {
          continue;
        }
      }

      hasSurfaceTransitionUnit = true;
      break;
    }

    if (!hasSurfaceTransitionUnit) {
      (void)WriteUnitAltFootprintFlag(ownerUnit, 1u);
    }
  }

  /**
   * Returns the longest direct-reachable prefix index that preserves heading
   * continuity from the current cell into the active path span.
   */
  [[nodiscard]] std::int32_t ComputeDirectPrefixSpan(
    CAiPathNavigator& navigator
  )
  {
    if (navigator.mPath.CountInt() <= 0) {
      return 0;
    }

    if (PackCell(navigator.mCurrentPos) == PackCell(navigator.mPath.start[0]) && navigator.mPath.CountInt() > 1) {
      (void)ConsumePathPrefix(navigator, 1);
    }

    const std::int32_t pathSize = navigator.mPath.CountInt();
    if (pathSize <= 0) {
      return 0;
    }

    const SOCellPos firstCell = navigator.mPath.start[0];
    if (
      std::abs(UnsignedCellCoord(firstCell.x) - UnsignedCellCoord(navigator.mCurrentPos.x)) > 1 ||
      std::abs(UnsignedCellCoord(firstCell.z) - UnsignedCellCoord(navigator.mCurrentPos.z)) > 1 ||
      !CanOccupyTargetCell(navigator, navigator.mCurrentPos, firstCell) ||
      !CanReachCellFromCurrent(navigator, firstCell)
    ) {
      return 0;
    }

    std::int32_t bestIndex = 0;
    const std::int32_t headingDelta[2] = {
      UnsignedCellCoord(firstCell.x) - UnsignedCellCoord(navigator.mCurrentPos.x),
      UnsignedCellCoord(firstCell.z) - UnsignedCellCoord(navigator.mCurrentPos.z),
    };

    for (std::int32_t idx = 1; idx < pathSize; ++idx) {
      const SOCellPos prev = navigator.mPath.start[idx - 1];
      const SOCellPos cell = navigator.mPath.start[idx];
      const std::int32_t nextDelta[2] = {
        UnsignedCellCoord(cell.x) - UnsignedCellCoord(prev.x),
        UnsignedCellCoord(cell.z) - UnsignedCellCoord(prev.z),
      };

      if (HeadingDeltaMismatch(nextDelta, headingDelta)) {
        break;
      }

      if (!CanOccupyTargetCell(navigator, navigator.mCurrentPos, cell) || !CanReachCellFromCurrent(navigator, cell)) {
        break;
      }

      bestIndex = idx;
    }

    return bestIndex;
  }

  /**
   * Each navigator looks for a shortcut in its own steps only, others while it is in a formation.
   */
  [[nodiscard]] bool IsProbeTick(
    const CAiPathNavigator& navigator,
    const std::uint32_t tick
  ) noexcept
  {
    return navigator.mIsInFormation != 0u ? navigator.mTickBucket13 == static_cast<std::int32_t>(tick % 13u)
                                          : navigator.mTickBucket7 == static_cast<std::int32_t>(tick % 7u);
  }

  /**
   * The cell to which the unit, `distance` from its target point, looks for a shortcut.
   */
  [[nodiscard]] SOCellPos ShortcutProbeCell(
    const Unit& unit,
    const SOCellPos currentPos,
    const SOCellPos targetPos,
    const float distance
  )
  {
    const SFootprint& footprint = unit.GetFootprint();
    const std::uint8_t extent = footprint.mSizeX > footprint.mSizeZ ? footprint.mSizeX : footprint.mSizeZ;
    float probeRadius = static_cast<float>(extent) * 4.0f;
    const float speedRadius = unit.GetBlueprint()->Physics.MaxSpeed * 4.0f;
    if (speedRadius > probeRadius) {
      probeRadius = speedRadius;
    }
    return (distance > probeRadius) ? ProjectCellToward(targetPos, currentPos, probeRadius) : targetPos;
  }

  /**
   * The cell to which the unit looks on the way to its place in the formation.
   */
  [[nodiscard]] SOCellPos SlotProbeCell(
    const SOCellPos currentPos,
    const SOCellPos slotCell
  )
  {
    // `fcomip / jbe`: 10 unless the slot is strictly closer.
    float probeRadius = CellDistance(currentPos, slotCell);
    if (!(10.0f > probeRadius)) {
      probeRadius = 10.0f;
    }
    return ProjectCellToward(slotCell, currentPos, probeRadius);
  }

  [[nodiscard]] bool HasMoved(
    const Unit& unit
  ) noexcept
  {
    const moho::math::Vector3f& now = unit.mVarDat.mCurTransform.pos_;
    const moho::math::Vector3f& before = unit.mVarDat.mLastTransform.pos_;
    return (now.x != before.x) || (now.y != before.y) || (now.z != before.z);
  }

  [[nodiscard]] EAiPathSearchType AsSearchType(
    const std::int32_t mode
  ) noexcept
  {
    switch (mode) {
    case 1:
      return AIPATHSEARCH_Initial;
    case 2:
      return AIPATHSEARCH_Repath;
    case 3:
      return AIPATHSEARCH_Leader;
    default:
      return AIPATHSEARCH_None;
    }
  }
} // namespace

scfa::RType* CAiPathNavigator::sType = nullptr;

/**
 * Initializes one detached navigator object for reflection construction paths.
 */
CAiPathNavigator::CAiPathNavigator()
  : mState(AIPATHNAVSTATE_Idle)
  , mPathFinder(nullptr)
  , mPath{}
  , mCurrentPos{0, 0}
  , mTargetPos{0, 0}
  , mLastBlockedCell(0)
  , mGoal{}
  , mLastPathLayerToken(0u)
  , mSim(nullptr)
  , mLastPathNodeIndex(-1)
  , mPathSearchFailCount(0)
  , mPathRetryDelayFrames(0)
  , mNoForwardDistanceFailCount(0)
  , mRepathDistanceThreshold(std::numeric_limits<float>::infinity())
  , mLastRepathTick(0)
  , mNoProgressTickCount(0)
  , mLastFormationSyncTick(0)
  , mLeaderLink{}
  , mLeaderTargetPos(moho::math::Vector3f::Zero())
  , mIsInFormation(0)
  , mLeaderBusy(0)
  , mHasLeaderTargetPos(0)
  , mHasForwardProbe(0)
  , mRepathRequested(0)
  , mUseExtendedPathProbe(0)
  , mTargetWithinOneCell(0)
  , mPathRequestMode(0)
  , mPathRequestCountdown(0)
  , mTickBucket7(0)
  , mTickBucket13(0)
{
  mPath.start = nullptr;
  mPath.finish = nullptr;
  mPath.capacity = nullptr;
}

CAiPathNavigator::CAiPathNavigator(
  Unit* const unit
)
  : mState(AIPATHNAVSTATE_Idle)
  , mPathFinder(nullptr)
  , mPath{}
  , mCurrentPos{0, 0}
  , mTargetPos{0, 0}
  , mLastBlockedCell(0)
  , mGoal{}
  , mLastPathLayerToken(unit ? ReadUnitLayerToken(unit) : 0u)
  , mSim(unit ? unit->SimulationRef : nullptr)
  , mLastPathNodeIndex(-1)
  , mPathSearchFailCount(0)
  , mPathRetryDelayFrames(0)
  , mNoForwardDistanceFailCount(0)
  , mRepathDistanceThreshold(std::numeric_limits<float>::infinity())
  , mLastRepathTick(0)
  , mNoProgressTickCount(0)
  , mLastFormationSyncTick(0)
  , mLeaderLink{}
  , mLeaderTargetPos(moho::math::Vector3f::Zero())
  , mIsInFormation(0)
  , mLeaderBusy(0)
  , mHasLeaderTargetPos(0)
  , mHasForwardProbe(0)
  , mRepathRequested(0)
  , mUseExtendedPathProbe(0)
  , mTargetWithinOneCell(0)
  , mPathRequestMode(0)
  , mPathRequestCountdown(0)
  , mTickBucket7(unit ? (unit->GetEntityId() % 7) : 0)
  , mTickBucket13(unit ? (unit->GetEntityId() % 13) : 0)
{
  mPath.start = nullptr;
  mPath.finish = nullptr;
  mPath.capacity = nullptr;

  mPathFinder = new CAiPathFinder();
  mPathFinder->SetUnit(unit);
}

CAiPathNavigator::~CAiPathNavigator()
{
#if SCFA_ARCH_64BIT
  navigators_ahead::Gone(*this); // Added in our engine implementation (sim_NavigatorsAhead)
#endif
  PATH_AheadUnwatch(*this); // Added in our engine implementation (sim_PathAheadExpected)
  DetachWeakUnit(mLeaderLink);
  mPath.FreeStorage();

  if (mPathFinder) {
    SCFA_NONVIRTUAL_DESTROY(delete mPathFinder);
    mPathFinder = nullptr;
  }

  // The `Listener` base's node leaves the path finder's ring in its own
  // destructor.
}

void CAiPathNavigator::SetState(
  const EAiPathNavigatorState state
)
{
  mState = state;
  if (const Unit* const unit = GetOwningUnit(*this); unit != nullptr) {
    UNIT_NoteOwnInput(*unit); // its speed in a formation depends on whether it follows the leader
  }
}

void CAiPathNavigator::OnEvent(
  const SNavPath& path
)
{
  NAV_AheadBeforeChange(*this); // Added in our engine implementation (sim_NavigatorsAhead)
  ListUnlink();

  Unit* const unit = GetOwningUnit(*this);
  const std::int32_t incomingCount = path.CountInt();

  // Trace the delivered path and fold its size and every cell into the desync
  // checksum before the state machine runs.
  if (mSim != nullptr && unit != nullptr) {
    mSim->Logf(
      "CAiPathNavigator::OnEvent() for 0x%08x: pathSize=%d, state=%d, PSFC=%d, NFDS=%d\n",
      static_cast<std::uint32_t>(unit->GetEntityId()),
      incomingCount,
      static_cast<int>(mState),
      mPathSearchFailCount,
      mNoForwardDistanceFailCount
    );
    mSim->mContext.Update(&incomingCount, sizeof(incomingCount));
    for (std::int32_t index = 0; index < incomingCount; ++index) {
      const SOCellPos& cell = path.start[index];
      mSim->Logf(
        "  newpath[%d]=<%d,%d>\n",
        index,
        static_cast<int>(static_cast<std::uint16_t>(cell.x)),
        static_cast<int>(static_cast<std::uint16_t>(cell.z))
      );
      mSim->mContext.UpdateAsIs(cell);
    }
  }
  if (mState == AIPATHNAVSTATE_PathEvent3) {
    mPath.AssignCopy(path);
    ClearUnitPathingBusyBit(unit);

    if (mPath.CountInt() == 0) {
      SetState(AIPATHNAVSTATE_Failed);
      mPathRetryDelayFrames = 0;
      SetUnitPathBits(unit, kUnitPathFlag);
      if (unit && unit->IsUnitState(UNITSTATE_Patrolling)) {
        SetUnitPathBits(unit, kUnitPatrolStallFlag);
      }
      return;
    }

    const SOCellPos tailCell = mPath.finish[-1];
    if (!IsCellInGoal(tailCell)) {
      SetUnitPathBits(unit, kUnitPathFlag);
      const SOCellPos centerCell = GoalCenterCell(mGoal);
      if (CanOccupyTargetCell(*this, centerCell, centerCell)) {
        AppendPathCellFast(mPath, centerCell);
      }
    }

    // The state-3 tail never resets PSFC.
    mPathRetryDelayFrames = 0;
    mRepathDistanceThreshold = scfa::pInf;
    SetState(AIPATHNAVSTATE_HasPath);
    if (mPathFinder) {
      PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
      mPathFinder->mSearchType = AIPATHSEARCH_None;
    }
    return;
  }

  if (mState != AIPATHNAVSTATE_PathEvent4) {
    SCFA_ASSERT(false);
    return;
  }

  if (incomingCount == 0) {
    if (mPathSearchFailCount >= 3) {
      ++mNoForwardDistanceFailCount;
      if (mNoForwardDistanceFailCount >= 3) {
        SetState(AIPATHNAVSTATE_Failed);
        mPathRetryDelayFrames = 0;
      } else {
        mPathSearchFailCount = 0;
        RequestPath(1);
      }
      return;
    }

    ++mPathSearchFailCount;
    mPathRetryDelayFrames = 10;
    PATH_AheadWatch(*this, mPathRetryDelayFrames);
    return;
  }

  bool mergedWithFront = false;
  if (mPath.CountInt() > 0) {
    const SOCellPos incomingBack = path.finish[-1];
    if (incomingBack.x == mPath.start[0].x && incomingBack.z == mPath.start[0].z) {
      mLastBlockedCell = 0;
      mPathSearchFailCount = 0;

      if (incomingCount > 1) {
        mPath.PrependCells(path.start, path.finish - 1);
      }
      mergedWithFront = true;
    }
  }

  if (!mergedWithFront) {
    if (mPath.CountInt() > 0 && incomingCount <= 2) {
      const SOCellPos firstCell = mPath.start[0];
      const bool canStayOnFirstCell =
        CanOccupyTargetCell(*this, firstCell, firstCell) && CanPathCellTransition(*this, firstCell, firstCell);
      if (canStayOnFirstCell) {
        const std::uint32_t packedFirstCell = PackCell(firstCell);
        if (mLastBlockedCell == packedFirstCell) {
          SetState(AIPATHNAVSTATE_Failed);
          mPathRetryDelayFrames = 0;
          mPathSearchFailCount = 0;
          return;
        }
        mLastBlockedCell = packedFirstCell;
      } else {
        if (mPathSearchFailCount < 3) {
          ++mPathSearchFailCount;
          mPathRetryDelayFrames = 10;
          PATH_AheadWatch(*this, mPathRetryDelayFrames);
          return;
        }
        SetState(AIPATHNAVSTATE_Failed);
        mPathRetryDelayFrames = 0;
        mPathSearchFailCount = 0;
        return;
      }
    }

    mPath.PrependCells(path.start, path.finish);
  }

  // NFDS survives; only ResetPathState clears it.
  mPathRetryDelayFrames = 0;
  mRepathDistanceThreshold = scfa::pInf;
  if (mPathFinder) {
    PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
    mPathFinder->mSearchType = AIPATHSEARCH_None;
  }

  const std::int32_t mergeAdjust = mergedWithFront ? 1 : 0;
  const std::int32_t baseIndex = (mLastPathNodeIndex < 0) ? 0 : mLastPathNodeIndex;
  mLastPathNodeIndex = baseIndex + incomingCount - mergeAdjust;

  SetState(AIPATHNAVSTATE_HasPath);
}

void CAiPathNavigator::ConfigureGoal(
  const SAiNavigatorGoal& goal,
  const bool ignoreFormation
)
{
  NAV_AheadBeforeChange(*this); // Added in our engine implementation (sim_NavigatorsAhead)
  mGoal = goal;
  mLastFormationSyncTick = 0;
  DetachWeakUnit(mLeaderLink);
  mLeaderBusy = 0;
  mHasLeaderTargetPos = 0;
  mLeaderTargetPos = moho::math::Vector3f::Zero();

  Unit* const unit = mPathFinder->mUnit;
  SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~kUnitPathFlag); // SimSharedField.h

  // A unit moving under a Form* command joins its formation (the flag is left
  // as it was when formation is ignored), links the formation leader, and --
  // unless it leads -- holds until the leader paths.
  if (ignoreFormation) {
    return;
  }

  IFormationInstance* const formation = unit->GetFormation();
  mIsInFormation = (formation != nullptr && formation->CommandIsForm()) ? 1u : 0u;
  if (mIsInFormation == 0u) {
    return;
  }

  mLeaderLink.Set(unit->mInfoCache.mFormationLeadRef.GetObjectPtr());
  Unit* const leader = mLeaderLink.GetObjectPtr();
  if (leader != nullptr && leader != unit) {
    mLeaderBusy = 1;
  }
}

void CAiPathNavigator::ResetPathState()
{
  PATH_BeforeNavigatorUse(*this); // Added in our engine implementation (sim_PathWorkLater)
  NAV_AheadBeforeChange(*this);   // Added in our engine implementation (sim_NavigatorsAhead)
  // It deliberately leaves the repath threshold/tick, the
  // no-progress counter, the layer token, the forward-probe
  // flag, the last node index, the blocked cell and the request
  // countdown untouched: a stalled counter carried into a new order is what
  // makes the next HasPath tick re-advance.
  mTargetPos = mCurrentPos;
  ListUnlink();

  // A search still queued on the army path queue is pulled off it, and the
  // recently-searched rect history is cleared. The path itself
  // and the finder's search type are left alone.
  if (mPathFinder) {
    if (mPathFinder->mIsQueuedOnPathQueue != 0u) {
      PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
      mPathFinder->mIsQueuedOnPathQueue = 0;
      mPathFinder->IPathTraveler::ListUnlink();
    }
    mPathFinder->ClearRectHistory();
  }

  mTargetWithinOneCell = 0;
  Unit* const unit = GetOwningUnit(*this);
  if (unit) {
    // Only the path-problem and pathing-busy bits; the patrol-stall bit
    // survives a reset.
    SIM_SharedWrite(
      unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(kUnitPathFlag | kUnitPathingBusyFlag)
    ); // SimSharedField.h
    (void)WriteUnitAltFootprintFlag(unit, 0u);
  }

  SetState(AIPATHNAVSTATE_Idle);
  mUseExtendedPathProbe = 0;
  mLeaderTargetPos = moho::math::Vector3f::Zero();
  mPathRetryDelayFrames = 0;
  mPathSearchFailCount = 0;
  mNoForwardDistanceFailCount = 0;
  mLastFormationSyncTick = 0;
  mLeaderBusy = 0;
  mHasLeaderTargetPos = 0;
  mIsInFormation = 0;
  DetachWeakUnit(mLeaderLink);
  mRepathRequested = 0;
}

void CAiPathNavigator::BeginThinking()
{
  NAV_AheadBeforeChange(*this); // Added in our engine implementation (sim_NavigatorsAhead)
  SetState(AIPATHNAVSTATE_Thinking);
  mPathRequestMode = 0;
  mPathRequestCountdown = 1;

  // A unit moving in formation (and not loading onto or waiting for a
  // transport) holds its path request back by its formation priority, so a
  // formation's members ask for paths staggered over ticks.
  Unit* const unit = mPathFinder->mUnit;
  if (unit == nullptr || unit->IsUnitState(UNITSTATE_TransportLoading) || unit->IsUnitState(UNITSTATE_WaitForFerry)) {
    PATH_AheadWatch(*this, mPathRequestCountdown);
    return;
  }

  IFormationInstance* const formation = unit->GetFormation();
  if (formation != nullptr && formation->Contains(unit, false)) {
    mPathRequestCountdown = formation->GetPriority(unit, nullptr);
  }
  PATH_AheadWatch(*this, mPathRequestCountdown);
}

void CAiPathNavigator::RequestPath(
  const std::int32_t requestMode
)
{
  mPathRequestMode = requestMode;
  mLeaderTargetPos = moho::math::Vector3f::Zero();
  mLastBlockedCell = 0;
  mPathRetryDelayFrames = 0;
  mRepathRequested = 0;

  if (!mPathFinder) {
    mHasForwardProbe = 0;
    return;
  }

  if (mAskInto != nullptr) {
    if (mLeaderBusy != 0u || mPathFinder->mAltFootprint != nullptr) {
      return; // no search, or one after a choice of footprint that is written to the unit
    }
    mAskInto->CopySearchInputs(*mPathFinder);
    mPathFinder = mAskInto;
  } else {
    UpdateWaterFavorAltFootprintMode(*this);
  }

  PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
  (void)WritePackedPathCellWordPair(
    &mPathFinder->mAnchorCell, static_cast<std::uint16_t>(mCurrentPos.x), static_cast<std::uint16_t>(mCurrentPos.z)
  );
  mPathFinder->SetGoal(mGoal);
  PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
  mPathFinder->mSearchType = AsSearchType(requestMode);
  if (mAskInto != nullptr) {
    mPathFinder->SetUpSearch();
    return;
  }

  Unit* const unit = GetOwningUnit(*this);
  if (mLeaderBusy == 0u) {
    SetUnitPathBits(unit, kUnitPathingBusyFlag);
    mPathFinder->QueueSearch();
    SetState(AIPATHNAVSTATE_PathEvent3);
    mPathFinder->AddListener(this);
  } else {
    AppendPathCellFast(mPath, GoalAnchorCell(mGoal));
    SetState(AIPATHNAVSTATE_FollowingLeader);
  }

  mTargetWithinOneCell = 0;
  (void)UpdateForwardProbeFlag(*this);
}

void CAiPathNavigator::RequestContinuationPath(
  std::int32_t requestMode
)
{
  if (mPath.CountInt() <= 0) {
    if (mAskInto == nullptr) {
      ResetPathState();
    }
    return;
  }

  if (PackCell(mPath.start[0]) == PackCell(mCurrentPos)) {
    (void)ConsumePathPrefix(*this, 1);
    if (mPath.CountInt() <= 0) {
      if (mAskInto == nullptr) {
        ResetPathState();
      }
      return;
    }
  }

  // Drop leading cells the unit cannot use -- one it cannot occupy
  // (CanOccupyTargetCell), one whose cell is blocked by a mobile unit
  // (CanPathCellTransition), or one within a single step of where it stands --
  // and stop at the first free cell further out. The search below is aimed at
  // that cell. Stopping on a *blocked* cell instead (and never testing
  // occupancy) aimed the continuation search at an unreachable goal, which
  // failed silently (replay 26935800 beat 670).
  while (mPath.CountInt() > 1) {
    const SOCellPos firstCell = mPath.start[0];
    if (
      CanOccupyTargetCell(*this, firstCell, firstCell) && CanPathCellTransition(*this, firstCell, firstCell) &&
      ManhattanDistance(firstCell, mCurrentPos) > 1
    ) {
      break;
    }
    (void)ConsumePathPrefix(*this, 1);
  }

  (void)UpdateForwardProbeFlag(*this);

  Unit* const unit = GetOwningUnit(*this);
  if (unit && unit->IsUnitState(UNITSTATE_Attacking)) {
    requestMode = 3;
    mUseExtendedPathProbe = 1;
  }
  if (requestMode == 3) {
    mUseExtendedPathProbe = 1;
  }

  mTargetWithinOneCell = 0;

  if (!mPathFinder || mPath.CountInt() <= 0) {
    return;
  }
  if (mAskInto != nullptr) {
    mAskInto->CopySearchInputs(*mPathFinder);
    mPathFinder = mAskInto;
  }

  PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
  mPathFinder->mSearchType = AsSearchType(requestMode);
  PATH_AheadFinderWrite(*mPathFinder); // Added in our engine implementation (sim_ParallelPath)
  (void)WritePackedPathCellWordPair(
    &mPathFinder->mAnchorCell, static_cast<std::uint16_t>(mCurrentPos.x), static_cast<std::uint16_t>(mCurrentPos.z)
  );
  mPathFinder->SetGoal(BuildSingleCellGoal(mPath.start[0]));
  if (mAskInto != nullptr) {
    mPathFinder->SetUpSearch();
    return;
  }
  mPathFinder->QueueSearch();

  SetState(AIPATHNAVSTATE_PathEvent4);
  mPathFinder->AddListener(this);
  mPathRetryDelayFrames = 0;
}

void CAiPathNavigator::SetCurrentPosition(
  const moho::math::Vector3f& position
)
{
  const SFootprint* const footprint = GetActiveFootprint(*this);
  if (!footprint) {
    return;
  }

  mCurrentPos = ToCellPos(position, *footprint);

  if (mSim != nullptr && mAskInto == nullptr) {
    mSim->Logf(
      "CAiPathNavigator::SetCurrentPosition() for 0x%08x:\n",
      static_cast<std::uint32_t>(mPathFinder->mUnit->GetEntityId())
    );
    mSim->Logf(
      "  mCurrentPos=<%d,%d>\n",
      static_cast<int>(static_cast<std::uint16_t>(mCurrentPos.x)),
      static_cast<int>(static_cast<std::uint16_t>(mCurrentPos.z))
    );
    mSim->mContext.UpdateAsIs(mCurrentPos);
  }
}

void CAiPathNavigator::SetTargetPoint(
  const std::int32_t targetIndex
)
{
  (void)ConsumePathPrefix(*this, targetIndex);
  if (mPath.CountInt() <= 0) {
    return;
  }

  mTargetPos = mPath.start[0];
  SetState(AIPATHNAVSTATE_HasPath);
  mPathRetryDelayFrames = 0;
  mTargetWithinOneCell = (ManhattanDistance(mCurrentPos, mTargetPos) <= 1) ? 1u : 0u;

  // Trace, fold the new target cell into the desync checksum, then trace the
  // running digest.
  if (mSim != nullptr) {
    mSim->Logf("CAiPathNavigator::SetTargetPoint(%d):\n", targetIndex);
    mSim->Logf(
      "  mTargetPos=<%d,%d>\n",
      static_cast<int>(static_cast<std::uint16_t>(mTargetPos.x)),
      static_cast<int>(static_cast<std::uint16_t>(mTargetPos.z))
    );
    mSim->Logf("  mPath.size()=%d\n", mPath.CountInt());
    mSim->mContext.UpdateAsIs(mTargetPos);
    if (mSim->IsSyncLogOn()) {
      const scfa::MD5Digest digest = mSim->mContext.Digest();
      mSim->Logf("checksum=%s\n", digest.ToString().c_str());
    }
  }
}

bool CAiPathNavigator::TryAdvanceTargetPoint()
{
  const std::int32_t firstReachableIndex = (mHasForwardProbe != 0u) ? std::max(0, ComputeDirectPrefixSpan(*this)) : 0;

  // The path length is read after the direct-prefix scan: that scan consumes the
  // cell the unit already stands on, so the candidate window must not run one
  // cell past the shortened path.
  const std::int32_t pathSize = mPath.CountInt();
  if (pathSize <= 0) {
    return false;
  }
  const std::int32_t furthestCandidateIndex =
    (mHasForwardProbe != 0u) ? std::min(pathSize - 1, std::max(10, firstReachableIndex)) : std::min(pathSize - 1, 1);

  std::int32_t selectedIndex = -1;
  for (std::int32_t idx = furthestCandidateIndex; idx >= firstReachableIndex; --idx) {
    const SOCellPos candidate = mPath.start[idx];
    // FAF patched the original 50-cell constant into a load of the Lua-settable
    // global.
    if (idx != firstReachableIndex && CellDistance(mCurrentPos, candidate) >= gNavigatorPersonalPosMaxDistance) {
      continue;
    }

    // `CanOccupyTargetCell(mCurrentPos, candidate)` and saves the result in a
    // local before the step test runs, so a candidate is accepted only when
    // *both* hold. This call was missing entirely.
    //
    // It is the only static-obstacle test in this loop, and losing it is what
    // let a unit drive into a building. Neither of the two step tests below can
    // stand in for it: both bottom out in `SweptPathBlockedByUnit`, which asks
    // `func_IsSourceUnit`, and that returns "skip" for any candidate failing
    // `IsMobile()` - so a structure is invisible to them by construction. With
    // nothing looking at the ground in between, this loop would string-pull
    // straight across a factory the path search had carefully routed around,
    // take the far node as its target, and drive into it.
    const bool canOccupy = CanOccupyTargetCell(*this, mCurrentPos, candidate);

    // A step longer than one cell sweeps from where the unit is actually
    // standing; a step of one cell or less only asks whether the candidate cell
    // itself is blocked, which `PathTransitionBlocked` answers through
    // `COGrid::UnitIsBlocked`. The form ran both unconditionally and handed the
    // short-step test `mCurrentPos` as its from-cell, which made it a second
    // swept mobile-unit test rather than the endpoint test it is.
    const bool stepClear = (ManhattanDistance(mCurrentPos, candidate) > 1)
      ? CanReachCellFromCurrent(*this, candidate)
      : CanPathCellTransition(*this, candidate, candidate);

    if (canOccupy && stepClear) {
      mHasForwardProbe = 1;
      selectedIndex = idx;
      break;
    }

    if (mHasForwardProbe == 0u && mRepathRequested == 0u) {
      selectedIndex = idx;
      break;
    }
  }

  if (selectedIndex < firstReachableIndex) {
    if (mUseExtendedPathProbe != 0u && furthestCandidateIndex > 0) {
      SetTargetPoint(0);
      mUseExtendedPathProbe = 0;
      return true;
    }

    if (firstReachableIndex > 0) {
      (void)ConsumePathPrefix(*this, firstReachableIndex - 1);
    }
    return false;
  }

  if (
    selectedIndex == 0 && furthestCandidateIndex > firstReachableIndex && mPath.CountInt() > 1 &&
    !CanPathCellTransition(*this, mPath.start[0], mPath.start[1]) && CellDistance(mCurrentPos, mPath.start[0]) < 10.0f
  ) {
    (void)ConsumePathPrefix(*this, 1);
    return false;
  }

  // Advancing clears the extended-probe flag, which drops the
  // transition tests back to blocker mode 1. Clearing mTargetWithinOneCell
  // here instead left the permissive mode-2 probe armed, so the next
  // advance skipped further along the path than the engine does (replay
  // 26935800 beat 659: index 7 vs 3).
  if (mNoProgressTickCount <= 30 || selectedIndex > 0) {
    SetTargetPoint(selectedIndex);
    mUseExtendedPathProbe = 0;
    return true;
  }

  return false;
}

void CAiPathNavigator::UpdateCurrentPosition(
  const moho::math::Vector3f& position
)
{
#if SCFA_ARCH_64BIT
  const NavigatorTurn answers(*this); // Added in our engine implementation (sim_NavigatorsAhead)
#endif
  if (mSim != nullptr) {
    const std::uint32_t unitId = static_cast<std::uint32_t>(mPathFinder->mUnit->GetEntityId());
    mSim->Logf("  in UpdateCurrentPosition() for 0x%08x\n", unitId);
    mSim->mContext.Update(&unitId, sizeof(unitId));
  }

  SetCurrentPosition(position);

  const std::uint32_t currentTick = (mSim != nullptr) ? mSim->mCurTick : 0u;

  if (mPathRequestCountdown > 0) {
    --mPathRequestCountdown;
    if (mPathRequestCountdown == 0) {
      RequestPath(mPathRequestMode);
    }
    mTargetPos = mCurrentPos;
    return;
  }

  if (mPathRetryDelayFrames > 0) {
    --mPathRetryDelayFrames;
    if (mPathRetryDelayFrames == 0) {
      RequestContinuationPath(2);
    }
    return;
  }

  while (mPath.CountInt() > 1) {
    const SOCellPos first = mPath.start[0];
    const SOCellPos second = mPath.start[1];
    if (
      CellDistance(mCurrentPos, first) < CellDistance(mCurrentPos, second) || !CanReachCellFromCurrent(*this, second)
    ) {
      break;
    }
    (void)ConsumePathPrefix(*this, 1);
  }

  if (mState != AIPATHNAVSTATE_HasPath && mState != AIPATHNAVSTATE_FollowingLeader) {
    mTargetPos = mCurrentPos;
    return;
  }

  if (mPath.CountInt() <= 0) {
    SetState(AIPATHNAVSTATE_Failed);
    mPathRetryDelayFrames = 0;
    mTargetPos = mCurrentPos;
    return;
  }

  const SOCellPos pathTail = mPath.finish[-1];
  if (PackCell(mCurrentPos) == PackCell(pathTail)) {
    // Arrival leaves the path itself in place.
    SetState(AIPATHNAVSTATE_Idle);
    mPathRetryDelayFrames = 0;
    mTargetPos = mCurrentPos;
    return;
  }

  Unit* const unit = GetOwningUnit(*this);

  // Straight after the path-tail test, only a RULEUMT_SurfacingSub unit
  // re-paths when its layer changes (surfacing/diving). Amphibious units
  // crossing a shoreline do not.
  if (unit != nullptr && unit->GetBlueprint()->Physics.MotionType == RULEUMT_SurfacingSub) {
    const std::uint32_t layerToken = ReadUnitLayerToken(unit);
    if (layerToken != mLastPathLayerToken) {
      mLastPathLayerToken = layerToken;
      RequestContinuationPath(2);
      return;
    }
  }

  // Staggered shortcut probe. Each navigator only probes on its own tick slot
  // (mTickBucket7, or mTickBucket13 while in a formation). `forceRepath` starts
  // as the pending repath request and is raised when the probe finds the
  // current target unreachable, or a reachable shortcut worth re-planning for;
  // `keepFormationTarget` starts as "no repath pending" and is cleared when the
  // probe fails.
  bool forceRepath = mRepathRequested != 0u;
  bool keepFormationTarget = !forceRepath;
  const float currentTargetDistance = CellDistance(mCurrentPos, mTargetPos);
  if (
    unit != nullptr && PackCell(mCurrentPos) != PackCell(mTargetPos) && mLeaderBusy == 0u &&
    mTargetWithinOneCell == 0u && !forceRepath
  ) {
    if (
      IsProbeTick(*this, currentTick) && mSim != nullptr && mSim->mOGrid != nullptr &&
      std::to_underlying(
        OCCUPY_FootprintFits(*mSim->mOGrid, mCurrentPos, unit->GetFootprint(), static_cast<EOccupancyCaps>(0xFFu))
      ) != 0u
    ) {
      const RUnitBlueprintPhysics& physics = unit->GetBlueprint()->Physics;
      const SOCellPos candidate = ShortcutProbeCell(*unit, mCurrentPos, mTargetPos, currentTargetDistance);
      if (CanOccupyTargetCell(*this, mCurrentPos, candidate) && CanPathCellTransition(*this, mCurrentPos, candidate)) {
        if (physics.TurnRadius > physics.TurnRate && currentTick > static_cast<std::uint32_t>(mLastRepathTick) + 10u) {
          forceRepath = true;
        }
      } else {
        keepFormationTarget = false;
        forceRepath = true;
      }
    }
  }
  // Formation-leader sync, at most once every 100 ticks and only while no
  // repath is pending. The navigator re-reads the formation leader, waits while
  // that leader is still planning, and otherwise steers straight for the unit's
  // formation slot when the way there is clear.
  if (
    unit != nullptr && mIsInFormation != 0u && keepFormationTarget &&
    currentTick > static_cast<std::uint32_t>(mLastFormationSyncTick) + 100u
  ) {
    if (unit->GetFormation() == nullptr) {
      mIsInFormation = 0;
      DetachWeakUnit(mLeaderLink);
      mHasLeaderTargetPos = 0;
      mLeaderTargetPos = moho::math::Vector3f::Zero();
    } else {
      Unit* const formationLeader = unit->mInfoCache.mFormationLeadRef.GetObjectPtr();
      const bool leaderChanged = formationLeader != mLeaderLink.GetObjectPtr();
      mLeaderLink.Set(formationLeader);

      Unit* const leader = mLeaderLink.GetObjectPtr();
      if (leader != nullptr && leader != unit) {
        // A leader whose navigator is still thinking holds the whole formation
        // in place.
        if (leader->AiNavigator != nullptr && leader->AiNavigator->GetStatus() == AINAVSTATUS_Thinking) {
          mTargetPos = mCurrentPos;
          mLeaderBusy = 1;
          return;
        }
        mLeaderBusy = 0;

        const moho::math::Vector3f slotPos = unit->mInfoCache.mFormationHeadingHint;
        const SOCellPos slotCell = unit->GetFootprint().ToCellPos(slotPos);

        // Off this navigator's 13-tick slot, a slot target that is already set
        // is left alone.
        if (
          mTickBucket13 != static_cast<std::int32_t>(currentTick % 13u) &&
          mLeaderTargetPos != moho::math::Vector3f::Zero()
        ) {
          return;
        }

        if (PackCell(mTargetPos) == PackCell(slotCell)) {
          mLeaderTargetPos = slotPos;
          return;
        }

        const SOCellPos candidate = SlotProbeCell(mCurrentPos, slotCell);
        CArmyImpl* const army = unit->ArmyRef;
        if (
          CanOccupyTargetCell(*this, mCurrentPos, candidate) && CanReachCellFromCurrent(*this, candidate) &&
          unit->SimulationRef->mMapData->IsWithin(slotPos, 1.0f, army->UseWholeMap())
        ) {
          mRepathDistanceThreshold = CellDistance(mCurrentPos, slotCell) * 0.5f;
          mTargetPos = slotCell;
          mHasLeaderTargetPos = 1;
          mLeaderTargetPos = slotPos;
          SetState(AIPATHNAVSTATE_FollowingLeader);
          if (CountPathCellsIfAllocated(mPath) > 1) {
            ResetPathContent(mPath);
            AppendPathCellFast(mPath, GoalAnchorCell(mGoal));
          }
          return;
        }

        // The slot is out of reach; fall back to the real path.
        mLastFormationSyncTick = static_cast<std::int32_t>(currentTick);
        if (mHasLeaderTargetPos != 0u || CountPathCellsIfAllocated(mPath) == 1) {
          mLeaderTargetPos = moho::math::Vector3f::Zero();
          mHasLeaderTargetPos = 0;
          ResetPathContent(mPath);
          RequestPath(0);
          return;
        }
      } else if (leaderChanged && leader == unit) {
        // This unit has just become the formation leader, so it plans its own
        // path from scratch.
        if (CountPathCellsIfAllocated(mPath) != 0) {
          ResetPathContent(mPath);
          mPathRetryDelayFrames = 0;
        }
        mLeaderTargetPos = moho::math::Vector3f::Zero();
        mHasLeaderTargetPos = 0;
        mLeaderBusy = 0;
        RequestPath(0);
        return;
      } else {
        // No leader (or still leading): leave the formation.
        mLeaderTargetPos = moho::math::Vector3f::Zero();
        mHasLeaderTargetPos = 0;
        DetachWeakUnit(mLeaderLink);
        mIsInFormation = 0;
      }
    }
  }

  if (!unit || mLeaderBusy != 0u) {
    return;
  }

  // The exempt state is UNITSTATE_Immobile (1), not UNITSTATE_Moving (2).
  //
  // Testing `UNITSTATE_Moving` inverted the meaning of the whole gate. A unit
  // wedged against a building or a slope it cannot climb still *has* a move
  // order, so it sits in UNITSTATE_Moving with zero velocity - which reset the
  // counter on every tick. The unit pressed into the obstacle and stayed there
  // with its order still queued.
  if (!HasMoved(*unit) && !unit->IsUnitState(UNITSTATE_Immobile)) {
    ++mNoProgressTickCount;
  } else {
    mNoProgressTickCount = 0;
  }

  // `comiss threshold, distance / jae` -- re-plan once the unit is within the
  // threshold (half the distance at the last advance; +inf straight after a new
  // path), using the distance measured before the probe. NaN fails the test, as
  // `jae` does on an unordered compare.
  if (mRepathDistanceThreshold >= currentTargetDistance || forceRepath || mNoProgressTickCount > 30) {
    mLastRepathTick = static_cast<std::int32_t>(currentTick);
    const SOCellPos previousTarget = mTargetPos;

    if (TryAdvanceTargetPoint()) {
      mHasLeaderTargetPos = 0;
      mRepathDistanceThreshold = CellDistance(mCurrentPos, mTargetPos) * 0.5f;
      mLeaderTargetPos = moho::math::Vector3f::Zero();
      mRepathRequested = 0;
      return;
    }

    // Go idle in place; the path itself is kept.
    if (mNoProgressTickCount > 30) {
      SetState(AIPATHNAVSTATE_Idle);
      mTargetPos = mCurrentPos;
      mPathRetryDelayFrames = 0;
      return;
    }

    if (mRepathRequested != 0u) {
      mRepathRequested = 0;
      RequestContinuationPath(3);
      return;
    }

    // Standing on the last cell of the path and still being asked to repath
    // means the destination itself is occupied, so back off for a while instead
    // of burning a request per tick. A unit waiting for a transport is exempt -
    // it is expected to be sitting still on its goal.
    if (PackCell(previousTarget) == PackCell(mPath.finish[-1]) && !unit->IsUnitState(UNITSTATE_WaitingForTransport)) {
      const moho::math::Vector3f goalWorldPos{
        static_cast<float>(static_cast<std::uint16_t>(previousTarget.x)),
        0.0f,
        static_cast<float>(static_cast<std::uint16_t>(previousTarget.z)),
      };
      if (UnitIsBlockedAt(goalWorldPos, unit, 1)) {
        mPathRetryDelayFrames = 10;
        PATH_AheadWatch(*this, mPathRetryDelayFrames);
        return;
      }
    }

    RequestContinuationPath(2);
  }
}

/**
 * Added in our engine implementation (sim_PathAheadExpected).
 */
bool CAiPathNavigator::WouldAsk(
  CAiPathNavigator& copy,
  CAiPathFinder& finder,
  const std::int32_t stepsLeft
) const
{
  const Unit* const unit = GetOwningUnit(*this);
  if (unit == nullptr || unit->IsDead() || mPathFinder->mIsQueuedOnPathQueue != 0u) {
    return false;
  }
  if ((mPathRequestCountdown > 0 ? mPathRequestCountdown : mPathRetryDelayFrames) != stepsLeft) {
    return false;
  }
  copy.mPathFinder = mPathFinder;
  copy.mAskInto = &finder;
  copy.mState = mState;
  copy.mPath.AssignCopy(mPath);
  copy.mTargetPos = mTargetPos;
  copy.mSim = mSim;
  copy.mLeaderBusy = mLeaderBusy;
  copy.mHasForwardProbe = mHasForwardProbe;
  copy.mUseExtendedPathProbe = mUseExtendedPathProbe;
  copy.mTargetWithinOneCell = mTargetWithinOneCell;
  copy.mGoal = mGoal;
  copy.SetCurrentPosition(unit->GetPosition());
  if (mPathRequestCountdown > 0) {
    copy.RequestPath(mPathRequestMode);
  } else {
    copy.RequestContinuationPath(2);
  }
  const bool asked = copy.mPathFinder == &finder;
  copy.mPathFinder = nullptr;
  return asked;
}

#if SCFA_ARCH_64BIT
/**
 * Added in our engine implementation (sim_NavigatorsAhead): `UpdateCurrentPosition` as far as it asks for cells. Where
 * the turn goes depends on more than that: an answer it does not ask for is lost, one that is missing is worked out.
 */
void CAiPathNavigator::ForeseeTurn(
  CAiPathNavigator& copy,
  const std::uint32_t tick
) const
{
  const Unit* const unit = GetOwningUnit(*this);
  if (
    unit == nullptr || mSim == nullptr || mSim->mOGrid == nullptr || mPathRequestCountdown > 0 ||
    mPathRetryDelayFrames > 0 || mPath.CountInt() <= 0 ||
    (mState != AIPATHNAVSTATE_HasPath && mState != AIPATHNAVSTATE_FollowingLeader)
  ) {
    return;
  }
  const SFootprint* const footprint = GetActiveFootprint(*this);
  if (footprint == nullptr) {
    return;
  }
  copy.mCurrentPos = ToCellPos(unit->GetPosition(), *footprint);
  const float distance = CellDistance(copy.mCurrentPos, mTargetPos);
  const bool probes = PackCell(copy.mCurrentPos) != PackCell(mTargetPos) && mLeaderBusy == 0u &&
    mTargetWithinOneCell == 0u && mRepathRequested == 0u && IsProbeTick(*this, tick);
  const bool followsLeader =
    mIsInFormation != 0u && mRepathRequested == 0u && tick > static_cast<std::uint32_t>(mLastFormationSyncTick) + 100u;
  const bool passesNode = mPath.CountInt() > 1 &&
    !(CellDistance(copy.mCurrentPos, mPath.start[0]) < CellDistance(copy.mCurrentPos, mPath.start[1]));
  copy.mNoProgressTickCount = !HasMoved(*unit) && !unit->IsUnitState(UNITSTATE_Immobile) ? mNoProgressTickCount + 1 : 0;
  bool advances = mRepathRequested != 0u || mRepathDistanceThreshold >= distance || copy.mNoProgressTickCount > 30;
  if (!probes && !followsLeader && !passesNode && !advances) {
    return;
  }

  copy.mPathFinder = mPathFinder;
  copy.mState = mState;
  copy.mTargetPos = mTargetPos;
  copy.mPath.AssignCopy(mPath);
  copy.mLastPathNodeIndex = mLastPathNodeIndex;
  copy.mHasForwardProbe = mHasForwardProbe;
  copy.mRepathRequested = mRepathRequested;
  copy.mUseExtendedPathProbe = mUseExtendedPathProbe;
  copy.mTargetWithinOneCell = mTargetWithinOneCell;
  while (copy.mPath.CountInt() > 1) {
    const SOCellPos first = copy.mPath.start[0];
    const SOCellPos second = copy.mPath.start[1];
    if (
      CellDistance(copy.mCurrentPos, first) < CellDistance(copy.mCurrentPos, second) ||
      !CanReachCellFromCurrent(copy, second)
    ) {
      break;
    }
    (void)ConsumePathPrefix(copy, 1);
  }
  if (PackCell(copy.mCurrentPos) == PackCell(copy.mPath.finish[-1])) {
    return;
  }

  bool targetIsReachable = true;
  if (
    probes &&
    std::to_underlying(
      OCCUPY_FootprintFits(*mSim->mOGrid, copy.mCurrentPos, unit->GetFootprint(), static_cast<EOccupancyCaps>(0xFFu))
    ) != 0u
  ) {
    const SOCellPos candidate = ShortcutProbeCell(*unit, copy.mCurrentPos, mTargetPos, distance);
    targetIsReachable = CanOccupyTargetCell(copy, copy.mCurrentPos, candidate) &&
      CanPathCellTransition(copy, copy.mCurrentPos, candidate);
    const RUnitBlueprintPhysics& physics = unit->GetBlueprint()->Physics;
    advances = advances || !targetIsReachable ||
      (physics.TurnRadius > physics.TurnRate && tick > static_cast<std::uint32_t>(mLastRepathTick) + 10u);
  }
  if (followsLeader && targetIsReachable) {
    const Unit* const leader = unit->mInfoCache.mFormationLeadRef.GetObjectPtr();
    if (leader != nullptr && leader != unit) {
      const SOCellPos slotCell = unit->GetFootprint().ToCellPos(unit->mInfoCache.mFormationHeadingHint);
      const bool keepsTarget =
        mTickBucket13 != static_cast<std::int32_t>(tick % 13u) && mLeaderTargetPos != moho::math::Vector3f::Zero();
      if (!keepsTarget && PackCell(mTargetPos) != PackCell(slotCell)) {
        const SOCellPos candidate = SlotProbeCell(copy.mCurrentPos, slotCell);
        (void)(CanOccupyTargetCell(copy, copy.mCurrentPos, candidate) && CanReachCellFromCurrent(copy, candidate));
      }
      return;
    }
  }
  if (advances) {
    (void)copy.TryAdvanceTargetPoint();
  }
}
#endif

bool CAiPathNavigator::IsCellInGoal(
  const SOCellPos& cellPos
) const
{
  const int x = static_cast<int>(cellPos.x);
  if (x < mGoal.minX || x >= mGoal.maxX) {
    return false;
  }

  const int z = static_cast<int>(cellPos.z);
  return z >= mGoal.minZ && z < mGoal.maxZ;
}

moho::math::Vector3f CAiPathNavigator::GetTargetPos() const
{
  Unit* const unit = GetOwningUnit(*this);

  // Both arms trace and fold their result into the desync checksum.
  if (mHasLeaderTargetPos != 0u && HasVectorValue(mLeaderTargetPos)) {
    if (mSim != nullptr && unit != nullptr) {
      mSim->Logf(
        "CAiPathNavigator::GetTargetPos() for 0x%08x: following leader: <%.5f,%.5f,%.5f>\n",
        static_cast<std::uint32_t>(unit->GetEntityId()),
        static_cast<double>(mLeaderTargetPos.x),
        static_cast<double>(mLeaderTargetPos.y),
        static_cast<double>(mLeaderTargetPos.z)
      );
      mSim->mContext.UpdateFloats(mLeaderTargetPos);
    }
    return mLeaderTargetPos;
  }

  if (mSim != nullptr && unit != nullptr) {
    mSim->Logf(
      "CAiPathNavigator::GetTargetPos() for 0x%08x:\n  mTargetPos=<%d,%d>\n",
      static_cast<std::uint32_t>(unit->GetEntityId()),
      static_cast<int>(static_cast<std::uint16_t>(mTargetPos.x)),
      static_cast<int>(static_cast<std::uint16_t>(mTargetPos.z))
    );
    mSim->mContext.UpdateAsIs(mTargetPos);
  }

  // The cell centre is placed on the map surface via COORDS_ToWorldPos(map,
  // cell, footprint) with the unit's own footprint (Entity::GetFootprint) --
  // not lifted to the unit's height.
  if (!unit || mSim == nullptr) {
    return moho::math::Vector3f::Zero();
  }
  return COORDS_ToWorldPos(mSim->mMapData, mTargetPos, unit->GetFootprint());
}

bool CAiPathNavigator::CanPathTo(
  const SAiNavigatorGoal& goal,
  moho::math::Vector3f* const outTargetPos
) const
{
  // A synchronous search from the current cell. The finder probes the goal
  // boundary for the duration of the call, the reached cell is placed on the
  // map surface, and the probe flag is dropped.
  CAiPathFinder* const pathFinder = mPathFinder;
  PATH_AheadFinderWrite(*pathFinder); // Added in our engine implementation (sim_ParallelPath)
  pathFinder->mUseGoalBoundaryProbe = 1;
  (void)WritePackedPathCellWordPair(
    &pathFinder->mAnchorCell, static_cast<std::uint16_t>(mCurrentPos.x), static_cast<std::uint16_t>(mCurrentPos.z)
  );
  pathFinder->SetGoal(goal);
  const bool reachable = pathFinder->RunDirectProbe();

  HPathCell resultCell{};
  pathFinder->GetResultCell(&resultCell);
  const SOCellPos cell{static_cast<std::int16_t>(resultCell.x), static_cast<std::int16_t>(resultCell.z)};
  *outTargetPos =
    COORDS_ToWorldPos(pathFinder->mUnit->SimulationRef->mMapData, cell, pathFinder->mUnit->GetFootprint());

  PATH_AheadFinderWrite(*pathFinder); // Added in our engine implementation (sim_ParallelPath)
  pathFinder->mUseGoalBoundaryProbe = 0;
  return reachable;
}

void CAiPathNavigator::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int version
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};

  if (version >= 1) {
    archive->Read(scfa::RTypeOf<EAiPathNavigatorState>(), &mState, owner);
  }

  CAiPathFinder* loadedPathFinder = nullptr;
  archive->ReadPointerOwned(&loadedPathFinder, &owner);
  CAiPathFinder* const oldPathFinder = mPathFinder;
  mPathFinder = loadedPathFinder;
  if (oldPathFinder) {
    SCFA_NONVIRTUAL_DESTROY(delete oldPathFinder);
  }

  archive->Read(scfa::RTypeOf<SNavPath>(), &mPath, owner);
  archive->Read(scfa::RTypeOf<HPathCell>(), &mCurrentPos, owner);
  archive->Read(scfa::RTypeOf<HPathCell>(), &mTargetPos, owner);

  HPathCell blockedCell{};
  archive->Read(scfa::RTypeOf<HPathCell>(), &blockedCell, owner);
  // Raw cell-word pun: the 4-byte HPathCell image is stored in the u32 lane.
  std::memcpy(&mLastBlockedCell, &blockedCell, sizeof(mLastBlockedCell));

  archive->Read(scfa::RTypeOf<SAiNavigatorGoal>(), &mGoal, owner);
  archive->Read(scfa::RTypeOf<ELayer>(), &mLastPathLayerToken, owner);
  mSim = scfa::ReadPointerAs<Sim>(archive, owner, CachedSimType());

  archive->ReadInt(&mLastPathNodeIndex);
  archive->ReadInt(&mPathSearchFailCount);
  archive->ReadInt(&mPathRetryDelayFrames);
  archive->ReadInt(&mNoForwardDistanceFailCount);
  archive->ReadFloat(&mRepathDistanceThreshold);

  unsigned int lastRepathTickRaw = 0;
  archive->ReadUInt(&lastRepathTickRaw);
  mLastRepathTick = static_cast<std::int32_t>(lastRepathTickRaw);

  archive->ReadInt(&mNoProgressTickCount);

  unsigned int lastFormationSyncTickRaw = 0;
  archive->ReadUInt(&lastFormationSyncTickRaw);
  mLastFormationSyncTick = static_cast<std::int32_t>(lastFormationSyncTickRaw);

  archive->Read(scfa::RTypeOf<WeakPtr<Unit>>(), &mLeaderLink, owner);
  archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mLeaderTargetPos, owner);

  bool boolValue = false;
  archive->ReadBool(&boolValue);
  mIsInFormation = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mLeaderBusy = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mHasLeaderTargetPos = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mHasForwardProbe = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mRepathRequested = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mUseExtendedPathProbe = boolValue ? 1u : 0u;
  archive->ReadBool(&boolValue);
  mTargetWithinOneCell = boolValue ? 1u : 0u;
  ESearchType searchType{};
  archive->Read(scfa::RTypeOf<ESearchType>(), &searchType, owner);
  mPathRequestMode = std::to_underlying(searchType);
  archive->ReadInt(&mPathRequestCountdown);
  archive->ReadInt(&mTickBucket7);
  archive->ReadInt(&mTickBucket13);
}

void CAiPathNavigator::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int version
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};

  if (version >= 1) {
    archive->Write(scfa::RTypeOf<EAiPathNavigatorState>(), &mState, owner);
  }

  WritePointerWithType(archive, mPathFinder, CachedCAiPathFinderType(), scfa::TrackedPointerState::Owned, owner);
  archive->Write(scfa::RTypeOf<SNavPath>(), &mPath, owner);
  archive->Write(scfa::RTypeOf<HPathCell>(), &mCurrentPos, owner);
  archive->Write(scfa::RTypeOf<HPathCell>(), &mTargetPos, owner);

  HPathCell blockedCell{};
  // Raw cell-word pun: rebuild the 4-byte HPathCell image from the u32 lane.
  std::memcpy(&blockedCell, &mLastBlockedCell, sizeof(blockedCell));
  archive->Write(scfa::RTypeOf<HPathCell>(), &blockedCell, owner);

  archive->Write(scfa::RTypeOf<SAiNavigatorGoal>(), &mGoal, owner);
  archive->Write(scfa::RTypeOf<ELayer>(), &mLastPathLayerToken, owner);
  WritePointerWithType(archive, mSim, CachedSimType(), scfa::TrackedPointerState::Unowned, owner);

  archive->WriteInt(mLastPathNodeIndex);
  archive->WriteInt(mPathSearchFailCount);
  archive->WriteInt(mPathRetryDelayFrames);
  archive->WriteInt(mNoForwardDistanceFailCount);
  archive->WriteFloat(mRepathDistanceThreshold);
  archive->WriteUInt(static_cast<unsigned int>(mLastRepathTick));
  archive->WriteInt(mNoProgressTickCount);
  archive->WriteUInt(static_cast<unsigned int>(mLastFormationSyncTick));
  archive->Write(scfa::RTypeOf<WeakPtr<Unit>>(), &mLeaderLink, owner);
  archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mLeaderTargetPos, owner);
  archive->WriteBool(mIsInFormation != 0u);
  archive->WriteBool(mLeaderBusy != 0u);
  archive->WriteBool(mHasLeaderTargetPos != 0u);
  archive->WriteBool(mHasForwardProbe != 0u);
  archive->WriteBool(mRepathRequested != 0u);
  archive->WriteBool(mUseExtendedPathProbe != 0u);
  archive->WriteBool(mTargetWithinOneCell != 0u);
  const ESearchType searchType = static_cast<ESearchType>(mPathRequestMode);
  archive->Write(scfa::RTypeOf<ESearchType>(), &searchType, owner);
  archive->WriteInt(mPathRequestCountdown);
  archive->WriteInt(mTickBucket7);
  archive->WriteInt(mTickBucket13);
}

namespace moho
{
  struct CAiPathNavigatorSerializer : scfa::SerSaveLoadHelper<CAiPathNavigator>
  {};
} // namespace moho

namespace
{
  moho::CAiPathNavigatorSerializer gCAiPathNavigatorSerializer;
} // namespace

namespace
{
  constexpr const char* kSetNavigatorPersonalPosMaxDistanceName = "SetNavigatorPersonalPosMaxDistance";

} // namespace

/**
 * Extended in our engine implementation: stores `luaL_optnumber(L, 1, 50)` into
 * the global that `TryAdvanceTargetPoint` compares path-node distances against.
 */
int moho::cfunc_SetNavigatorPersonalPosMaxDistance(
  lua_State* const luaContext
)
{
  gNavigatorPersonalPosMaxDistance = static_cast<float>(luaL_optnumber(luaContext, 1, 50.0f));
  return 0;
}

/**
 * Publishes the FAF global `SetNavigatorPersonalPosMaxDistance(distance)` Lua binder definition (class `<global>`,
 * empty help text, no metatable factory, sim init set).
 */
moho::CScrLuaInitForm* moho::func_SetNavigatorPersonalPosMaxDistance_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetNavigatorPersonalPosMaxDistanceName,
    &moho::cfunc_SetNavigatorPersonalPosMaxDistance,
    nullptr,
    "<global>",
    ""
  );
  return &binder;
}

namespace
{
  /**
   * Runs the FAF binder registration above at static-init time, as FAF's
   * patch does; without it the global is absent
   * from every sim Lua state.
   */
  struct CAiPathNavigatorLuaFuncDefBootstrap
  {
    CAiPathNavigatorLuaFuncDefBootstrap()
    {
      (void)moho::func_SetNavigatorPersonalPosMaxDistance_LuaFuncDef();
    }
  };

  CAiPathNavigatorLuaFuncDefBootstrap gCAiPathNavigatorLuaFuncDefBootstrap;
} // namespace
