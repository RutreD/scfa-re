// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFerryTask.h"

#include <cmath>
#include <memory>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/entity/Entity.h"
#include "moho/path/SNavGoal.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitCommandWeakPtrReflection.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitLoadUnits.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/unit/tasks/CUnitUnloadUnits.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uint64_t kUnitStateMaskFerryTaskFlags = (1ull << 20) | (1ull << 32);
  constexpr std::uint64_t kUnitStateMaskFerryTaskAssigned = (1ull << 20);
  constexpr const char* kFactoryCategoryName = "FACTORY";
  constexpr const char* kFerryBeaconCategoryName = "FERRYBEACON";
  constexpr const char* kOnFerryPointSetScriptName = "OnFerryPointSet";

  void MarkOwnerFerryTaskAssigned(
    moho::Unit* const ownerUnit
  )
  {
    if (ownerUnit == nullptr) {
      return;
    }

    moho::SIM_SharedWrite(
      ownerUnit->mUnitVarDat.mUnitStates, ownerUnit->mUnitVarDat.mUnitStates | kUnitStateMaskFerryTaskAssigned
    );
  }

  void RunOwnerFerryPointSetScript(
    moho::Unit* const ownerUnit
  )
  {
    if (ownerUnit == nullptr) {
      return;
    }

    ownerUnit->RunScript(kOnFerryPointSetScriptName);
  }

  /**
   * IsInCategory("FACTORY"), a non-null AiBuilder, then IsMobile -- the flag is set only when
   * it returns false.
   */
  [[nodiscard]] bool IsStationaryFactoryWithBuilder(
    const moho::Unit* const unit
  )
  {
    return unit != nullptr && unit->IsInCategory(kFactoryCategoryName) && unit->AiBuilder != nullptr &&
      !unit->IsMobile();
  }

  void ResolveGuardedFactoryOwner(
    moho::WeakPtr<moho::Unit>& ferryUnitRef
  )
  {
    // Added in our engine implementation: units that assist each other in a circle have no factory at the end, so the
    // walk ends without one there instead of never.
    moho::EntitySetTemplate<moho::Unit> visited{};
    while (true) {
      moho::Unit* const ferryUnit = ferryUnitRef.GetObjectPtr();
      if (ferryUnit == nullptr) {
        break;
      }
      if (visited.Contains(ferryUnit)) {
        ferryUnitRef.Set(nullptr);
        break;
      }
      (void)visited.Add(ferryUnit);

      if (ferryUnit->IsInCategory(kFactoryCategoryName)) {
        return;
      }

      // The walk reads `GuardedUnitRef`, not the transported-by
      // slot.
      ferryUnitRef.Set(ferryUnit->GuardedUnitRef.GetObjectPtr());
    }
  }

  /**
   * Owns the teardown of one local route-command vector.
   */
  struct ScopedRouteCommandVector
  {
    fa::vector<moho::WeakPtr<moho::CUnitCommand>> commands{};

    ScopedRouteCommandVector() = default;
    ScopedRouteCommandVector(const ScopedRouteCommandVector&) = delete;
    ScopedRouteCommandVector& operator=(const ScopedRouteCommandVector&) = delete;
  };

  /**
   * Fills `outUnits` with the owner army's units matching a named entity category. Sole owner of this file's one
   * interface wart: the legacy `IArmy::GetUnits(void*, void*)` slot is untyped and non-const.
   */
  void CollectArmyUnitsInCategory(
    moho::Unit& ownerUnit,
    const char* const categoryName,
    moho::EntitySetTemplate<moho::Unit>& outUnits
  )
  {
    const moho::EntityCategorySet* const category = ownerUnit.SimulationRef->mRules->GetEntityCategory(categoryName);
    (void)ownerUnit.ArmyRef->GetUnits(&outUnits, const_cast<moho::EntityCategorySet*>(category));
  }
} // namespace

namespace moho
{
  scfa::RType* CUnitFerryTask::sType = nullptr;

