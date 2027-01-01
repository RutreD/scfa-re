// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitAssistMoveTask.h"

#include <utility>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SOCellPos.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitLoadUnits.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/unit/tasks/CUnitUnloadUnits.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uintptr_t kInvalidEntitySlot = 0x8u;
  constexpr std::uint64_t kUnitStateMaskAssistMoving =
    (1ull << static_cast<std::uint32_t>(moho::UNITSTATE_AssistMoving));

  [[nodiscard]] bool IsUsableUnitSlot(
    const moho::Unit* const unit
  ) noexcept
  {
    const std::uintptr_t raw = reinterpret_cast<std::uintptr_t>(unit);
    return raw != 0u && raw != kInvalidEntitySlot;
  }

  [[nodiscard]] bool IsZeroVector(
    const moho::math::Vector3f& value
  ) noexcept
  {
    return value.x == 0.0f && value.y == 0.0f && value.z == 0.0f;
  }

  [[nodiscard]] moho::CUnitCommand* ResolveCurrentCommand(
    moho::Unit* const unit
  ) noexcept
  {
    if (unit == nullptr || unit->CommandQueue == nullptr) {
      return nullptr;
    }
    return unit->CommandQueue->GetCurrentCommand();
  }

  void ReadBoolIntoByteLane(
    scfa::ReadArchive* const archive,
    std::uint8_t& lane
  ) noexcept
  {
    bool value = false;
    archive->ReadBool(&value);
    lane = value ? 1u : 0u;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitAssistMoveTask::sType = nullptr;

  /**
   * Builds one default assist-move task lane with zeroed dispatch/goal state.
   */
  CUnitAssistMoveTask::CUnitAssistMoveTask()
    : CCommandTask()
    , mDispatchTask(nullptr)
    , mMoveGoal{}
    , mMoveGoalWorldPosition{0.0f, 0.0f, 0.0f}
    , mHasPathFindingPickupCandidate(0)
  {}

  /**
   * Initializes one assist-move task from parent command-task context and
   * cached move-goal payload, then enables `UNITSTATE_AssistMoving`.
   */
  CUnitAssistMoveTask::CUnitAssistMoveTask(
    CCommandTask* const dispatchTask,
    const SNavGoal& moveGoal
  )
    : CCommandTask(dispatchTask)
    , mDispatchTask(dispatchTask)
    , mMoveGoal(moveGoal)
    , mMoveGoalWorldPosition{0.0f, 0.0f, 0.0f}
    , mHasPathFindingPickupCandidate(0)
  {
    if (mUnit == nullptr || mUnit->SimulationRef == nullptr) {
      mTaskState = TASKSTATE_Complete;
      return;
    }

    const SOCellPos moveGoalCell{
      static_cast<std::int16_t>(mMoveGoal.minX),
      static_cast<std::int16_t>(mMoveGoal.minZ),
    };
    const SFootprint& footprint = mUnit->GetFootprint();
    mMoveGoalWorldPosition = COORDS_ToWorldPos(
      mUnit->SimulationRef->mMapData,
      moveGoalCell,
      static_cast<ELayer>(std::to_underlying(footprint.mOccupancyCaps)),
      static_cast<int>(footprint.mSizeX),
      static_cast<int>(footprint.mSizeZ)
    );

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskAssistMoving);
    mTaskState = (mUnit->AiTransport != nullptr) ? TASKSTATE_Preparing : TASKSTATE_Complete;
  }

  /**
   * Clears assist-move unit state and loaded-unit command queues, then
   * unreserves transport unattached slots.
   */
  CUnitAssistMoveTask::~CUnitAssistMoveTask()
  {
    if (mUnit == nullptr) {
      return;
    }

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskAssistMoving);

    IAiTransport* const transport = mUnit->AiTransport;
    if (transport == nullptr) {
      return;
    }

    const EntitySetTemplate<Unit> loadedUnits = transport->TransportGetLoadedUnits(true);
    for (Unit* const loadedUnit : loadedUnits) {
      if (!IsUsableUnitSlot(loadedUnit) || loadedUnit->IsDead()) {
        continue;
      }

      if (loadedUnit->CommandQueue != nullptr) {
        loadedUnit->CommandQueue->ClearCommandQueue();
      }
    }

    transport->TransportUnreserveUnattachedSpots();
  }

  /**
   * Builds one candidate set of loadable allied mobile land units near
   * this assist task's context and writes filtered results into `outUnits`.
   */
  EntitySetTemplate<Unit>* CUnitAssistMoveTask::GetEntitiesAlreadyAtLoc(
    EntitySetTemplate<Unit>* const outUnits
  )
  {
    if (outUnits == nullptr) {
      return nullptr;
    }

    outUnits->ListResetLinks();
    outUnits->mVec.RebindInlineNoFree();

    mHasPathFindingPickupCandidate = 0;
    if (
      mUnit == nullptr || mSim == nullptr || mSim->mRules == nullptr || mUnit->SimulationRef == nullptr ||
      mUnit->SimulationRef->mRules == nullptr || mUnit->ArmyRef == nullptr || mUnit->AiTransport == nullptr
    ) {
      return outUnits;
    }

    const RUnitBlueprint* const unitBlueprint = mUnit->GetBlueprint();
    const float guardScanRadius = (unitBlueprint != nullptr) ? unitBlueprint->AI.GuardScanRadius : 0.0f;

    const EntityCategorySet* const landCategory = mSim->mRules->GetEntityCategory("LAND");
    const EntityCategorySet* const mobileCategory = mUnit->SimulationRef->mRules->GetEntityCategory("MOBILE");
    if (landCategory == nullptr || mobileCategory == nullptr) {
      return outUnits;
    }

    EntityCategorySet mobileLandCategory{};
    (void)EntityCategory::Mul(&mobileLandCategory, mobileCategory, landCategory);

    EntitySetTemplate<Unit> allMobileLandUnits{};
    (void)mUnit->ArmyRef->GetUnits(&allMobileLandUnits, &mobileLandCategory);

    moho::math::Vector3f maxDistancePosition{0.0f, 0.0f, 0.0f};
    float maxDistanceScore = 0.0f;

    CUnitCommand* const ownerCommand = ResolveCurrentCommand(mUnit);
    for (Entity* const unitEntry : allMobileLandUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(unitEntry);
      if (candidate == nullptr) {
        continue;
      }

      if (candidate->IsDead() || candidate->DestroyQueued() || candidate->IsBeingBuilt()) {
        continue;
      }

      IAiNavigator* const candidateNavigator = candidate->AiNavigator;
      if (candidateNavigator == nullptr) {
        continue;
      }

      if (ResolveCurrentCommand(candidate) != ownerCommand) {
        continue;
      }

      if (candidate->GetTransportedBy() != nullptr) {
        continue;
      }

      if (candidate->AssignedTransportRef.GetObjectPtr() != nullptr) {
        continue;
      }

      if (candidate->IsUnitState(UNITSTATE_TransportLoading)) {
        continue;
      }

      if (!mUnit->AiTransport->TransportCanCarryUnit(candidate)) {
        continue;
      }

      const RUnitBlueprint* const candidateBlueprint = candidate->GetBlueprint();
      if (!mUnit->AiTransport->TransportHasSpaceFor(candidateBlueprint)) {
        continue;
      }

      if (candidate->IsUnitState(UNITSTATE_PathFinding)) {
        mHasPathFindingPickupCandidate = 1;
        continue;
      }

      if (!candidate->NeedsPickup(this)) {
        continue;
      }

      // The "add" goes back into the set being walked (the one `GetUnits`
      // filled), so it never changes anything.
      (void)allMobileLandUnits.Add(candidate);

      const moho::math::Vector3f& candidatePosition = candidate->GetPosition();
      const moho::math::Vector3f candidateGoalPosition = candidateNavigator->GetGoalPos();

      const float goalDx = candidateGoalPosition.x - candidatePosition.x;
      const float goalDz = candidateGoalPosition.z - candidatePosition.z;
      const float goalDistance = static_cast<float>(std::sqrt((goalDx * goalDx) + (goalDz * goalDz)));

      const moho::math::Vector3f& ownerPosition = mUnit->GetPosition();
      const float ownerDx = ownerPosition.x - candidatePosition.x;
      const float ownerDz = ownerPosition.z - candidatePosition.z;
      const float ownerDistance = static_cast<float>(std::sqrt((ownerDx * ownerDx) + (ownerDz * ownerDz)));

      const float score = goalDistance - (ownerDistance * 0.33000001f);
      if (score > maxDistanceScore) {
        maxDistanceScore = score;
        maxDistancePosition = candidatePosition;
      }
    }

    if (!IsZeroVector(maxDistancePosition)) {
      for (Entity* const unitEntry : allMobileLandUnits.mVec) {
        Unit* const candidate = static_cast<Unit*>(unitEntry);

        const moho::math::Vector3f& candidatePosition = candidate->GetPosition();
        const float dx = maxDistancePosition.x - candidatePosition.x;
        const float dz = maxDistancePosition.z - candidatePosition.z;
        const float distance = static_cast<float>(std::sqrt((dx * dx) + (dz * dz)));
        if (guardScanRadius > distance) {
          (void)outUnits->Add(candidate);
        }
      }
    }

    return outUnits;
  }

  /**
   * Collects eligible pickup units near the assist goal and dispatches
   * load-task or unload-task progression state transitions.
   */
  void CUnitAssistMoveTask::Wait()
  {
    if (mUnit == nullptr || mUnit->AiTransport == nullptr) {
      mTaskState = TASKSTATE_Complete;
      return;
    }

    EntitySetTemplate<Unit> candidateUnits{};
    (void)GetEntitiesAlreadyAtLoc(&candidateUnits);

    if (!candidateUnits.Empty()) {
      mUnit->AiTransport->TransportUnreserveUnattachedSpots();
      CUnitLoadUnits::Create(mDispatchTask, &candidateUnits);
      return;
    }

    if (mHasPathFindingPickupCandidate != 0u) {
      mTaskState = TASKSTATE_Preparing;
      return;
    }

    const EntitySetTemplate<Unit> loadedUnits = mUnit->AiTransport->TransportGetLoadedUnits(false);
    mTaskState = loadedUnits.Empty() ? TASKSTATE_Processing : TASKSTATE_Starting;
  }

  /**
   * Chooses unload target cell from carried-unit command context and
   * dispatches one `CUnitUnloadUnits` child task.
   */
  void CUnitAssistMoveTask::Start()
  {
    if (mUnit == nullptr || mUnit->AiTransport == nullptr) {
      mTaskState = TASKSTATE_Complete;
      return;
    }

    CUnitCommand* const ownerCommand = ResolveCurrentCommand(mUnit);
    const EntitySetTemplate<Unit> loadedUnits = mUnit->AiTransport->TransportGetLoadedUnits(true);

    std::int16_t accumulatedX = 0;
    std::int16_t accumulatedZ = 0;
    std::int32_t matchedUnitCount = 0;

    for (Unit* const loadedUnit : loadedUnits) {
      if (!IsUsableUnitSlot(loadedUnit) || loadedUnit->IsDead()) {
        continue;
      }

      CUnitCommand* const loadedCommand = ResolveCurrentCommand(loadedUnit);
      if (loadedCommand == nullptr || loadedCommand != ownerCommand) {
        continue;
      }

      SOCellPos commandPosition{};
      (void)CUnitCommand::GetPosition(loadedCommand, loadedUnit, &commandPosition);
      accumulatedX = static_cast<std::int16_t>(accumulatedX + commandPosition.x);
      accumulatedZ = static_cast<std::int16_t>(accumulatedZ + commandPosition.z);
      ++matchedUnitCount;
    }

    SOCellPos unloadCell{};
    if (matchedUnitCount > 0) {
      unloadCell.x = static_cast<std::int16_t>(static_cast<std::int32_t>(accumulatedX) / matchedUnitCount);
      unloadCell.z = static_cast<std::int16_t>(static_cast<std::int32_t>(accumulatedZ) / matchedUnitCount);
    } else if (ownerCommand != nullptr) {
      (void)CUnitCommand::GetPosition(ownerCommand, mUnit, &unloadCell);
    } else {
      unloadCell.x = static_cast<std::int16_t>(mMoveGoal.minX);
      unloadCell.z = static_cast<std::int16_t>(mMoveGoal.minZ);
    }

    SNavGoal unloadGoal{};
    unloadGoal.minX = static_cast<std::int32_t>(unloadCell.x);
    unloadGoal.minZ = static_cast<std::int32_t>(unloadCell.z);
    unloadGoal.maxX = unloadGoal.minX + 1;
    unloadGoal.maxZ = unloadGoal.minZ + 1;
    unloadGoal.aux0 = 0;
    unloadGoal.aux1 = 0;
    unloadGoal.aux2 = 0;
    unloadGoal.aux3 = 0;
    unloadGoal.aux4 = 0;

    EntitySetTemplate<Unit> commandUnits{};
    (void)CUnitUnloadUnits::Create(mDispatchTask, &unloadGoal, &commandUnits, nullptr);

    mTaskState = TASKSTATE_Preparing;
  }

  /**
   * Dispatches one move task using this assist task's cached goal and
   * parent dispatch lane, then marks this task complete.
   */
  void CUnitAssistMoveTask::IssueMoveTaskAndComplete()
  {
    if (NewMoveTask(mMoveGoal, mDispatchTask, 0, nullptr, 0)) {
      mTaskState = TASKSTATE_Complete;
    }
  }

  /**
   * Advances assist-move task state through wait/start/process transitions.
   */
  int CUnitAssistMoveTask::Execute()
  {
    switch (mTaskState) {
    case TASKSTATE_Preparing:
      mTaskState = TASKSTATE_Waiting;
      return 3;

    case TASKSTATE_Waiting:
      Wait();
      return 1;

    case TASKSTATE_Starting:
      Start();
      return 1;

    case TASKSTATE_Processing:
      IssueMoveTaskAndComplete();
      return 1;

    case TASKSTATE_Complete:
      return -1;

    default:
      return 1;
    }
  }

  /**
   * Allocates one assist-move task and forwards constructor arguments.
   */
  CUnitAssistMoveTask* CUnitAssistMoveTask::Create(
    CCommandTask* const dispatchTask,
    const SNavGoal* const moveGoal
  )
  {
    if (moveGoal == nullptr) {
      return nullptr;
    }

    void* const storage = ::operator new(sizeof(CUnitAssistMoveTask));
    if (!storage) {
      return nullptr;
    }

    try {
      return ::new (storage) CUnitAssistMoveTask(dispatchTask, *moveGoal);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Deserializes base command-task, dispatch pointer, move-goal payload,
   * goal world-position vector, and pathfinding-candidate flag.
   */
  void CUnitAssistMoveTask::MemberDeserialize(
    scfa::ReadArchive* const archive,
    int,
    const scfa::RRef&
  )
  {
    if (archive == nullptr || static_cast<const void*>(this) == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchTaskRef{};
    archive->ReadPointer(&mDispatchTask, &dispatchTaskRef);

    archive->Read(scfa::RTypeOf<moho::SNavGoal>(), &mMoveGoal, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mMoveGoalWorldPosition, ownerRef);
    ReadBoolIntoByteLane(archive, mHasPathFindingPickupCandidate);
  }

  /**
   * Serializes base command-task, dispatch pointer, move-goal payload,
   * goal world-position vector, and pathfinding-candidate flag.
   */
  void CUnitAssistMoveTask::MemberSerialize(
    scfa::WriteArchive* const archive,
    int,
    const scfa::RRef&
  ) const
  {
    if (archive == nullptr || static_cast<const void*>(this) == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchTaskRef{};
    (void)scfa::RRef_CCommandTask(&dispatchTaskRef, mDispatchTask);
    scfa::WriteRawPointer(archive, dispatchTaskRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::SNavGoal>(), &mMoveGoal, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mMoveGoalWorldPosition, ownerRef);
    archive->WriteBool(mHasPathFindingPickupCandidate != 0u);
  }

} // namespace moho

namespace moho
{
} // namespace moho

namespace
{
} // namespace

namespace scfa
{

} // namespace scfa

namespace moho
{
  struct CUnitAssistMoveTaskSerializer : scfa::SerSaveLoadHelper<CUnitAssistMoveTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitAssistMoveTaskSerializer gCUnitAssistMoveTaskSerializer;
} // namespace
