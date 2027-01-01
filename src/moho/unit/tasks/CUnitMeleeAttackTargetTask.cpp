// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitMeleeAttackTargetTask.h"
#include "moho/unit/tasks/TaskThreadWake.h"

#include <utility>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/math/Vector3f.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/task/CCommandTask.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  class CUnitCommand;
}

namespace
{

  [[nodiscard]] std::int16_t RoundToCellCoord(
    const float value
  ) noexcept
  {
    return static_cast<std::int16_t>(std::lrintf(value));
  }

  [[nodiscard]] moho::math::Box3f BuildAxisAlignedCollisionProbe(
    const moho::math::Vector3f& center,
    const float extentX,
    const float extentZ
  ) noexcept
  {
    moho::math::Box3f probe{};
    probe.Center[0] = center.x;
    probe.Center[1] = center.y;
    probe.Center[2] = center.z;

    probe.Axis[0][0] = 1.0f;
    probe.Axis[0][1] = 0.0f;
    probe.Axis[0][2] = 0.0f;
    probe.Axis[1][0] = 0.0f;
    probe.Axis[1][1] = 1.0f;
    probe.Axis[1][2] = 0.0f;
    probe.Axis[2][0] = 0.0f;
    probe.Axis[2][1] = 0.0f;
    probe.Axis[2][2] = 1.0f;

    probe.Extent[0] = extentX;
    probe.Extent[1] = 1000.0f;
    probe.Extent[2] = extentZ;
    return probe;
  }

  [[nodiscard]] bool HasPositionChanged(
    const moho::Entity& entity
  ) noexcept
  {
    return entity.mVarDat.mCurTransform.pos_.x != entity.mVarDat.mLastTransform.pos_.x ||
      entity.mVarDat.mCurTransform.pos_.y != entity.mVarDat.mLastTransform.pos_.y ||
      entity.mVarDat.mCurTransform.pos_.z != entity.mVarDat.mLastTransform.pos_.z;
  }

  constexpr const char* kOnAssignedFocusEntityScript = "OnAssignedFocusEntity";
  constexpr const char* kMeleeTaskAssertText = "Entered the supposedly unreachable.";
  constexpr const char* kMeleeTaskSourcePath = __FILE__;
  constexpr int kMeleeTaskAssertLine = 747;