  /**
   * Builds an empty task for the serializer to fill (what `CUnitFerryTaskTypeInfo::NewRef`,
   * constructs).
   */
  CUnitFerryTask::CUnitFerryTask()
    : CCommandTask()
  {
    mDispatch = nullptr;
    mCommandIndex = 0;
    mFollowsExistingRoute = false;

    mRouteUnit.ClearLinkState();
    mFerryUnit.ClearLinkState();

    mPos.x = 0.0f;
    mPos.y = 0.0f;
    mPos.z = 0.0f;

    mBeacon.ClearLinkState();
  }

  /**
   * Initializes one ferry task from dispatch-position context, snapshots transport loaded-state into task-state, and
   * binds head-command beacon ownership when present.
   */
  CUnitFerryTask::CUnitFerryTask(
    IAiCommandDispatchImpl* const dispatch,
    const moho::math::Vector3f& ferryPosition
  )
    : CCommandTask(static_cast<CCommandTask*>(dispatch))
    , mDispatch(dispatch)
    , mCommandIndex(0)
    , mFollowsExistingRoute(false)
    , mPos(ferryPosition)
    , mRouteUnit()
    , mFerryUnit()
    , mBeacon()
  {
    MarkOwnerFerryTaskAssigned(mUnit);

    bool hasLoadedUnits = false;
    if (mUnit != nullptr && mUnit->AiTransport != nullptr) {
      const EntitySetTemplate<Unit> loadedUnits = mUnit->AiTransport->TransportGetLoadedUnits(false);
      hasLoadedUnits = !loadedUnits.Empty();
    }
    mTaskState = hasLoadedUnits ? TASKSTATE_Waiting : TASKSTATE_Complete;

    if (mUnit == nullptr || mUnit->CommandQueue == nullptr || mUnit->CommandQueue->mCommandVec.empty()) {
      return;
    }

    CUnitCommand* const headCommand = mUnit->CommandQueue->mCommandVec.front().GetObjectPtr();
    if (headCommand == nullptr) {
      return;
    }

    if (Unit* const existingBeacon = headCommand->mUnit.GetObjectPtr(); existingBeacon != nullptr) {
      // The command already carries a beacon (a second ferry task on the same
      // order), so adopt it rather than spawning a duplicate.
      mBeacon.Set(existingBeacon);
      return;
    }

    const RUnitBlueprint* const ownerBlueprint = mUnit->GetBlueprint();
    if (ownerBlueprint == nullptr || ownerBlueprint->AI.BeaconName.empty()) {
      return;
    }

    RResId beaconResId{};
    (void)scfa::STR_CopyFilename(&beaconResId.name, &ownerBlueprint->AI.BeaconName);

    RUnitBlueprint* const beaconBlueprint = mUnit->SimulationRef->mRules->GetUnitBlueprint(beaconResId);
    if (beaconBlueprint == nullptr) {
      return;
    }

    const moho::math::Vector3f beaconPos = headCommand->mTarget.GetTargetPosGun(false);
    // Added in our engine implementation: a script of the new beacon can end the order, which deletes this task while
    // it is made.
    Unit* const ownerUnit = mUnit;
    const CTaskDestroyWatch watch(*this);
    Unit* const beacon = CUnitCommand::CreateFerryBeacon(
      beaconBlueprint, *headCommand, ownerUnit->ArmyRef, beaconPos.x, beaconPos.y, beaconPos.z
    );
    if (IsTaskDestroyed(watch.Flag())) {
      return;
    }
    mBeacon.Set(beacon);
    RunOwnerFerryPointSetScript(ownerUnit);
  }

  /**
   * Initializes one ferry-task lane from parent command-task context and one target unit, resolves ferry/beacon
   * ownership, then publishes the ferry script hook and completes immediately.
   */
  CUnitFerryTask::CUnitFerryTask(
    CCommandTask* const parentTask,
    Unit* const targetUnit
  )
    : CCommandTask(parentTask)
    , mDispatch(static_cast<IAiCommandDispatchImpl*>(parentTask))
    , mCommandIndex(0)
    , mFollowsExistingRoute(false)
    , mPos(targetUnit != nullptr ? targetUnit->GetPosition() : moho::math::Vector3f{})
    , mRouteUnit()
    , mFerryUnit()
    , mBeacon()
  {
    mRouteUnit.Set(targetUnit);
    MarkOwnerFerryTaskAssigned(mUnit);

    if (IsStationaryFactoryWithBuilder(targetUnit)) {
      mFerryUnit.Set(targetUnit);
    } else if (targetUnit != nullptr && targetUnit->IsUnitState(UNITSTATE_Ferrying)) {
      mFollowsExistingRoute = true;
      mFerryUnit.Set(targetUnit);
      ResolveGuardedFactoryOwner(mFerryUnit);
    } else if (targetUnit != nullptr && targetUnit->IsInCategory(kFerryBeaconCategoryName)) {
      mFollowsExistingRoute = true;
      mBeacon.Set(targetUnit);
      mPos = targetUnit->GetPosition();
    }

    // Added in our engine implementation: the script can end the order, which deletes this task while it is made.
    const CTaskDestroyWatch watch(*this);
    RunOwnerFerryPointSetScript(mUnit);
    if (!IsTaskDestroyed(watch.Flag())) {
      mTaskState = TASKSTATE_Complete;
    }
  }

  /**
   * Aborts active unit navigation, clears ferry task owner-state bits, and
   * unlinks all ferry-task weak-unit ownership lanes.
   */
  CUnitFerryTask::~CUnitFerryTask()
  {
    Unit* const ownerUnit = mUnit;
    if (ownerUnit != nullptr) {
      if (IAiNavigator* const navigator = ownerUnit->AiNavigator; navigator != nullptr) {
        navigator->AbortMove();
      }

      SIM_SharedWrite(
        ownerUnit->mUnitVarDat.mUnitStates, ownerUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskFerryTaskFlags
      );
    }

    mBeacon.UnlinkFromOwnerChain();
    mFerryUnit.UnlinkFromOwnerChain();
    mRouteUnit.UnlinkFromOwnerChain();
  }

  /**
   * Allocates one ferry-task object and forwards dispatch-position context
   * into in-place construction.
   */
  void CUnitFerryTask::CreateFromDispatch(
    IAiCommandDispatchImpl* const dispatch,
    const moho::math::Vector3f& ferryPosition
  )
  {
    auto* const raw = static_cast<CUnitFerryTask*>(::operator new(sizeof(CUnitFerryTask)));
    auto guard = std::unique_ptr<CUnitFerryTask, void (*)(CUnitFerryTask*)>(raw, [](CUnitFerryTask* p) {
      ::operator delete(p);
    });
    std::construct_at(guard.release(), dispatch, ferryPosition);
  }

  /**
   * Allocates one ferry-task object and forwards constructor arguments into
   * in-place construction.
   */
  void CUnitFerryTask::Create(
    CCommandTask* parentTask,
    Unit* targetUnit
  )
  {
    auto* raw = static_cast<CUnitFerryTask*>(::operator new(sizeof(CUnitFerryTask)));
    auto guard = std::unique_ptr<CUnitFerryTask, void (*)(CUnitFerryTask*)>(raw, [](CUnitFerryTask* p) {
      ::operator delete(p);
    });
    std::construct_at(guard.release(), parentTask, targetUnit);
  }