  [[nodiscard]] moho::SOCellPos ComputeDestinationCellFromUnitGoalOrPosition(
    const moho::Unit& targetUnit
  ) noexcept
  {
    const moho::SFootprint& footprint = targetUnit.GetFootprint();

    moho::math::Vector3f center = targetUnit.GetPosition();
    if (HasPositionChanged(targetUnit) && targetUnit.AiNavigator != nullptr) {
      center = targetUnit.AiNavigator->GetGoalPos();
    }

    moho::SOCellPos destination{};
    destination.x = static_cast<std::int16_t>(
      static_cast<int>(std::lrintf(center.x - (static_cast<float>(footprint.mSizeX) * 0.5f)))
    );
    destination.z = static_cast<std::int16_t>(
      static_cast<int>(std::lrintf(center.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)))
    );
    return destination;
  }

  [[nodiscard]] moho::SOCellPos ComputeMeleeMidpointDestinationCell(
    const moho::Unit& ownerUnit,
    const moho::Unit& targetUnit
  ) noexcept
  {
    const moho::math::Vector3f ownerPos = ownerUnit.GetPosition();
    const moho::math::Vector3f targetPos = targetUnit.GetPosition();
    const moho::SFootprint& ownerFootprint = ownerUnit.GetFootprint();

    moho::SOCellPos destination{};
    destination.x = static_cast<std::int16_t>(static_cast<int>(
      std::lrintf(((targetPos.x + ownerPos.x) * 0.5f) - (static_cast<float>(ownerFootprint.mSizeX) * 0.5f))
    ));
    destination.z = static_cast<std::int16_t>(static_cast<int>(
      std::lrintf(((targetPos.z + ownerPos.z) * 0.5f) - (static_cast<float>(ownerFootprint.mSizeZ) * 0.5f))
    ));
    return destination;
  }

  [[nodiscard]] bool QueryMeleeSpaceForTarget(
    moho::Unit& ownerUnit,
    moho::Unit& targetUnit,
    moho::SOCellPos* const inOutDestination
  )
  {
    if (inOutDestination == nullptr) {
      return false;
    }

    if (targetUnit.IsMobile()) {
      const moho::SFootprint& targetFootprint = targetUnit.GetFootprint();
      const std::uint8_t maxSide =
        (targetFootprint.mSizeX > targetFootprint.mSizeZ) ? targetFootprint.mSizeX : targetFootprint.mSizeZ;
      if (maxSide > 1u) {
        return ownerUnit.HasMeleeSpaceAroundLargeTarget(&targetUnit, inOutDestination, 1);
      }
    }

    return ownerUnit.HasMeleeSpaceAroundSmallTarget(&targetUnit, inOutDestination);
  }

  [[nodiscard]] bool IsAtFootprintOriginCell(
    const moho::Unit& unit,
    const moho::math::Vector3f& worldPos
  ) noexcept
  {
    const moho::SFootprint& footprint = unit.GetFootprint();
    const moho::math::Vector3f unitPos = unit.GetPosition();

    const int unitCellX = static_cast<int>(std::lrintf(unitPos.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    const int unitCellZ = static_cast<int>(std::lrintf(unitPos.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
    const int targetCellX = static_cast<int>(std::lrintf(worldPos.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    const int targetCellZ = static_cast<int>(std::lrintf(worldPos.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));

    return static_cast<std::uint16_t>(unitCellX) == static_cast<std::uint16_t>(targetCellX) &&
      static_cast<std::uint16_t>(unitCellZ) == static_cast<std::uint16_t>(targetCellZ);
  }

  void SetUnitFocusEntity(
    moho::Unit& unit,
    moho::Entity* const focusEntity
  )
  {
    unit.FocusEntityRef.ResetFromObject(focusEntity);
    if (unit.FocusEntityRef.GetObjectPtr() != nullptr) {
      (void)unit.RunScript(kOnAssignedFocusEntityScript);
    }
    unit.NeedSyncGameData = true;
  }

  [[nodiscard]] moho::CUnitCommand* GetCurrentCommand(
    moho::Unit* const unit
  ) noexcept
  {
    if (unit == nullptr || unit->CommandQueue == nullptr) {
      return nullptr;
    }

    return unit->CommandQueue->GetCurrentCommand();
  }

  void CreateMeleeAttackTargetTask(
    moho::CCommandTask* const dispatchTask,
    moho::CAiTarget* const target,
    moho::CAiFormationInstance* const formation,
    const bool ignoreFormation
  )
  {
    void* const storage = ::operator new(sizeof(moho::CUnitMeleeAttackTargetTask));

    try {
      (void)::new (storage) moho::CUnitMeleeAttackTargetTask(dispatchTask, target, formation, ignoreFormation);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }
} // namespace

namespace moho
{
  scfa::RType* CUnitMeleeAttackTargetTask::sType = nullptr;

  /**
   * Initializes one detached melee attack-target task with self-linked listener
   * nodes, empty dispatch/formation lanes, and default target/cache state.
   */
  CUnitMeleeAttackTargetTask::CUnitMeleeAttackTargetTask()
    : CAttackTargetTask()
  {

    mDispatchTask = nullptr;
    mCommand = nullptr;
    mFormation = nullptr;

    mTarget.targetType = EAiTargetType::AITARGET_Entity;
    mTarget.targetEntity.ClearLinkState();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    mTarget.PickTargetPoint();

    mTargetPosition = moho::math::Vector3f::Zero();
    mDestination.x = static_cast<std::int16_t>(-0x8000);
    mDestination.z = static_cast<std::int16_t>(-0x8000);
    mHasMobileTarget = false;
    mIgnoreFormationUpdates = false;
    mNeedsNavigatorGoalUpdate = true;
    mPlanted = false;
  }

  /**
   * Initializes one melee attack-target task from dispatch context and target
   * payload, then binds command/listener lanes and seeds initial attacker state.
   */
  CUnitMeleeAttackTargetTask::CUnitMeleeAttackTargetTask(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation,
    const bool ignoreFormation
  )
    : CAttackTargetTask(dispatchTask)
  {

    mDispatchTask = dispatchTask;
    mCommand = nullptr;
    mFormation = formation;

    mTarget.targetType = EAiTargetType::AITARGET_None;
    mTarget.targetEntity.ClearLinkState();
    mTarget.position = moho::math::Vector3f::Zero();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    if (target != nullptr) {
      mTarget.targetType = target->targetType;
      mTarget.targetEntity = target->targetEntity;
      mTarget.position = target->position;
      mTarget.targetPoint = target->targetPoint;
      mTarget.targetIsMobile = target->targetIsMobile;
    }

    mTargetPosition = moho::math::Vector3f::Zero();
    mDestination.x = static_cast<std::int16_t>(-0x8000);
    mDestination.z = static_cast<std::int16_t>(-0x8000);
    mHasMobileTarget = false;
    mIgnoreFormationUpdates = ignoreFormation;
    mNeedsNavigatorGoalUpdate = true;
    mPlanted = false;

    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;
    if (unit != nullptr) {
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_Attacking));

      if (!mIgnoreFormationUpdates) {
        if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
          navigator->IgnoreFormation(true);
        }
      }

      mCommand = GetCurrentCommand(unit);
      if (CUnitCommand* const command = mCommand; command != nullptr) {
        command->mCoordinationReady = true;
        command->AddListener(this);
      }

      if (!unit->IsMobile()) {
        mFormation = nullptr;
      }

      CAiAttackerImpl* const attacker = unit->AiAttacker;
      if (attacker != nullptr) {
        Listener<EAiAttackerEvent>::ListUnlink();
      }

      mHasMobileTarget = mTarget.targetEntity.GetObjectPtr() != nullptr && mTarget.targetIsMobile;

      UpdatePosition();

      if (unit->IsUnitState(UNITSTATE_Immobile) && unit->GetBlueprint()->AI.NeedUnpack && attacker != nullptr) {
        CAiTarget desiredTarget{};
        desiredTarget.targetType = EAiTargetType::AITARGET_None;
        desiredTarget.targetEntity.ClearLinkState();
        desiredTarget.position = moho::math::Vector3f::Zero();
        desiredTarget.targetPoint = -1;
        desiredTarget.targetIsMobile = false;
        // Added in our engine implementation: a script of the weapons can end the order, which deletes this task while
        // it is made.
        const CTaskDestroyWatch watch(*this);
        attacker->SetDesiredTarget(&desiredTarget);
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }
      }
    }

    commandTask->mTaskState = TASKSTATE_Preparing;
  }

  /**
   * Clears focus/target weak links, detaches listener lanes, resets attacking
   * unit-state bits, and destroys the embedded command-task base slice.
   */
  CUnitMeleeAttackTargetTask::~CUnitMeleeAttackTargetTask()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;

    if (mPlanted && unit != nullptr) {
      unit->FreeOgridRect();
      mPlanted = false;
    }

    if (unit != nullptr) {
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Attacking));

      unit->FocusEntityRef.ResetFromObject(nullptr);
      if (unit->FocusEntityRef.GetObjectPtr() != nullptr) {
        (void)unit->RunScript("OnAssignedFocusEntity");
      }
      unit->NeedSyncGameData = true;
    }

    Listener<ECommandEvent>::ListUnlink();

    if (unit != nullptr) {
      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->IgnoreFormation(false);
      }

      if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
        Listener<EAiAttackerEvent>::ListUnlink();
        attacker->Stop();
      }

      if (mPlanted) {
        unit->FreeOgridRect();
        mPlanted = false;
      }

      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->AbortMove();
      }
    }

    mTarget.targetEntity.UnlinkFromOwnerChain();

    // The base slice is a real `CCommandTask` base now, not raw storage, so the
    // compiler chains its destructor. Calling it here as well would run it
    // twice -- and `~CCommandTask` is virtual, so the call would dispatch back
    // into this destructor and recurse. The two listener bases unlink in their
    // own `~TDatListItem` the same way.
  }

  /**
   * Allocates one melee attack-target task and forwards into dispatch-bound
   * constructor lane with formation-ignore disabled.
   */
  void CUnitMeleeAttackTargetTask::CreateRespectFormation(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation
  )
  {
    CreateMeleeAttackTargetTask(dispatchTask, target, formation, false);
  }

  /**
   * Allocates one melee attack-target task and forwards into dispatch-bound
   * constructor lane with formation-ignore enabled.
   */
  void CUnitMeleeAttackTargetTask::Create(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation
  )
  {
    CreateMeleeAttackTargetTask(dispatchTask, target, formation, true);
  }

  /**
   * Builds one-cell navigator goal bounds from `destinationCell`, pushes the
   * goal to the owner navigator, and caches the destination cell lane.
   */
  void CUnitMeleeAttackTargetTask::SetDestinationCellGoal(
    const SOCellPos& destinationCell
  )
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    SAiNavigatorGoal goal{};
    goal.mPos1.x0 = static_cast<std::int32_t>(destinationCell.x);
    goal.mPos1.z0 = static_cast<std::int32_t>(destinationCell.z);
    goal.mPos1.x1 = goal.mPos1.x0 + 1;
    goal.mPos1.z1 = goal.mPos1.z0 + 1;
    goal.mPos2 = scfa::Rect2i{};
    goal.mLayer = static_cast<ELayer>(0);
    navigator->SetGoal(goal);

    mDestination = destinationCell;
  }

  /**
   * Rebuilds one-cell navigator goal bounds from cached `mDestination`
   * without modifying task destination state.
   */
  void CUnitMeleeAttackTargetTask::RefreshDestinationCellGoal()
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    const SOCellPos& destinationCell = mDestination;
    SAiNavigatorGoal goal{};
    goal.mPos1.x0 = static_cast<std::int32_t>(destinationCell.x);
    goal.mPos1.z0 = static_cast<std::int32_t>(destinationCell.z);
    goal.mPos1.x1 = goal.mPos1.x0 + 1;
    goal.mPos1.z1 = goal.mPos1.z0 + 1;
    goal.mPos2 = scfa::Rect2i{};
    goal.mLayer = static_cast<ELayer>(0);
    navigator->SetGoal(goal);
  }

  /**
   * Converts one world-space destination to footprint-origin cell
   * coordinates, then routes through `SetDestinationCellGoal`.
   */
  void CUnitMeleeAttackTargetTask::SetDestinationGoalFromWorldPosition(
    const moho::math::Vector3f& worldPosition
  )
  {
    const SFootprint& footprint = static_cast<moho::CCommandTask*>(this)->mUnit->GetFootprint();

    SOCellPos destinationCell{};
    destinationCell.x = RoundToCellCoord(worldPosition.x - (static_cast<float>(footprint.mSizeX) * 0.5f));
    destinationCell.z = RoundToCellCoord(worldPosition.z - (static_cast<float>(footprint.mSizeZ) * 0.5f));
    SetDestinationCellGoal(destinationCell);
  }

  /**
   * Sets navigator destination-unit follow lane and refreshes the cached
   * destination cell from target footprint-centered world position.
   */
  void CUnitMeleeAttackTargetTask::SetDestUnit(
    Entity* const destinationEntity
  )
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    navigator->SetDestUnit(destinationEntity);
    if (destinationEntity == nullptr) {
      return;
    }

    const SFootprint& footprint = destinationEntity->GetFootprint();
    SOCellPos destinationCell{};
    destinationCell.x =
      RoundToCellCoord(destinationEntity->mVarDat.mCurTransform.pos_.x - (static_cast<float>(footprint.mSizeX) * 0.5f));
    destinationCell.z =
      RoundToCellCoord(destinationEntity->mVarDat.mCurTransform.pos_.z - (static_cast<float>(footprint.mSizeZ) * 0.5f));
    mDestination = destinationCell;
  }

  /**
   * Refreshes melee destination from formation-adjusted target position when
   * in formation mode, otherwise from live entity target weak-link state.
   */
  void CUnitMeleeAttackTargetTask::UpdateTarget()
  {
    if (mFormation != nullptr) {
      const moho::math::Vector3f targetPos = mTarget.GetTargetPosGun(false);
      SCoordsVec2 formationCenter{};
      formationCenter.x = targetPos.x;
      formationCenter.z = targetPos.z;
      mFormation->SetCoords(formationCenter);

      SOCellPos adjustedPosition{};
      mFormation->GetAdjustedFormationPosition(
        &adjustedPosition, static_cast<moho::CCommandTask*>(this)->mUnit, nullptr
      );
      SetDestinationCellGoal(adjustedPosition);
      return;
    }

    if (!mTarget.HasTarget()) {
      return;
    }

    if (mTarget.targetEntity.GetObjectPtr() == nullptr) {
      return;
    }

    SetDestUnit(mTarget.targetEntity.GetObjectPtr());
  }

  /**
   * Refreshes cached target world position from current target payload and
   * falls back to owner unit position when result is invalid.
   */
  void CUnitMeleeAttackTargetTask::UpdatePosition()
  {
    if (mTarget.HasTarget()) {
      mTargetPosition = mTarget.GetTargetPosGun(false);
    }

    if (!IsValidVector3f(mTargetPosition)) {
      mTargetPosition = static_cast<moho::CCommandTask*>(this)->mUnit->GetPosition();
    }
  }

  /**
   * Returns whether owner unit is within melee guard-scan radius of current
   * target (or cached target position when no target exists).
   */
  bool CUnitMeleeAttackTargetTask::InRange()
  {
    Unit* const unit = static_cast<moho::CCommandTask*>(this)->mUnit;
    const moho::math::Vector3f unitPosition = unit->GetPosition();

    float deltaX = 0.0f;
    float deltaZ = 0.0f;
    if (mTarget.HasTarget()) {
      const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
      deltaX = unitPosition.x - targetPosition.x;
      deltaZ = unitPosition.z - targetPosition.z;
    } else {
      deltaX = unitPosition.x - mTargetPosition.x;
      deltaZ = unitPosition.z - mTargetPosition.z;
    }

    const float planarDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
    return unit->GetBlueprint()->AI.GuardScanRadius > planarDistance;
  }

  /**
   * Returns true when this task is formation-bound and the formation lead
   * unit currently has one desired attacker target.
   */
  bool CUnitMeleeAttackTargetTask::HasFormationLeadDesiredTarget()
  {
    if (!mIgnoreFormationUpdates || mFormation == nullptr) {
      return false;
    }

    Unit* const formationLead =
      static_cast<moho::CCommandTask*>(this)->mUnit->mInfoCache.mFormationLeadRef.GetObjectPtr();
    if (formationLead == nullptr) {
      return false;
    }

    CAiAttackerImpl* const attacker = formationLead->AiAttacker;
    if (attacker == nullptr) {
      return false;
    }

    CAiTarget* const desiredTarget = attacker->GetDesiredTarget();
    return desiredTarget != nullptr && desiredTarget->HasTarget();
  }

  /**
   * Releases planted O-grid reservation and aborts active navigator move.
   */
  void CUnitMeleeAttackTargetTask::FreeSpot()
  {
    Unit* const unit = static_cast<moho::CCommandTask*>(this)->mUnit;
    if (mPlanted) {
      unit->FreeOgridRect();
      mPlanted = false;
    }

    if (unit->AiNavigator != nullptr) {
      unit->AiNavigator->AbortMove();
    }
  }

  /**
   * Returns true when the current destination cell still contacts the target
   * footprint/collision shell for melee engagement.
   */
  bool CUnitMeleeAttackTargetTask::IsDestinationCellInMeleeContactRange()
  {
    if (!mTarget.HasTarget()) {
      return false;
    }

    Entity* const targetEntity = mTarget.GetEntity();
    Unit* const targetUnit = targetEntity ? targetEntity->IsUnit() : nullptr;
    if (targetUnit == nullptr) {
      return false;
    }

    Unit* const ownerUnit = static_cast<moho::CCommandTask*>(this)->mUnit;
    const SFootprint& ownerFootprint = ownerUnit->GetFootprint();
    const SFootprint& targetFootprint = targetEntity->GetFootprint();

    const std::uint8_t targetMaxSide =
      (targetFootprint.mSizeX > targetFootprint.mSizeZ) ? targetFootprint.mSizeX : targetFootprint.mSizeZ;
    if (targetUnit->IsMobile() && targetMaxSide > 1u) {
      if (targetEntity->CollisionExtents == nullptr) {
        return false;
      }

      const moho::math::Vector3f destinationCenter{
        static_cast<float>(mDestination.x) + (static_cast<float>(ownerFootprint.mSizeX) * 0.5f),
        0.0f,
        static_cast<float>(mDestination.z) + (static_cast<float>(ownerFootprint.mSizeZ) * 0.5f),
      };
      const float halfSizeX = static_cast<float>(ownerFootprint.mSizeX) * 0.5f;
      const float halfSizeZ = static_cast<float>(ownerFootprint.mSizeZ) * 0.5f;
      const moho::math::Box3f outerProbe =
        BuildAxisAlignedCollisionProbe(destinationCenter, halfSizeX + 1.0f, halfSizeZ + 1.0f);
      const moho::math::Box3f innerProbe = BuildAxisAlignedCollisionProbe(destinationCenter, halfSizeX, halfSizeZ);

      CollisionResult collisionResult{};
      return targetEntity->CollisionExtents->CollideBox(&outerProbe, &collisionResult) &&
        !targetEntity->CollisionExtents->CollideBox(&innerProbe, &collisionResult);
    }

    SCoordsVec2 targetCenterXZ{};
    if (HasPositionChanged(*targetEntity) && targetUnit->AiNavigator != nullptr) {
      const moho::math::Vector3f targetGoalPos = targetUnit->AiNavigator->GetGoalPos();
      targetCenterXZ.x = targetGoalPos.x;
      targetCenterXZ.z = targetGoalPos.z;
    } else {
      const moho::math::Vector3f targetPosition = targetUnit->GetPosition();
      targetCenterXZ.x = targetPosition.x;
      targetCenterXZ.z = targetPosition.z;
    }

    scfa::Rect2i targetRect{};
    COORDS_ToGridRect(&targetRect, targetCenterXZ, targetFootprint);

    SCoordsVec2 destinationCenterXZ{};
    destinationCenterXZ.x = static_cast<float>(mDestination.x) + (static_cast<float>(ownerFootprint.mSizeX) * 0.5f);
    destinationCenterXZ.z = static_cast<float>(mDestination.z) + (static_cast<float>(ownerFootprint.mSizeZ) * 0.5f);

    scfa::Rect2i destinationRect{};
    COORDS_ToGridRect(&destinationRect, destinationCenterXZ, ownerFootprint);
    return destinationRect.Touches(targetRect);
  }

  /**
   * Applies a new desired attacker target when it differs by entity;
   * otherwise resets attacker reporting state.
   */
  bool CUnitMeleeAttackTargetTask::UpdateDesiredTarget(
    CAiTarget* const desiredTarget
  )
  {
    CAiAttackerImpl* const attacker = static_cast<moho::CCommandTask*>(this)->mUnit->AiAttacker;
    if (attacker == nullptr) {
      return true;
    }

    // A raw pointer comparison instead makes two entity-less targets -- an
    // attack-ground order, say -- look identical, so the attacker never
    // receives the new target and nothing ever fires.
    CAiTarget* const currentDesiredTarget = attacker->GetDesiredTarget();
    const bool sameEntityTarget = desiredTarget != nullptr && currentDesiredTarget != nullptr &&
      desiredTarget->HasSameTargetEntity(*currentDesiredTarget);
    if (!sameEntityTarget) {
      // Added in our engine implementation: a script of the weapons can end the order and delete this task.
      const CTaskDestroyWatch watch(*this);
      attacker->SetDesiredTarget(desiredTarget);
      return !IsTaskDestroyed(watch.Flag());
    }

    attacker->ResetReportingState();
    return true;
  }

  /**
   * Reconciles formation/target state and refreshes melee navigator goals
   * from either formation-adjusted cells or current cached target position.
   */
  bool CUnitMeleeAttackTargetTask::RefreshMeleeNavigationGoal()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;

    // Clear desired target while unpacking so attacker lanes do not hold stale target payload.
    if (unit->IsUnitState(UNITSTATE_Immobile) && unit->GetBlueprint()->AI.NeedUnpack && unit->AiAttacker != nullptr) {
      CAiTarget desiredTarget{};
      desiredTarget.targetType = EAiTargetType::AITARGET_None;
      desiredTarget.targetEntity.ClearLinkState();
      desiredTarget.position = moho::math::Vector3f::Zero();
      desiredTarget.targetPoint = -1;
      desiredTarget.targetIsMobile = false;
      // Added in our engine implementation: a script of the weapons can end the order and delete this task.
      const CTaskDestroyWatch watch(*this);
      unit->AiAttacker->SetDesiredTarget(&desiredTarget);
      if (IsTaskDestroyed(watch.Flag())) {
        return false;
      }
    }

    if (mFormation != nullptr) {
      if (mHasMobileTarget) {
        UpdatePosition();
        const moho::math::Vector3f targetPos = mTarget.GetTargetPosGun(false);
        mFormation->SetCoords(SCoordsVec2{targetPos.x, targetPos.z});
      } else {
        if (!mFormation->Contains(unit, true)) {
          scfa::Warnf(" formation doesn't contain attacking unit! ");
          scfa::Warnf(" -- Unit id = (%d) -- ", unit->id_);
        }

        const SFootprint& footprint = unit->GetFootprint();
        SOCellPos adjustedPosition{};
        mFormation->GetAdjustedFormationPosition(&adjustedPosition, unit, nullptr);
        mTargetPosition = COORDS_ToWorldPos(
          unit->SimulationRef->mMapData,
          adjustedPosition,
          static_cast<ELayer>(std::to_underlying(footprint.mOccupancyCaps)),
          static_cast<int>(footprint.mSizeX),
          static_cast<int>(footprint.mSizeZ)
        );
        if (!IsValidVector3f(mTargetPosition)) {
          mTargetPosition = unit->GetPosition();
        }
      }

      if (mNeedsNavigatorGoalUpdate) {
        SOCellPos adjustedPosition{};
        mFormation->GetAdjustedFormationPosition(&adjustedPosition, unit, nullptr);
        SetDestinationCellGoal(adjustedPosition);
        mNeedsNavigatorGoalUpdate = false;
        return true;
      }
    } else {
      UpdatePosition();
      if (mNeedsNavigatorGoalUpdate) {
        SetDestinationGoalFromWorldPosition(mTargetPosition);
        mNeedsNavigatorGoalUpdate = false;
        return true;
      }
    }

    if (mTarget.HasTarget() && mPlanted) {
      RefreshDestinationCellGoal();
    } else {
      SetDestinationGoalFromWorldPosition(mTargetPosition);
    }

    mNeedsNavigatorGoalUpdate = false;
    return true;
  }

  /**
   * Syncs command-target payload on event `0` and advances task state from
   * waiting to starting.
   */
  void CUnitMeleeAttackTargetTask::HandleCommandEvent(
    const ECommandEvent event
  )
  {
    if (static_cast<std::int32_t>(event) != 0) {
      return;
    }

    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    mTarget = mCommand->mTarget;
    commandTask->mTaskState = TASKSTATE_Starting;
    WakeOwnerThreadForImmediateTick(commandTask);
  }

  /**
   * Handles attacker-event transitions for melee task state flow, including target refresh/replant when new melee
   * contact room opens around focus target.
   */
  void CUnitMeleeAttackTargetTask::HandleAiAttackerEvent(
    const EAiAttackerEvent event
  )
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;

    if (!mTarget.HasTarget()) {
      commandTask->mTaskState = TASKSTATE_Waiting;
      WakeOwnerThreadForImmediateTick(commandTask);
      return;
    }

    switch (static_cast<int>(event)) {
    case 0:
    case 2:
      return;

    case 1:
      commandTask->mTaskState = TASKSTATE_5;
      break;

    case 8:
      *commandTask->mDispatchResult = static_cast<EAiResult>(1);
      commandTask->mTaskState = TASKSTATE_6;
      break;

    case 9: {
      const WeakPtr<Entity>& focusWeak = unit->FocusEntityRef;
      if (focusWeak.GetObjectPtr() != nullptr) {
        Entity* const focusEntity = unit->GetFocusEntity();
        Unit* const targetUnit = focusEntity != nullptr ? focusEntity->IsUnit() : nullptr;
        if (targetUnit != nullptr) {
          const SFootprint& targetFootprint = focusEntity->GetFootprint();
          SOCellPos candidateDestination = targetFootprint.ToCellPos(targetUnit->AiNavigator->GetGoalPos());

          if (QueryMeleeSpaceForTarget(*unit, *targetUnit, &candidateDestination)) {
            mDestination = candidateDestination;
            FreeSpot();

            CAiTarget updatedTarget{};
            (void)updatedTarget.UpdateTarget(unit->GetFocusEntity());
            mTarget = updatedTarget;

            const moho::math::Vector3f reserveCenter =
              COORDS_ToWorldPos(unit->SimulationRef->mMapData, mDestination, unit->GetFootprint());
            const SCoordsVec2 reserveCenterXZ{reserveCenter.x, reserveCenter.z};
            scfa::Rect2i reserveRect{};
            COORDS_ToGridRect(&reserveRect, reserveCenterXZ, unit->GetFootprint());
            unit->ReserveOgridRect(reserveRect);
            mPlanted = true;

            if (!RefreshMeleeNavigationGoal()) {
              return;
            }
            commandTask->mTaskState = TASKSTATE_Complete;
            commandTask->TaskResume(false, 0);
          }
        }
      }
      break;
    }

    default:
      commandTask->mTaskState = TASKSTATE_Waiting;
      break;
    }

    WakeOwnerThreadForImmediateTick(commandTask);
  }

  /**
   * Scans nearby enemy units, scores melee candidates, and selects one target
   * plus destination cell for waiting-state engagement logic.
   */
  Unit* CUnitMeleeAttackTargetTask::SelectWaitingMeleeTarget(
    bool* const outHasImmediateMeleeSpace
  )
  {
    if (outHasImmediateMeleeSpace != nullptr) {
      *outHasImmediateMeleeSpace = false;
    }

    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const ownerUnit = commandTask->mUnit;
    if (ownerUnit == nullptr || ownerUnit->SimulationRef == nullptr || ownerUnit->SimulationRef->mOGrid == nullptr) {
      return nullptr;
    }

    CArmyImpl* const ownerArmy = ownerUnit->ArmyRef;
    if (ownerArmy == nullptr) {
      return nullptr;
    }

    CAiAttackerImpl* const ownerAttacker = ownerUnit->AiAttacker;
    CAiReconDBImpl* const reconDb = ownerArmy->GetReconDB();
    const moho::math::Vector3f ownerPosition = ownerUnit->GetPosition();
    const float guardScanRadius = ownerUnit->GetBlueprint()->AI.GuardScanRadius;

    // `func_EntitiesAroundPoint`, whose own range test is `r*r > d*d`.
    scfa::core::FastVectorN<CollisionResult, 10> nearbyEntities{};
    EntitiesAroundPoint(
      nearbyEntities, guardScanRadius, *ownerUnit->SimulationRef->mOGrid, EEntityType::ENTITYTYPE_Unit, ownerPosition
    );

    EntitySetTemplate<Entity> candidateSet{};
    for (const CollisionResult& nearby : nearbyEntities) {
      Entity* const candidateEntity = nearby.sourceEntity;
      Unit* const candidateUnit = candidateEntity ? candidateEntity->IsUnit() : nullptr;
      if (candidateUnit == nullptr) {
        continue;
      }

      if (candidateUnit->IsDead() || candidateUnit->DestroyQueued()) {
        continue;
      }

      const int candidateArmyIndex = candidateEntity->GetArmyIndex();
      if (candidateArmyIndex < 0 || !ownerArmy->IsEnemy(static_cast<std::uint32_t>(candidateArmyIndex))) {
        continue;
      }

      if (candidateEntity->IsInCategory("BENIGN")) {
        continue;
      }

      if (reconDb == nullptr || reconDb->ReconGetBlip(candidateUnit) == nullptr) {
        continue;
      }

      if (ownerAttacker != nullptr && !ownerAttacker->CanAttackTarget(&mTarget)) {
        continue;
      }

      (void)candidateSet.Add(candidateEntity);
    }

    Entity* bestReachableEntity = nullptr;
    Entity* bestFallbackEntity = nullptr;
    float bestReachableScore = scfa::pInf;
    float bestFallbackScore = scfa::pInf;

    for (Entity* const candidateEntity : candidateSet) {
      Unit* const candidateUnit = candidateEntity ? candidateEntity->IsUnit() : nullptr;
      if (candidateUnit == nullptr) {
        continue;
      }

      const moho::math::Vector3f candidatePosition = candidateUnit->GetPosition();
      const float dx = ownerPosition.x - candidatePosition.x;
      const float dz = ownerPosition.z - candidatePosition.z;
      float weightedScore = (dx * dx) + (dz * dz);

      if (candidateUnit->IsUnitState(UNITSTATE_Attacking) && candidateUnit->GetFocusEntity() != nullptr) {
        if (mTarget.HasTarget() && candidateEntity == mTarget.GetEntity()) {
          weightedScore = 0.0f;
        } else {
          Entity* const focusedEntity = const_cast<Entity*>(candidateUnit->GetFocusEntity());
          const Unit* const focusedUnit = focusedEntity ? focusedEntity->IsUnit() : nullptr;
          weightedScore *= (focusedUnit == ownerUnit) ? 0.25f : 4.0f;
        }
      }

      if (weightedScore < bestReachableScore) {
        SOCellPos candidateDestination{};
        if (
          candidateUnit->mIsMelee && candidateUnit->IsUnitState(UNITSTATE_Attacking) &&
          candidateUnit->GetFocusEntity() == nullptr
        ) {
          candidateDestination = ComputeMeleeMidpointDestinationCell(*ownerUnit, *candidateUnit);
        } else {
          candidateDestination = ComputeDestinationCellFromUnitGoalOrPosition(*candidateUnit);
        }

        if (QueryMeleeSpaceForTarget(*ownerUnit, *candidateUnit, &candidateDestination)) {
          bestReachableEntity = candidateEntity;
          mDestination = candidateDestination;
          bestReachableScore = weightedScore;
        }
      }

      if (weightedScore < bestFallbackScore) {
        bestFallbackScore = weightedScore;
        bestFallbackEntity = candidateEntity;
      }
    }

    if (bestReachableEntity != nullptr) {
      if (outHasImmediateMeleeSpace != nullptr) {
        *outHasImmediateMeleeSpace = true;
      }
      return bestReachableEntity->IsUnit();
    }

    if (bestFallbackEntity != nullptr) {
      return bestFallbackEntity->IsUnit();
    }

    return nullptr;
  }

  /**
   * Runs one melee attack-target tick for the task thread.
   */
  int CUnitMeleeAttackTargetTask::Execute()
  {
    return TaskTick();
  }

  /**
   * Advances one melee attack task-state tick and returns the scheduler
   * result code for task-thread control flow.
   */
  int CUnitMeleeAttackTargetTask::TaskTick()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;
    if (unit == nullptr) {
      return -1;
    }

    IAiNavigator* const navigator = unit->AiNavigator;

    if (!mTarget.HasTarget()) {
      CUnitCommandQueue* const commandQueue = unit->CommandQueue;
      if (commandQueue != nullptr && commandQueue->mCommandVec.size() >= 2u) {
        if (CUnitCommand* const nextCommand = commandQueue->mCommandVec[1].GetObjectPtr(); nextCommand != nullptr) {
          return -1;
        }
      }
    }

    switch (commandTask->mTaskState) {
    case TASKSTATE_Preparing: {
      CUnitCommand* const command = mCommand;
      if (command == nullptr) {
        return -1;
      }
      if (command->IsCoordinating() && !command->IsDone()) {
        return 10;
      }

      commandTask->mTaskState = TASKSTATE_Starting;
      return 0;
    }

    case TASKSTATE_Waiting: {
      if (mPlanted) {
        unit->FreeOgridRect();
        mPlanted = false;
      }

      bool hasImmediateMeleeSpace = false;
      Unit* const selectedTarget = SelectWaitingMeleeTarget(&hasImmediateMeleeSpace);
      if (selectedTarget == nullptr) {
        commandTask->mTaskState = TASKSTATE_6;
        return 1;
      }

      (void)mTarget.UpdateTarget(static_cast<Entity*>(selectedTarget));
      if (!hasImmediateMeleeSpace) {
        if (!RefreshMeleeNavigationGoal()) {
          return 5;
        }
        SetUnitFocusEntity(*unit, nullptr);
        commandTask->mTaskState = TASKSTATE_Processing;
        return 5;
      }

      const moho::math::Vector3f reserveCenter =
        COORDS_ToWorldPos(unit->SimulationRef->mMapData, mDestination, unit->GetFootprint());
      const SCoordsVec2 reserveCenterXZ{reserveCenter.x, reserveCenter.z};
      scfa::Rect2i reserveRect{};
      COORDS_ToGridRect(&reserveRect, reserveCenterXZ, unit->GetFootprint());
      unit->ReserveOgridRect(reserveRect);
      mPlanted = true;

      if (!RefreshMeleeNavigationGoal()) {
        return 1;
      }
      const bool* const destroyed = commandTask->mDestroyFlag;
      SetUnitFocusEntity(*unit, static_cast<Entity*>(selectedTarget));
      // Added in our engine implementation: the script can end the order and delete this task.
      if (!IsTaskDestroyed(destroyed)) {
        commandTask->mTaskState = TASKSTATE_Complete;
      }

      if (selectedTarget->IsUnitState(UNITSTATE_Attacking) && selectedTarget->GetFocusEntity() == nullptr) {
        if (CAiAttackerImpl* const targetAttacker = selectedTarget->AiAttacker; targetAttacker != nullptr) {
          targetAttacker->ForceEngage(static_cast<Entity*>(unit));
        }
      }

      return 1;
    }

    case TASKSTATE_Starting:
      if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
        attacker->AddListener(this);
      }
      if (!RefreshMeleeNavigationGoal()) {
        return 1;
      }
      commandTask->mTaskState = TASKSTATE_Processing;
      return 1;

    case TASKSTATE_Processing: {
      if (mFormation != nullptr) {
        Unit* const formationLead = unit->mInfoCache.mFormationLeadRef.GetObjectPtr();
        if (formationLead != unit && mIgnoreFormationUpdates) {
          if (HasFormationLeadDesiredTarget()) {
            mFormation = nullptr;
            mIgnoreFormationUpdates = false;
            if (navigator != nullptr) {
              navigator->IgnoreFormation(true);
            }
            commandTask->mTaskState = TASKSTATE_Waiting;
            return 1;
          }
          return 1;
        }
      }

      if (!InRange()) {
        if (navigator == nullptr || navigator->GetStatus() != AINAVSTATUS_Idle) {
          if (mHasMobileTarget && mTarget.HasTarget()) {
            const moho::math::Vector3f targetPos = mTarget.GetTargetPosGun(false);
            const float dx = mTargetPosition.x - targetPos.x;
            const float dy = mTargetPosition.y - targetPos.y;
            const float dz = mTargetPosition.z - targetPos.z;
            if (std::sqrt(((dz * dz) + (dy * dy)) + (dx * dx)) > 10.0f) {
              UpdateTarget();
              UpdatePosition();
            }
          }
        } else {
          commandTask->mTaskState = TASKSTATE_Starting;
        }

        return 1;
      }

      mFormation = nullptr;
      mIgnoreFormationUpdates = false;
      if (navigator != nullptr) {
        navigator->IgnoreFormation(true);
      }
      commandTask->mTaskState = TASKSTATE_Waiting;
      return 1;
    }

    case TASKSTATE_Complete: {
      const SFootprint& ownerFootprint = unit->GetFootprint();
      const moho::math::Vector3f destinationCenter{
        static_cast<float>(mDestination.x) + (static_cast<float>(ownerFootprint.mSizeX) * 0.5f),
        0.0f,
        static_cast<float>(mDestination.z) + (static_cast<float>(ownerFootprint.mSizeZ) * 0.5f),
      };

      if (IsDestinationCellInMeleeContactRange()) {
        if (IsAtFootprintOriginCell(*unit, destinationCenter)) {
          if (UpdateDesiredTarget(&mTarget)) {
            commandTask->mTaskState = TASKSTATE_5;
          }
        }
      } else {
        CAiTarget clearTarget{};
        clearTarget.targetType = EAiTargetType::AITARGET_Entity;
        clearTarget.targetEntity.ClearLinkState();
        clearTarget.position = moho::math::Vector3f::Zero();
        clearTarget.targetPoint = -1;
        clearTarget.targetIsMobile = false;
        clearTarget.PickTargetPoint();

        if (UpdateDesiredTarget(&clearTarget)) {
          commandTask->mTaskState = TASKSTATE_Waiting;
        }
      }

      return 1;
    }

    case TASKSTATE_5:
      FreeSpot();
      return -2;

    case TASKSTATE_6: {
      const moho::math::Vector3f currentPosition = unit->GetPosition();
      const SCoordsVec2 centerXZ{currentPosition.x, currentPosition.z};
      scfa::Rect2i reserveRect{};
      COORDS_ToGridRect(&reserveRect, centerXZ, unit->GetFootprint());
      unit->ReserveOgridRect(reserveRect);
      mPlanted = true;

      SetDestinationGoalFromWorldPosition(currentPosition);
      commandTask->mTaskState = TASKSTATE_7;
      return 20;
    }

    case TASKSTATE_7:
      FreeSpot();
      return -1;

    default:
      scfa::HandleAssertFailure(kMeleeTaskAssertText, kMeleeTaskAssertLine, kMeleeTaskSourcePath);
      return -1;
    }
  }

  /**
   * Deserializes base command-task state, melee-task pointer lanes, target
   * payload, navigation flags, destination cell, and planted-state lane.
   */
  void CUnitMeleeAttackTargetTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), commandTask, ownerRef);
    archive->ReadPointer(&mDispatchTask, &ownerRef);
    archive->ReadPointer(&mCommand, &ownerRef);

    IFormationInstance* formationBase = static_cast<IFormationInstance*>(mFormation);
    archive->ReadPointer(&formationBase, &ownerRef);
    mFormation = static_cast<CAiFormationInstance*>(formationBase);

    archive->Read(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, ownerRef);

    bool hasMobileTarget = mHasMobileTarget;
    archive->ReadBool(&hasMobileTarget);
    mHasMobileTarget = hasMobileTarget;

    bool ignoreFormationUpdates = mIgnoreFormationUpdates;
    archive->ReadBool(&ignoreFormationUpdates);
    mIgnoreFormationUpdates = ignoreFormationUpdates;

    bool needsNavigatorGoalUpdate = mNeedsNavigatorGoalUpdate;
    archive->ReadBool(&needsNavigatorGoalUpdate);
    mNeedsNavigatorGoalUpdate = needsNavigatorGoalUpdate;

    archive->Read(scfa::RTypeOf<moho::SOCellPos>(), &mDestination, ownerRef);

    bool planted = mPlanted;
    archive->ReadBool(&planted);
    mPlanted = planted;
  }

  /**
   * Serializes base command-task state, melee-task pointer lanes, target
   * payload, navigation flags, destination cell, and planted-state lane.
   */
  void CUnitMeleeAttackTargetTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    CCommandTask* const commandTask = const_cast<CCommandTask*>(static_cast<const CCommandTask*>(this));
    const scfa::RRef ownerRef{};

    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), commandTask, ownerRef);

    scfa::RRef pointerRef{};
    (void)scfa::RRef_CCommandTask(&pointerRef, mDispatchTask);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    pointerRef = scfa::MakeRRef<moho::CUnitCommand>(mCommand);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    (void)scfa::RRef_IFormationInstance(&pointerRef, static_cast<IFormationInstance*>(mFormation));
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, ownerRef);
    archive->WriteBool(mHasMobileTarget);
    archive->WriteBool(mIgnoreFormationUpdates);
    archive->WriteBool(mNeedsNavigatorGoalUpdate);
    archive->Write(scfa::RTypeOf<moho::SOCellPos>(), &mDestination, ownerRef);
    archive->WriteBool(mPlanted);
  }

} // namespace moho

namespace scfa
{

} // namespace scfa

namespace
{
} // namespace

namespace moho
{
} // namespace moho

namespace moho
{
  struct CUnitMeleeAttackTargetTaskSerializer : scfa::SerSaveLoadHelper<CUnitMeleeAttackTargetTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitMeleeAttackTargetTaskSerializer gCUnitMeleeAttackTargetTaskSerializer;
} // namespace