  /**
   * Scans the owner army's LAND units and adds every candidate this ferry can pick up right now.
   */
  void CUnitFerryTask::FilterTransportableUnits(
    EntitySetTemplate<Unit>& outUnits
  )
  {
    Unit* const ownerUnit = mUnit;

    EntitySetTemplate<Unit> landUnits{};
    CollectArmyUnitsInCategory(*ownerUnit, "LAND", landUnits);

    for (Entity* const entry : landUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(entry);
      if (candidate == nullptr) {
        continue;
      }

      if (candidate->IsDead() || candidate->DestroyQueued() || candidate->IsBeingBuilt()) {
        continue;
      }

      if (!candidate->IsUnitState(UNITSTATE_WaitForFerry)) {
        continue;
      }

      // Candidates that already have an assigned transport are spoken for.
      if (candidate->GetFerryUnit() != nullptr) {
        continue;
      }

      if (candidate->IsUnitState(UNITSTATE_WaitingForTransport) || candidate->IsUnitState(UNITSTATE_Attached)) {
        continue;
      }

      // Commander riders are excluded unless this ferry is rated for them.
      bool candidateExcluded = false;
      if (!ownerUnit->IsInCategory("CANTRANSPORTCOMMANDER")) {
        candidateExcluded = candidate->IsInCategory("COMMAND");
      }
      if (candidateExcluded) {
        continue;
      }

      if (!ownerUnit->AiTransport->TransportCanCarryUnit(candidate)) {
        continue;
      }

      if (
        !ownerUnit->AiTransport->TransportHasSpaceFor(candidate->GetBlueprint()) ||
        candidate->GetFocusEntity() == nullptr
      ) {
        continue;
      }

      Unit* const focusUnit = candidate->GetFocusEntity()->IsUnit();
      if (focusUnit == nullptr) {
        continue;
      }

      if (focusUnit->IsInCategory("FERRYBEACON") && mBeacon.HasValue()) {
        // Beacon-bound route: the candidate must be waiting at our beacon.
        if (focusUnit != mBeacon.GetObjectPtr()) {
          continue;
        }
      } else {
        // Factory-rally route: only valid while no beacon is bound and the
        // candidate is focused on our ferry factory.
        if (!(focusUnit->IsInCategory("FACTORY") && !mBeacon.HasValue())) {
          continue;
        }

        if (mFerryUnit.GetObjectPtr() != focusUnit) {
          continue;
        }

        if (mFollowsExistingRoute) {
          if (Unit* const routeUnit = mRouteUnit.GetObjectPtr(); routeUnit != nullptr) {
            // While the route transport still has room for this candidate and
            // is not underway, leave the candidate for that transport.
            if (
              routeUnit->AiTransport->TransportHasSpaceFor(candidate->GetBlueprint()) &&
              !routeUnit->IsUnitState(UNITSTATE_Moving)
            ) {
              continue;
            }
          }
        }
      }

      (void)outUnits.Add(candidate);
    }
  }

  /**
   * Reports whether a transportable unit is about to head for this ferry.
   */
  bool CUnitFerryTask::HasNewUnit()
  {
    Unit* const ferryUnit = mFerryUnit.GetObjectPtr();
    CUnitCommandQueue* const ferryQueue = ferryUnit->CommandQueue;

    if (!ferryQueue->mCommandVec.empty()) {
      CUnitCommand* const headCommand = ferryQueue->mCommandVec.front().GetObjectPtr();
      if (headCommand != nullptr && headCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_BuildFactory) {
        // Binary does an RTTI-checked upcast (via RUnitBlueprint::sType2).
        // Factory build commands always carry unit blueprints (RUnitBlueprint
        // derives from REntityBlueprint), so the checked cast resolves to a
        // static upcast for all reachable inputs — same treatment as
        // IAiCommandDispatchImpl::DispatchQueuedCommand.
        const auto* const buildBlueprint = static_cast<const RUnitBlueprint*>(headCommand->mConstDat.blueprint);

        if (mUnit->AiTransport->TransportHasSpaceFor(buildBlueprint)) {
          return true;
        }
      }
    }

    EntitySetTemplate<Unit> landUnits{};
    CollectArmyUnitsInCategory(*mUnit, "LAND", landUnits);

    for (Entity* const entry : landUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(entry);
      if (candidate == nullptr) {
        continue;
      }

      if (
        candidate->IsDead() || candidate->DestroyQueued() || candidate->IsBeingBuilt() ||
        candidate->IsUnitState(UNITSTATE_Attached)
      ) {
        continue;
      }

      if (candidate->GetCreator() != mFerryUnit.GetObjectPtr()) {
        continue;
      }

      if (!mUnit->AiTransport->TransportHasSpaceFor(candidate->GetBlueprint())) {
        continue;
      }

      CUnitCommand* const nextCommand = candidate->CommandQueue->GetNextCommand();
      if (nextCommand != nullptr && nextCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits) {
        return true;
      }
    }

    return false;
  }

  /**
   * Spawns a `CUnitLoadUnits` child task when transportables are waiting; otherwise decides from loaded cargo whether
   * the route continues.
   */
  bool CUnitFerryTask::HasNextUnitToLoad()
  {
    EntitySetTemplate<Unit> transportables{};
    FilterTransportableUnits(transportables);

    if (!transportables.Empty()) {
      CUnitLoadUnits::Create(mDispatch, &transportables);
      return true;
    }

    if (mFerryUnit.HasValue() && HasNewUnit()) {
      return false;
    }

    const EntitySetTemplate<Unit> loadedUnits = mUnit->AiTransport->TransportGetLoadedUnits(false);
    if (loadedUnits.Empty()) {
      return false;
    }

    mCommandIndex = mFerryUnit.HasValue() ? 0 : 1;
    mTaskState = TASKSTATE_Waiting;
    return true;
  }

  /**
   * Materializes the command list describing this ferry's route.
   */
  void CUnitFerryTask::GetUnitCommands(
    fa::vector<WeakPtr<CUnitCommand>>& outCommands
  )
  {
    outCommands = mUnit->CommandQueue->mCommandVec;

    if (mFerryUnit.HasValue()) {
      Unit* const ferryUnit = mFerryUnit.GetObjectPtr();
      // `vector::operator=` -- an empty source erases the destination, it does
      // not keep the owner-queue copy.
      outCommands = ferryUnit->AiBuilder->BuilderGetFactoryCommandQueue();
      return;
    }

    if (!mFollowsExistingRoute) {
      return;
    }

    Unit* const routeUnit = mRouteUnit.GetObjectPtr();
    if (!mBeacon.HasValue() || routeUnit != mBeacon.GetObjectPtr()) {
      // Route defined by the clicked unit's own queue (the route unit was bound
      // at construction).
      outCommands = routeUnit->CommandQueue->mCommandVec;
      return;
    }

    // The route source IS the beacon: adopt the queue of whichever army
    // transport is currently ferrying to that beacon.
    EntitySetTemplate<Unit> transports{};
    CollectArmyUnitsInCategory(*mUnit, "TRANSPORTATION", transports);

    for (Entity* const entry : transports.mVec) {
      Unit* const candidate = static_cast<Unit*>(entry);
      if (candidate == nullptr) {
        continue;
      }

      if (candidate->IsDead() || candidate->DestroyQueued() || candidate->IsBeingBuilt()) {
        continue;
      }

      if (!candidate->IsUnitState(UNITSTATE_Ferrying)) {
        continue;
      }

      CUnitCommand* const currentCommand = candidate->CommandQueue->GetCurrentCommand();
      if (currentCommand == nullptr) {
        continue;
      }

      if (currentCommand->GetFerryBeacon() != mBeacon.GetObjectPtr()) {
        continue;
      }

      outCommands = candidate->CommandQueue->mCommandVec;
      break;
    }
  }

  /**
   * Waiting-phase worker: advances the ferry along its route.
   */
  void CUnitFerryTask::MoveToNextRoutePoint()
  {
    ScopedRouteCommandVector routeCommands{};
    GetUnitCommands(routeCommands.commands);

    const auto commandCount = static_cast<std::int32_t>(routeCommands.commands.size());
    const std::int32_t index = mCommandIndex;

    if (index < commandCount - 1) {
      CUnitCommand* const pickupCommand = routeCommands.commands[static_cast<std::size_t>(index)].GetObjectPtr();
      CUnitCommand* const dropoffCommand = routeCommands.commands[static_cast<std::size_t>(index) + 1u].GetObjectPtr();

      if (pickupCommand != nullptr && dropoffCommand != nullptr) {
        // With a ferry unit bound the dropoff leg is a plain move; a
        // beacon-only route encodes it as a ferry command.
        if (
          (mFerryUnit.HasValue() && dropoffCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Move) ||
          (!mFerryUnit.HasValue() && dropoffCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Ferry)
        ) {
          const moho::math::Vector3f pickupPos = pickupCommand->mTarget.GetTargetPosGun(false);
          const SNavGoal goal(mUnit->GetFootprint().ToCellPos(pickupPos));
          if (NewMoveTask(goal, mDispatch, 0, pickupCommand, 0)) {
            ++mCommandIndex;
          }
          return;
        }
      } else {
        mCommandIndex = 0;
      }
    }

    mTaskState = TASKSTATE_Starting;
  }

  /**
   * Starting-phase worker: unloads cargo at the current route point.
   */
  void CUnitFerryTask::IssueUnloadAtRoutePoint()
  {
    ScopedRouteCommandVector routeCommands{};
    GetUnitCommands(routeCommands.commands);

    const auto commandCount = static_cast<std::int32_t>(routeCommands.commands.size());

    std::int32_t index = mCommandIndex;
    const std::int32_t lastIndex = commandCount - 1;
    if (index >= lastIndex) {
      index = lastIndex;
    }
    if (index <= 0) {
      index = 0;
    }
    mCommandIndex = index;

    CUnitCommand* const routeCommand = routeCommands.commands[static_cast<std::size_t>(index)].GetObjectPtr();
    if (routeCommand == nullptr) {
      mCommandIndex = 0;
    } else {
      const moho::math::Vector3f targetPos = routeCommand->mTarget.GetTargetPosGun(false);
      const SNavGoal unloadGoal(mUnit->GetFootprint().ToCellPos(targetPos));

      EntitySetTemplate<Unit> commandUnits{};
      (void)CUnitUnloadUnits::Create(mDispatch, &unloadGoal, &commandUnits, routeCommand);
    }

    mTaskState = TASKSTATE_Processing;
  }

  /**
   * Processing-phase worker: heads back to the previous route point.
   */
  void CUnitFerryTask::MoveToPreviousRoutePoint()
  {
    if (mCommandIndex > 0) {
      --mCommandIndex;

      ScopedRouteCommandVector routeCommands{};
      GetUnitCommands(routeCommands.commands);

      const auto commandCount = static_cast<std::int32_t>(routeCommands.commands.size());

      std::int32_t index = mCommandIndex;
      const std::int32_t lastIndex = commandCount - 1;
      if (index >= lastIndex) {
        index = lastIndex;
      }
      if (index <= 0) {
        index = 0;
      }
      mCommandIndex = index;

      CUnitCommand* const routeCommand = routeCommands.commands[static_cast<std::size_t>(index)].GetObjectPtr();
      if (routeCommand != nullptr) {
        const moho::math::Vector3f targetPos = routeCommand->mTarget.GetTargetPosGun(false);
        const SNavGoal goal(mUnit->GetFootprint().ToCellPos(targetPos));
        (void)NewMoveTask(goal, mDispatch, 0, routeCommand, 0);
        return;
      }

      mCommandIndex = 0;
    }

    mTaskState = TASKSTATE_Complete;
  }

  /**
   * Complete-phase worker: either the round trip is done (grounded close to the route anchor) or the ferry flies back
   * to `mPos` to restart the cycle.
   */
  void CUnitFerryTask::ResumeFerryRoute()
  {
    const moho::math::Vector3f& ownerPos = mUnit->GetPosition();
    const float deltaZ = ownerPos.z - mPos.z;
    const float deltaX = ownerPos.x - mPos.x;
    const float distance = std::sqrt((deltaZ * deltaZ) + (deltaX * deltaX));

    // `comiss` + `jbe`: an unordered compare also takes the branch, so a NaN
    // route anchor (a beacon at a NaN target) counts as arrived and the
    // grounded transport stays put; `<=` would send it flying.
    if (mUnit->mVarDat.mLayerMask == LAYER_Land && !(distance > mUnit->GetBlueprint()->Air.StartTurnDistance)) {
      mTaskState = TASKSTATE_Preparing;
      return;
    }

    SNavGoal goal(mUnit->GetFootprint().ToCellPos(mPos));

    EntitySetTemplate<Unit> transportables{};
    FilterTransportableUnits(transportables);

    // Binary stores the set-empty flag straight into the goal's layer lane
    // (1 == LAYER_Land when nothing is waiting, 0 == LAYER_None otherwise).
    goal.mLayer = transportables.Empty() ? LAYER_Land : LAYER_None;

    if (NewMoveTask(goal, mDispatch, 0, nullptr, 1)) {
      mTaskState = TASKSTATE_Preparing;
    }
  }

  /**
   * Per-tick ferry state machine (see header). Return values: -1 abort, 1 keep ticking, 10 idle delay from the
   * Preparing phase.
   */
  int CUnitFerryTask::Execute()
  {
    if (mFollowsExistingRoute && !mBeacon.HasValue()) {
      // Following another unit's route with no beacon bound: the route unit
      // must still be alive and actively ferrying.
      if (!mRouteUnit.HasValue()) {
        return -1;
      }
      Unit* const routeUnit = mRouteUnit.GetObjectPtr();
      if (routeUnit->IsDead()) {
        return -1;
      }
      if (!routeUnit->IsUnitState(UNITSTATE_Ferrying)) {
        return -1;
      }
    } else if (!mFerryUnit.HasValue()) {
      if (!mBeacon.HasValue()) {
        return -1;
      }
      if (mBeacon.GetObjectPtr()->IsDead()) {
        return -1;
      }
    } else {
      if (mFerryUnit.GetObjectPtr()->IsDead()) {
        return -1;
      }
    }

    if (mBeacon.HasValue()) {
      if (CUnitCommand* const currentCommand = mUnit->CommandQueue->GetCurrentCommand(); currentCommand != nullptr) {
        Unit* const beaconUnit = mBeacon.GetObjectPtr();
        CAiTarget& commandTarget = currentCommand->mTarget;

        const moho::math::Vector3f targetPos = commandTarget.GetTargetPosGun(false);
        const moho::math::Vector3f& beaconPos = beaconUnit->GetPosition();
        const float deltaZ = targetPos.z - beaconPos.z;
        const float deltaX = targetPos.x - beaconPos.x;

        if (std::sqrt((deltaZ * deltaZ) + (deltaX * deltaX)) > 1.0f) {
          // The beacon drifted off the command target: warp it back onto the
          // target position, snapped to the terrain surface.
          VTransform warpTransform(
            moho::math::Vector3f(0.0f, 0.0f, 0.0f), moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f)
          );

          const moho::math::Vector3f warpPos = commandTarget.GetTargetPosGun(false);
          warpTransform.pos_.x = warpPos.x;
          warpTransform.pos_.z = warpPos.z;

          const moho::math::Vector3f surfaceProbePos = commandTarget.GetTargetPosGun(false);
          warpTransform.pos_.y = mUnit->SimulationRef->mMapData->GetSurface(surfaceProbePos);

          // Added in our engine implementation: a script of the beacon can end the order and delete this task.
          const bool* const destroyed = mDestroyFlag;
          beaconUnit->Warp(warpTransform);
          if (IsTaskDestroyed(destroyed)) {
            return 1;
          }
        }

        mPos = beaconUnit->GetPosition();
      }
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
      );

      if (HasNextUnitToLoad()) {
        return 1;
      }

      if (mUnit->mVarDat.mLayerMask == LAYER_Air) {
        SNavGoal goal(mUnit->GetFootprint().ToCellPos(mPos));
        goal.mLayer = LAYER_Land;
        (void)NewMoveTask(goal, mDispatch, 0, nullptr, 1);
      }

      return 10;
    }

    case TASKSTATE_Waiting: {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_ForceSpeedThrough)
      );
      MoveToNextRoutePoint();
      return 1;
    }

    case TASKSTATE_Starting: {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
      );
      IssueUnloadAtRoutePoint();
      return 1;
    }

    case TASKSTATE_Processing: {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_ForceSpeedThrough)
      );
      MoveToPreviousRoutePoint();
      return 1;
    }

    case TASKSTATE_Complete: {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
      );
      ResumeFerryRoute();
      return 1;
    }

    default:
      return 1;
    }
  }

  /**
   * Loads this ferry task's own state on top of the base CCommandTask load: mDispatch, mCommandIndex,
   * mFollowsExistingRoute, mPos, then mRouteUnit/ mFerryUnit/mBeacon in that order.
   */
  void CUnitFerryTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef owner{};

    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), owner);

    CCommandTask* dispatchAsCommandTask = nullptr;
    archive->ReadPointer(&dispatchAsCommandTask, &owner);
    mDispatch = static_cast<IAiCommandDispatchImpl*>(dispatchAsCommandTask);

    archive->ReadInt(&mCommandIndex);
    archive->ReadBool(&mFollowsExistingRoute);

    archive->Read(scfa::RTypeOf<moho::math::Vector3<float>>(), &mPos, owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mRouteUnit, owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mFerryUnit, owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mBeacon, owner);
  }

  /**
   * Mirrors MemberDeserialize: writes the base CCommandTask state, mDispatch (as an unowned CCommandTask* tracked
   * pointer), mCommandIndex, mFollowsExistingRoute, mPos, then mRouteUnit/mFerryUnit/mBeacon.
   */
  void CUnitFerryTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef owner{};

    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), owner);

    scfa::RRef dispatchRef{};
    (void)scfa::RRef_CCommandTask(&dispatchRef, static_cast<CCommandTask*>(mDispatch));
    scfa::WriteRawPointer(archive, dispatchRef, scfa::TrackedPointerState::Unowned, owner);

    archive->WriteInt(mCommandIndex);
    archive->WriteBool(mFollowsExistingRoute);

    archive->Write(scfa::RTypeOf<moho::math::Vector3<float>>(), &mPos, owner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mRouteUnit, owner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mFerryUnit, owner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mBeacon, owner);
  }

  /**
   * `scfa::RType::load_func_t`-shaped trampoline: reads `archive`/`objectPtr` from the leading two stack args (the
   * trailing `version`/`ownerRef` args load_func_t reserves are unused here) and tail-calls.
   */
  void DeserializeCUnitFerryTaskSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int /*version*/,
    scfa::RRef* const /*ownerRef*/
  )
  {
    static_cast<CUnitFerryTask*>(objectPtr)->MemberDeserialize(archive);
  }

  /**
   * `scfa::RType::save_func_t`-shaped trampoline, the save-side mirror of
   * `DeserializeCUnitFerryTaskSerializerCallback`: calls `CUnitFerryTask::MemberSerialize`.
   */
  void SerializeCUnitFerryTaskSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int /*version*/,
    scfa::RRef* const /*ownerRef*/
  )
  {
    static_cast<const CUnitFerryTask*>(objectPtr)->MemberSerialize(archive);
  }
} // namespace moho

namespace
{
  /**
   * A `scfa::SerHelperBase` serializer: the inherited `TDatListItem` link
   * pair, then the load/save callbacks.
   */
  class CUnitFerryTaskSerializerHelper : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list), then binds the load/save callback fields.
     */
    CUnitFerryTaskSerializerHelper();

    /**
     * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
     * registers it with `atexit` from the global's dynamic initializer.
     */
    ~CUnitFerryTaskSerializerHelper() = default;

    /**
     * Resolves `CUnitFerryTask` RTTI and installs this helper's load/save
     * callbacks into the reflected type descriptor.
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mLoadCallback;
    scfa::RType::save_func_t mSaveCallback;
  };

  CUnitFerryTaskSerializerHelper gCUnitFerryTaskSerializer;

  CUnitFerryTaskSerializerHelper::CUnitFerryTaskSerializerHelper()
    : mLoadCallback(&moho::DeserializeCUnitFerryTaskSerializerCallback)
    , mSaveCallback(&moho::SerializeCUnitFerryTaskSerializerCallback)
  {}

  void CUnitFerryTaskSerializerHelper::Init()
  {
    scfa::RType* const type = scfa::RTypeOf<moho::CUnitFerryTask>();
    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mLoadCallback;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSaveCallback;
  }
} // namespace

namespace scfa
{

} // namespace scfa
