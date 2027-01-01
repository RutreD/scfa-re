// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitAttackTargetTask.h"
#include "moho/unit/tasks/TaskThreadWake.h"

#include <utility>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/entity/Entity.h"
#include "moho/math/Vector3f.h"
#include "moho/math/QuaternionMath.h"
#include "moho/path/SNavGoal.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/task/CCommandTask.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CUnitMeleeAttackTargetTask.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  [[nodiscard]]
  bool
  PrepareMove(int moveFlags, Unit* unit, moho::math::Vector3f* inOutPos, scfa::Rect2f* outSkirtRect, bool useWholeMap);

} // namespace moho

namespace
{

  /**
   * Resolves and caches the reflected runtime type for
   * `CUnitAttackTargetTask`.
   */
  [[nodiscard, maybe_unused]] scfa::RType* CachedCUnitAttackTargetTaskType()
  {
    scfa::RType* type = moho::CUnitAttackTargetTask::sType;
    if (type == nullptr) {
      type = scfa::LookupRType(typeid(moho::CUnitAttackTargetTask));
      moho::CUnitAttackTargetTask::sType = type;
    }
    return type;
  }

  struct CUnitAttackTargetTaskSerializer : scfa::SerSaveLoadHelper<moho::CUnitAttackTargetTask>
  {};

  // -- MSVC's own compiler-generated dynamic initializer for this global runs
  CUnitAttackTargetTaskSerializer gCUnitAttackTargetTaskSerializer;

  /**
   * Forces this translation unit's global `CUnitAttackTargetTaskSerializer` instance to link into the reflection
   * bootstrap sequence.
   */
  void register_CUnitAttackTargetTaskSerializer()
  {
    (void)gCUnitAttackTargetTaskSerializer;
  }

  struct CUnitAttackTargetTaskSerializerStartupBootstrap
  {
    CUnitAttackTargetTaskSerializerStartupBootstrap()
    {
      register_CUnitAttackTargetTaskSerializer();
    }
  };

  [[maybe_unused]] CUnitAttackTargetTaskSerializerStartupBootstrap gCUnitAttackTargetTaskSerializerStartupBootstrap;

  [[nodiscard]] int RoundToCellCoord(
    const float value
  ) noexcept
  {
    return static_cast<int>(std::lrintf(value));
  }

  [[nodiscard]] bool HasEntityMoved(
    const moho::Entity& entity
  ) noexcept
  {
    return entity.mVarDat.mCurTransform.pos_.x != entity.mVarDat.mLastTransform.pos_.x ||
      entity.mVarDat.mCurTransform.pos_.y != entity.mVarDat.mLastTransform.pos_.y ||
      entity.mVarDat.mCurTransform.pos_.z != entity.mVarDat.mLastTransform.pos_.z;
  }

  constexpr const char* kAttackTaskAssertText = "Entered the supposedly unreachable.";
  constexpr const int kAttackTaskAssertLine = 683;
  constexpr const char* kAttackTaskSourcePath = __FILE__;
} // namespace

namespace moho
{
  scfa::RType* CUnitAttackTargetTask::sType = nullptr;

  /**
   * Chooses melee-vs-ranged attack task allocation from dispatch unit state,
   * then forwards into the corresponding dispatch-bound constructor lane.
   */
  void CAttackTargetTask::Create(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation
  )
  {
    if (dispatchTask != nullptr && dispatchTask->mUnit != nullptr && dispatchTask->mUnit->mIsMelee) {
      CUnitMeleeAttackTargetTask::Create(dispatchTask, target, formation);
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitAttackTargetTask));

    try {
      ::new (storage) CUnitAttackTargetTask(dispatchTask, target, formation, true, false);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Formation-respecting dispatch: melee units go through `CUnitMeleeAttackTargetTask::CreateRespectFormation`; ranged
   * units get a `CUnitAttackTargetTask` with `ignoreFormation=false` and the caller's overcharge-weapon toggle.
   */
  void CAttackTargetTask::CreateRespectFormation(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation,
    const bool enableOverchargeWeapon
  )
  {
    if (dispatchTask != nullptr && dispatchTask->mUnit != nullptr && dispatchTask->mUnit->mIsMelee) {
      CUnitMeleeAttackTargetTask::CreateRespectFormation(dispatchTask, target, formation);
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitAttackTargetTask));

    try {
      ::new (storage) CUnitAttackTargetTask(dispatchTask, target, formation, false, enableOverchargeWeapon);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Initializes one detached ranged attack-target task with self-linked
   * listener nodes and default target/cache lanes.
   */
  CUnitAttackTargetTask::CUnitAttackTargetTask()
    : CAttackTargetTask()
  {

    mDispatchTask = nullptr;
    mCommand = nullptr;
    mFormation = nullptr;
    mWeapon = nullptr;

    mTarget.targetType = EAiTargetType::AITARGET_Entity;
    mTarget.targetEntity.ClearLinkState();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    mTarget.PickTargetPoint();

    mTargetPosition = moho::math::Vector3f::Zero();
    mHasMobileTarget = 0u;
    mIgnoreFormationUpdates = 0u;
    mIsGrounded = 1u;
  }

  /**
   * Initializes one ranged attack-target task from dispatch context, target
   * payload, formation lane, and overcharge toggle state.
   */
  CUnitAttackTargetTask::CUnitAttackTargetTask(
    CCommandTask* const dispatchTask,
    CAiTarget* const target,
    CAiFormationInstance* const formation,
    const bool ignoreFormation,
    const bool enableOverchargeWeapon
  )
    : CAttackTargetTask(dispatchTask)
  {

    mDispatchTask = dispatchTask;
    mCommand = nullptr;
    mFormation = formation;
    mWeapon = nullptr;

    mTarget.targetType = EAiTargetType::AITARGET_None;
    mTarget.targetEntity.ClearLinkState();
    mTarget.position = moho::math::Vector3f::Zero();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    if (target != nullptr) {
      mTarget = *target;
    }

    mTargetPosition = moho::math::Vector3f::Zero();
    mHasMobileTarget = 0u;
    mIgnoreFormationUpdates = ignoreFormation ? 1u : 0u;
    mIsGrounded = 1u;

    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;
    if (unit == nullptr) {
      commandTask->mTaskState = TASKSTATE_Preparing;
      return;
    }

    SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_Attacking));

    if (mIgnoreFormationUpdates == 0u) {
      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->IgnoreFormation(true);
      }
    }

    if (CUnitCommandQueue* const commandQueue = unit->CommandQueue; commandQueue != nullptr) {
      mCommand = commandQueue->GetCurrentCommand();
    }
    if (mCommand != nullptr) {
      // Ready to coordinate: `CUnitCommand::IsDone` waits for this on the command and on every peer in
      // `mCoordinatingOrders` before a coordinated attack leaves Preparing.
      mCommand->mCoordinationReady = true;
      mCommand->AddListener(this);
    }

    if (!unit->IsMobile()) {
      mFormation = nullptr;
    }

    if (unit->IsInCategory("TARGETCHASER")) {
      mFormation = nullptr;
    }

    CAiAttackerImpl* const attacker = unit->AiAttacker;
    if (attacker != nullptr) {
      Listener<EAiAttackerEvent>::ListUnlink();

      if (enableOverchargeWeapon) {
        const int weaponCount = attacker->GetWeaponCount();
        for (int weaponIndex = 0; weaponIndex < weaponCount; ++weaponIndex) {
          UnitWeapon* const weapon = attacker->GetWeapon(weaponIndex);
          if (
            weapon != nullptr && weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->OverChargeWeapon != 0u
          ) {
            mWeapon = weapon;
            // Added in our engine implementation: the script can end the order, which deletes this task while it is
            // made.
            const CTaskDestroyWatch watch(*this);
            (void)weapon->RunScript("OnEnableWeapon");
            if (IsTaskDestroyed(watch.Flag())) {
              return;
            }
            break;
          }
        }
      }
    }

    mHasMobileTarget = (mTarget.targetEntity.GetObjectPtr() != nullptr && mTarget.targetIsMobile) ? 1u : 0u;

    UpdatePos();

    if (unit->IsUnitState(UNITSTATE_Immobile) && unit->GetBlueprint()->AI.NeedUnpack && attacker != nullptr) {
      // Added in our engine implementation: a script of the weapons can end the order just the same.
      const CTaskDestroyWatch watch(*this);
      CAiTarget clearTarget{};
      attacker->SetDesiredTarget(&clearTarget);
      if (IsTaskDestroyed(watch.Flag())) {
        return;
      }
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint != nullptr && blueprint->Air.CanFly != 0u) {
      mIsGrounded = 0u;
    }

    commandTask->mTaskState = TASKSTATE_Preparing;
  }

  /**
   * Clears attack-task unit/listener lanes, disables temporary weapon state,
   * and tears down the embedded command-task base slice.
   */
  CUnitAttackTargetTask::~CUnitAttackTargetTask()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;

    if (unit != nullptr) {
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Attacking));
    }

    Listener<ECommandEvent>::ListUnlink();

    if (unit != nullptr) {
      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->IgnoreFormation(false);
      }
    }

    if (mWeapon != nullptr) {
      (void)mWeapon->RunScript("OnDisableWeapon");
    }

    if (unit != nullptr) {
      if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
        Listener<EAiAttackerEvent>::ListUnlink();
        attacker->Stop();
      }

      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->IgnoreFormation(false);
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
   * Builds one rectangular navigator goal centered on target position and half-weapon-radius extents, then dispatches
   * it through the owner `IAiNavigator`.
   */
  void CUnitAttackTargetTask::SetWeaponGoal(
    const moho::math::Vector3f& targetPosition,
    UnitWeapon* const weapon
  )
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr || weapon == nullptr || weapon->mWeaponBlueprint == nullptr) {
      return;
    }

    const int maxRadius = static_cast<int>(weapon->mWeaponBlueprint->MaxRadius);
    const float halfRadius = static_cast<float>(maxRadius) * 0.5f;

    const int minX = static_cast<std::int16_t>(RoundToCellCoord(targetPosition.x - halfRadius));
    const int minZ = static_cast<std::int16_t>(RoundToCellCoord(targetPosition.z - halfRadius));

    SAiNavigatorGoal goal{};
    goal.mPos1.x0 = minX;
    goal.mPos1.z0 = minZ;
    goal.mPos1.x1 = minX + maxRadius;
    goal.mPos1.z1 = minZ + maxRadius;
    goal.mPos2 = scfa::Rect2i{};
    goal.mLayer = static_cast<ELayer>(0);
    navigator->SetGoal(goal);
  }

  /**
   * Builds one single-cell navigator goal around the provided map cell and
   * dispatches it through the owner unit navigator.
   */
  void CUnitAttackTargetTask::SetPosGoal(
    const SOCellPos& targetCell
  )
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    SAiNavigatorGoal goal{};
    goal.mPos1.x0 = static_cast<int>(targetCell.x);
    goal.mPos1.z0 = static_cast<int>(targetCell.z);
    goal.mPos1.x1 = goal.mPos1.x0 + 1;
    goal.mPos1.z1 = goal.mPos1.z0 + 1;
    goal.mPos2 = scfa::Rect2i{};
    goal.mLayer = static_cast<ELayer>(0);
    navigator->SetGoal(goal);
  }

  /**
   * Refreshes cached attack-target world position from current `mTarget`,
   * then falls back to owner-unit position when the cached vector is invalid.
   */
  void CUnitAttackTargetTask::UpdatePos()
  {
    if (mTarget.HasTarget()) {
      mTargetPosition = mTarget.GetTargetPosGun(false);
    }

    if (!IsValidVector3f(mTargetPosition)) {
      mTargetPosition = static_cast<moho::CCommandTask*>(this)->mUnit->GetPosition();
    }
  }

  /**
   * Converts one world-space position to owner-footprint cell origin and
   * routes it through `SetPosGoal`.
   */
  void CUnitAttackTargetTask::SetPosGoalFromWorldPosition(
    const moho::math::Vector3f& position
  )
  {
    const SFootprint& footprint = static_cast<moho::CCommandTask*>(this)->mUnit->GetFootprint();

    SOCellPos targetCell{};
    targetCell.x = static_cast<std::int16_t>(std::lrintf(position.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    targetCell.z = static_cast<std::int16_t>(std::lrintf(position.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
    SetPosGoal(targetCell);
  }

  /**
   * Returns true when horizontal distance from owner to target cache is
   * below `distance`.
   */
  bool CUnitAttackTargetTask::IsWithinHorizontalDistance(
    const float distance
  ) const
  {
    const moho::math::Vector3f unitPos = static_cast<const moho::CCommandTask*>(this)->mUnit->GetPosition();

    float deltaX = 0.0f;
    float deltaZ = 0.0f;
    if (mTarget.HasTarget()) {
      const moho::math::Vector3f targetPos = const_cast<moho::CAiTarget&>(mTarget).GetTargetPosGun(false);
      deltaX = unitPos.x - targetPos.x;
      deltaZ = unitPos.z - targetPos.z;
    } else {
      deltaX = unitPos.x - mTargetPosition.x;
      deltaZ = unitPos.z - mTargetPosition.z;
    }

    const float horizontalDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
    return distance > horizontalDistance;
  }

  /**
   * Returns true when formation-lead attacker already has one desired target
   * while this task is still honoring formation updates.
   */
  bool CUnitAttackTargetTask::HasFormationLeadDesiredTarget() const
  {
    if (mIgnoreFormationUpdates == 0u || mFormation == nullptr) {
      return false;
    }

    const Unit* const owner = static_cast<const moho::CCommandTask*>(this)->mUnit;
    if (owner == nullptr) {
      return false;
    }

    Unit* const formationLead = owner->mInfoCache.mFormationLeadRef.GetObjectPtr();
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
   * Refreshes the navigation destination: the formation-adjusted target cell
   * when the task has a formation, otherwise the target entity itself.
   */
  void CUnitAttackTargetTask::RefreshNavigationGoal()
  {
    if (!mTarget.HasTarget()) {
      return;
    }

    if (mFormation != nullptr) {
      SCoordsVec2 targetCoords{};
      const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
      targetCoords.x = targetPosition.x;
      targetCoords.z = targetPosition.z;
      mFormation->SetCoords(targetCoords);

      SOCellPos adjustedPosition{};
      mFormation->GetAdjustedFormationPosition(
        &adjustedPosition, static_cast<moho::CCommandTask*>(this)->mUnit, nullptr
      );
      SetPosGoal(adjustedPosition);
      return;
    }

    // With no formation, an entity target becomes the navigator's destination
    // unit. The raw weak link is read, so a recon blip is handed over as
    // itself.
    if (Entity* const targetEntity = mTarget.targetEntity.GetObjectPtr(); targetEntity != nullptr) {
      if (
        IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator; navigator != nullptr
      ) {
        navigator->SetDestUnit(targetEntity);
      }
    }
  }

  /**
   * Re-enables formation influence on navigator and aborts current move.
   */
  void CUnitAttackTargetTask::AbortNavigation()
  {
    IAiNavigator* const navigator = static_cast<moho::CCommandTask*>(this)->mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    navigator->IgnoreFormation(false);
    navigator->AbortMove();
  }

  /**
   * Refreshes formation/target-driven navigation goals, updates current
   * attack position cache, and applies per-layer targeting movement.
   */
  bool CUnitAttackTargetTask::Update()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;
    if (unit == nullptr) {
      return true;
    }

    CAiAttackerImpl* const attacker = unit->AiAttacker;
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    // Added in our engine implementation: the scripts below can end the order and delete this task.
    const CTaskDestroyWatch watch(*this);

    if (
      unit->IsUnitState(UNITSTATE_Immobile) && blueprint != nullptr && blueprint->AI.NeedUnpack && attacker != nullptr
    ) {
      CAiTarget clearTarget{};
      attacker->SetDesiredTarget(&clearTarget);
      if (IsTaskDestroyed(watch.Flag())) {
        return false;
      }
    }

    if (mFormation != nullptr) {
      if (mHasMobileTarget != 0u) {
        UpdatePos();

        const moho::math::Vector3f targetPosition = mTargetPosition;
        SCoordsVec2 formationCenter{};
        formationCenter.x = targetPosition.x;
        formationCenter.z = targetPosition.z;
        mFormation->SetCoords(formationCenter);
      } else {
        if (!mFormation->Contains(unit, true)) {
          scfa::Warnf(" formation doesn't contain attacking unit! ");
          scfa::Warnf(" -- Unit id = (%d) -- ", unit->id_);
        }

        SOCellPos adjustedPosition{};
        mFormation->GetAdjustedFormationPosition(&adjustedPosition, unit, nullptr);

        const SFootprint& footprint = unit->GetFootprint();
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

      if (mIsGrounded != 0u) {
        if (attacker != nullptr) {
          // Each call reaches CanAttackTarget, whose PickTargetPointAboveWater
          // draws from the sim random stream, so the second call is one more
          // draw (replay 26876279 tick 3653).
          if (attacker->GetTargetWeapon(&mTarget) != nullptr) {
            SCoordsVec2 formationPosition{};
            mFormation->GetFormationPosition(&formationPosition, unit, nullptr);
            if (IsTaskDestroyed(watch.Flag())) {
              return false;
            }

            const moho::math::Vector3f weaponGoalPosition{formationPosition.x, 0.0f, formationPosition.z};
            SetWeaponGoal(weaponGoalPosition, attacker->GetTargetWeapon(&mTarget));
          } else {
            SOCellPos adjustedPosition{};
            mFormation->GetAdjustedFormationPosition(&adjustedPosition, unit, nullptr);
            SetPosGoal(adjustedPosition);
          }
        } else {
          SOCellPos adjustedPosition{};
          mFormation->GetAdjustedFormationPosition(&adjustedPosition, unit, nullptr);
          SetPosGoal(adjustedPosition);
        }
      } else {
        const moho::math::Vector3f targetPosition =
          mTarget.HasTarget() ? mTarget.GetTargetPosGun(false) : mTargetPosition;
        SetPosGoalFromWorldPosition(targetPosition);
      }
    } else {
      UpdatePos();

      if (mIsGrounded != 0u && attacker != nullptr && attacker->GetTargetWeapon(&mTarget) != nullptr) {
        const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
        SetWeaponGoal(targetPosition, attacker->GetTargetWeapon(&mTarget));
        mIsGrounded = 0u;
        return true;
      }

      if (mHasMobileTarget == 0u) {
        const moho::math::Vector3f targetPosition =
          mTarget.HasTarget() ? mTarget.GetTargetPosGun(false) : mTargetPosition;
        SetPosGoalFromWorldPosition(targetPosition);
      } else {
        // Dropping the HasTarget test kept chasing a target the moment it died:
        // `HasTarget` is what reports a dead unit or a retired recon blip, while
        // the weak link stays resolvable for as long as the object lives, so the
        // navigator was re-pointed at a corpse instead of falling back to the
        // last known position.
        //
        // The call also passes the resolved entity straight through. Casting it
        // to `Unit*` here shifted the pointer back by the 8 bytes `Unit`'s
        // `Entity` base sits at, so attacking anything that is not a `Unit` - a
        // recon blip, i.e. anything seen only on radar - linked the weak node
        // into the 4 bytes in front of the blip and then dispatched through
        // whatever those bytes held. That is the T1-bomber-versus-engineer
        // crash: `0x38343031`, the ASCII text "1048", reached as a vtable.
        if (!mTarget.HasTarget()) {
          SetPosGoalFromWorldPosition(mTargetPosition);
        } else if (
          Entity* const destinationEntity = mTarget.targetEntity.GetObjectPtr(); destinationEntity != nullptr
        ) {
          if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
            navigator->SetDestUnit(destinationEntity);
          }
        } else {
          SetPosGoalFromWorldPosition(mTargetPosition);
        }
      }
    }

    mIsGrounded = 0u;
    return true;
  }

  /**
   * Handles attacker-event state transitions for ranged attack-target tasks, updates dispatch-result output lanes where
   * required, and wakes the owner task thread for immediate state-machine execution.
   */
  void CUnitAttackTargetTask::HandleAiAttackerEvent(
    const EAiAttackerEvent event
  )
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    if (commandTask->mTaskState == TASKSTATE_5) {
      return;
    }

    if (mTarget.HasTarget()) {
      switch (std::to_underlying(event)) {
      case 1:
        commandTask->mTaskState = TASKSTATE_Complete;
        break;

      case 2:
      case 4:
        if (commandTask->mUnit->IsMobile()) {
          commandTask->mTaskState = TASKSTATE_Waiting;
        } else {
          *commandTask->mDispatchResult = static_cast<EAiResult>(2);
          commandTask->mTaskState = TASKSTATE_5;
        }
        break;

      case 3:
        if (commandTask->mUnit->IsMobile()) {
          *commandTask->mDispatchResult = static_cast<EAiResult>(2);
          commandTask->mTaskState = TASKSTATE_5;
        } else {
          commandTask->mTaskState = TASKSTATE_Complete;
        }
        break;

      case 5:
        *commandTask->mDispatchResult = static_cast<EAiResult>(2);
        commandTask->mTaskState = TASKSTATE_5;
        break;

      case 6:
        commandTask->mTaskState = TASKSTATE_Waiting;
        break;

      case 7:
        if (commandTask->mUnit->IsMobile()) {
          commandTask->mTaskState = TASKSTATE_Starting;
        } else {
          *commandTask->mDispatchResult = static_cast<EAiResult>(2);
          commandTask->mTaskState = TASKSTATE_5;
        }
        break;

      case 8:
        *commandTask->mDispatchResult = static_cast<EAiResult>(1);
        commandTask->mTaskState = TASKSTATE_5;
        break;

      default:
        break;
      }
    } else {
      commandTask->mTaskState = commandTask->mUnit->IsMobile() ? TASKSTATE_Processing : TASKSTATE_5;
    }

    WakeOwnerThreadForImmediateTick(commandTask);
  }

  /**
   * Synchronizes task target payload from current command lane, refreshes attacker desired-target state for valid
   * command/sim combinations, and wakes owner-thread flow.
   */
  void CUnitAttackTargetTask::HandleCommandEvent(
    const ECommandEvent
  )
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    if (mCommand == nullptr) {
      commandTask->mTaskState = TASKSTATE_5;
      WakeOwnerThreadForImmediateTick(commandTask);
      return;
    }

    // Both gates read a target-entity link slot, not `mSim`.
    //
    // so the task retires only when the command no longer names a live entity
    // AND the task is still holding one - the "my target died" case. Reading
    // `mSim` for the second operand instead made the condition
    // `!hasCommandEntityTarget`, which is permanently true for an attack-GROUND
    // order: every command event retired the task, so dragging such an order to
    // a new spot discarded it outright.
    const auto hasLiveEntity = [](const CAiTarget& target) {
      return target.targetEntity.GetObjectPtr() != nullptr;
    };

    const bool commandHasLiveEntityTarget = hasLiveEntity(mCommand->mTarget);
    const bool taskHeldLiveEntityTarget = hasLiveEntity(mTarget);
    if (!commandHasLiveEntityTarget && taskHeldLiveEntityTarget) {
      commandTask->mTaskState = TASKSTATE_5;
      WakeOwnerThreadForImmediateTick(commandTask);
      return;
    }

    mTarget = mCommand->mTarget;

    const bool newTargetHasLiveEntity = hasLiveEntity(mTarget);

    Unit* const unit = commandTask->mUnit;
    CAiAttackerImpl* const attacker = (unit != nullptr) ? unit->AiAttacker : nullptr;
    if (attacker != nullptr) {
      if (newTargetHasLiveEntity) {
        CAiTarget* const desiredTarget = attacker->GetDesiredTarget();
        if (desiredTarget != nullptr && desiredTarget->HasTarget()) {
          if (!UpdateAttacker(&mTarget)) {
            return;
          }
        }
      } else {
        // Added in our engine implementation: a script of the weapons can end the order and delete this task.
        const CTaskDestroyWatch watch(*this);
        attacker->OnWeaponHaltFire();
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }

        CAiTarget clearTarget{};
        clearTarget.targetType = EAiTargetType::AITARGET_None;
        clearTarget.targetEntity.ClearLinkState();
        clearTarget.targetPoint = -1;
        clearTarget.targetIsMobile = false;
        if (!UpdateAttacker(&clearTarget)) {
          return;
        }
      }
    }

    commandTask->mTaskState = TASKSTATE_Waiting;
    WakeOwnerThreadForImmediateTick(commandTask);
  }

  /**
   * Updates owner attacker desired-target payload and relinks this task into
   * the attacker event-list lane when the entity target changed.
   */
  bool CUnitAttackTargetTask::UpdateAttacker(
    CAiTarget* const desiredTarget
  )
  {
    CAiAttackerImpl* const attacker = static_cast<moho::CCommandTask*>(this)->mUnit->AiAttacker;
    if (attacker == nullptr) {
      return true;
    }

    // 's caller lane calls CAiTarget::HasSameTargetEntity here, and that
    // predicate is false unless BOTH sides resolve a live entity and it is the
    // same one. Open-coding it as a raw pointer comparison made two entity-less
    // targets -- which is exactly what an attack-ground order is -- compare
    // equal, so the task reported "nothing changed" and never handed the target
    // to the attacker. The attacker's desired target stayed AITARGET_None, no
    // CAcquireTargetTask ever assigned the weapon a target, and attack-ground
    // silently did nothing.
    CAiTarget* const currentDesiredTarget = attacker->GetDesiredTarget();
    if (
      desiredTarget != nullptr && currentDesiredTarget != nullptr &&
      desiredTarget->HasSameTargetEntity(*currentDesiredTarget)
    ) {
      attacker->ResetReportingState();
      return true;
    }

    const CTaskDestroyWatch watch(*this);
    attacker->SetDesiredTarget(desiredTarget);
    if (IsTaskDestroyed(watch.Flag())) {
      return false;
    }
    attacker->AddListener(this);
    return true;
  }

  /**
   * Deserializes base command-task state, attack-task pointer lanes, target
   * payload, and boolean state flags.
   */
  void CUnitAttackTargetTask::MemberDeserialize(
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

    archive->ReadPointer(&mWeapon, &ownerRef);
    archive->Read(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, ownerRef);

    bool hasMobileTarget = (mHasMobileTarget != 0u);
    archive->ReadBool(&hasMobileTarget);
    mHasMobileTarget = hasMobileTarget ? 1u : 0u;

    bool ignoreFormationUpdates = (mIgnoreFormationUpdates != 0u);
    archive->ReadBool(&ignoreFormationUpdates);
    mIgnoreFormationUpdates = ignoreFormationUpdates ? 1u : 0u;

    bool grounded = (mIsGrounded != 0u);
    archive->ReadBool(&grounded);
    mIsGrounded = grounded ? 1u : 0u;
  }

  /**
   * Serializes base command-task state, attack-task pointer lanes, target
   * payload, and boolean state flags.
   */
  void CUnitAttackTargetTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    // MemberSerialize only reads through the runtime view below (never
    // writes any of this object's own state) -- const_cast is safe here and
    // avoids touching the pre-existing (already flagged elsewhere as
    // technical debt) CUnitAttackTargetTask/As
    // machinery just to add a const overload.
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

    pointerRef = scfa::MakeRRef<moho::UnitWeapon>(mWeapon);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, ownerRef);
    archive->WriteBool(mHasMobileTarget != 0u);
    archive->WriteBool(mIgnoreFormationUpdates != 0u);
    archive->WriteBool(mIsGrounded != 0u);
  }

  /**
   * Runs one attack-target tick for the task thread.
   */
  int CUnitAttackTargetTask::Execute()
  {
    return TaskTick();
  }

  /**
   * Advances one ranged attack-target task tick through preparation,
   * movement/range management, attack handoff, and final fire gating.
   */
  int CUnitAttackTargetTask::TaskTick()
  {
    CCommandTask* const commandTask = static_cast<CCommandTask*>(this);
    Unit* const unit = commandTask->mUnit;
    if (unit == nullptr) {
      return -1;
    }

    CAiAttackerImpl* const attacker = unit->AiAttacker;
    IAiNavigator* const navigator = unit->AiNavigator;

    UnitWeapon* weapon = mWeapon;
    if (weapon == nullptr && attacker != nullptr) {
      weapon = attacker->GetTargetWeapon(&mTarget);
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const bool autoSurfaceAttackMode = blueprint != nullptr && blueprint->AI.AutoSurfaceToAttack != 0u &&
      blueprint->Physics.MotionType == RULEUMT_SurfacingSub && unit->mVarDat.mLayerMask == LAYER_Sub;

    const bool directFireCategory = unit->IsInCategory("DIRECTFIRE");

    if (!mTarget.HasTarget()) {
      CUnitCommandQueue* const commandQueue = unit->CommandQueue;
      if (commandQueue != nullptr && commandQueue->mCommandVec.size() >= 2u) {
        CUnitCommand* const nextCommand = commandQueue->mCommandVec[1].GetObjectPtr();
        if (nextCommand != nullptr) {
          return -1;
        }
      }
    }

    if (weapon == nullptr && mIgnoreFormationUpdates == 0u && !directFireCategory && !autoSurfaceAttackMode) {
      return -1;
    }

    // Added in our engine implementation: the scripts of a shot can end the order and delete this task, as a unit
    // that explodes by firing does.
    const bool* const destroyed = commandTask->mDestroyFlag;
    switch (commandTask->mTaskState) {
    case TASKSTATE_Preparing: {
      CUnitCommand* const command = mCommand;
      if (command == nullptr) {
        return -1;
      }

      if (command->IsCoordinating() && !command->IsDone()) {
        return 10;
      }

      commandTask->mTaskState = TASKSTATE_Waiting;
      return 0;
    }

    case TASKSTATE_Waiting:
      if (unit->IsMobile()) {
        const bool noTarget = mTarget.NoTarget();
        if (autoSurfaceAttackMode && weapon == nullptr && mTarget.HasTarget() && !noTarget) {
          if (!unit->IsAutoSurfaceMode()) {
            return -1;
          }

          const SOCellPos targetCell = unit->GetFootprint().ToCellPos(unit->GetPosition());
          SAiNavigatorGoal surfaceGoal(targetCell);
          surfaceGoal.mLayer = LAYER_Water;
          if (unit->AiCommandDispatch != nullptr) {
            unit->AiCommandDispatch->SetNewTargetLayer(surfaceGoal);
            if (IsTaskDestroyed(destroyed)) {
              return 0;
            }
          }
        }

        if (Update()) {
          commandTask->mTaskState = TASKSTATE_Processing;
        }
        return 0;
      }

      if (UpdateAttacker(&mTarget)) {
        commandTask->mTaskState = TASKSTATE_Complete;
      }
      return 0;

    case TASKSTATE_Starting:
      if (attacker == nullptr) {
        return -1;
      }

      if (!attacker->IsTooClose(&mTarget)) {
        if (Update()) {
          commandTask->mTaskState = TASKSTATE_Processing;
        }
        return 0;
      }

      {
        const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
        moho::math::Vector3f moveOffset = unit->GetPosition() - targetPosition;
        if (blueprint != nullptr) {
          (void)VecSetLength(&moveOffset, blueprint->AI.GuardScanRadius);
        }

        moho::math::Vector3f movePosition = mTarget.GetTargetPosGun(false) + moveOffset;
        scfa::Rect2f moveSkirt{};
        const bool useWholeMap = (unit->ArmyRef != nullptr) ? unit->ArmyRef->UseWholeMap() : false;
        (void)PrepareMove(0, unit, &movePosition, &moveSkirt, useWholeMap);

        if (navigator != nullptr) {
          const SOCellPos moveCell = unit->GetFootprint().ToCellPos(movePosition);
          navigator->SetGoal(SNavGoal(moveCell));

          if (
            unit->IsUnitState(UNITSTATE_Immobile) && blueprint != nullptr && blueprint->AI.NeedUnpack &&
            attacker != nullptr
          ) {
            CAiTarget clearTarget{};
            attacker->SetDesiredTarget(&clearTarget);
          }
        }
      }
      return 10;

    case TASKSTATE_Processing: {
      if (mFormation != nullptr) {
        Unit* const formationLead = unit->mInfoCache.mFormationLeadRef.GetObjectPtr();
        if (formationLead != unit && mIgnoreFormationUpdates != 0u) {
          if (!HasFormationLeadDesiredTarget()) {
            return 1;
          }

          mFormation = nullptr;
          mIgnoreFormationUpdates = 0u;
          if (navigator != nullptr) {
            navigator->IgnoreFormation(true);
          }

          (void)Update();
          return 1;
        }
      }

      const bool noTarget = mTarget.NoTarget();
      if (!mTarget.HasTarget() || noTarget) {
        if (navigator == nullptr || (attacker != nullptr && attacker->VectorIsWithinAttackRange(&mTargetPosition))) {
          return -1;
        }

        if (navigator->GetStatus() == AINAVSTATUS_Idle) {
          (void)Update();
        }
        return 1;
      }

      const bool targetInWeaponRange =
        attacker != nullptr && attacker->TargetIsWithinWeaponAttackRange(weapon, &mTarget);
      const float engageDistance = (blueprint != nullptr) ? blueprint->Air.EngageDistance : 0.0f;

      if (!targetInWeaponRange && !IsWithinHorizontalDistance(engageDistance)) {
        if (attacker != nullptr && attacker->IsTooClose(&mTarget)) {
          commandTask->mTaskState = TASKSTATE_Starting;
          return 1;
        }

        if (navigator != nullptr && navigator->GetStatus() == AINAVSTATUS_Idle) {
          (void)Update();
          return 1;
        }

        if (mHasMobileTarget != 0u) {
          const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
          const float deltaX = mTargetPosition.x - targetPosition.x;
          const float deltaY = mTargetPosition.y - targetPosition.y;
          const float deltaZ = mTargetPosition.z - targetPosition.z;
          const float distance = std::sqrt(((deltaZ * deltaZ) + (deltaY * deltaY)) + (deltaX * deltaX));
          const float threshold = (blueprint != nullptr && blueprint->Air.CanFly != 0u) ? 2.0f : 10.0f;

          if (distance > threshold) {
            const moho::math::Vector3f candidatePosition = mTarget.GetTargetPosGun(false);
            if (!UnitWontFitAt(candidatePosition, unit)) {
              RefreshNavigationGoal();
              UpdatePos();
            }
          }
        }

        return 1;
      }

      if (attacker == nullptr) {
        if (navigator == nullptr) {
          return -1;
        }

        if (navigator->GetStatus() == AINAVSTATUS_Idle) {
          (void)Update();
        }
        return 1;
      }

      if (!attacker->CanAttackTarget(&mTarget)) {
        return -1;
      }

      mFormation = nullptr;
      mIgnoreFormationUpdates = 0u;
      if (navigator != nullptr) {
        navigator->IgnoreFormation(true);
      }

      if (!UpdateAttacker(&mTarget)) {
        return 1;
      }

      if (mWeapon == nullptr) {
        return -2;
      }

      mWeapon->SetTarget(&mTarget);
      if (!IsTaskDestroyed(destroyed)) {
        commandTask->mTaskState = TASKSTATE_Complete;
      }
      return 1;
    }

    case TASKSTATE_Complete:
      if (blueprint != nullptr && blueprint->Air.CanFly == 0u) {
        AbortNavigation();
      }

      if (blueprint != nullptr && blueprint->AI.AttackAngle > 0.0f && mTarget.HasTarget()) {
        const VTransform& transform = unit->GetTransform();
        const float forwardX =
          ((transform.orient_.w * transform.orient_.y) + (transform.orient_.z * transform.orient_.x)) * 2.0f;
        // Forward-axis z is `1 - (y*y + x*x) * 2` (same column as
        // Entity:GetHeading); z*z + y*y is the X axis' x.
        const float forwardZ =
          1.0f - (((transform.orient_.y * transform.orient_.y) + (transform.orient_.x * transform.orient_.x)) * 2.0f);

        // `NormalizeVectorInto` -- zero only when the length is not positive,
        // where `Vector3f::Normalize` zeroes at 1e-6.
        moho::math::Vector3f toTarget{};
        (void)NormalizeVectorInto(&toTarget, mTarget.GetTargetPosGun(false) - unit->GetPosition());

        // Degrees to radians, to the side of the target. The sign belongs to the factor: a minus after the product
        // would turn a NaN too (platform::Minus).
        const bool rollsForward = ((toTarget.z * forwardX) - (forwardZ * toTarget.x)) > 0.0f;
        const float rollRadians = blueprint->AI.AttackAngle * (rollsForward ? 0.017453292f : -0.017453292f);

        const moho::math::Vector3f rollAxis{0.0f, 1.0f, 0.0f};
        moho::math::Quaternionf rollRotation{};
        (void)EulerRollToQuat(&rollAxis, &rollRotation, rollRadians);

        moho::math::Vector3f facing{};
        (void)MultQuadVec(&facing, &toTarget, &rollRotation);
        if (unit->UnitMotion != nullptr) {
          unit->UnitMotion->SetFacing(facing);
        }
        return 10;
      }

      if (mWeapon == nullptr) {
        return -2;
      }

      if (!mWeapon->RunScriptBool("CanWeaponFire") || IsTaskDestroyed(destroyed)) {
        return 10;
      }

      if (HasEntityMoved(*unit) && unit->IsMobile() && mWeapon->mAimReachable == 0u) {
        if (Update()) {
          commandTask->mTaskState = TASKSTATE_Processing;
        }
        return 1;
      }

      if (mWeapon->mEnabled != 0u && UnitWeapon::CanFire(mWeapon, &mTarget)) {
        mWeapon->Fire();
        if (!IsTaskDestroyed(destroyed)) {
          commandTask->mTaskState = TASKSTATE_5;
        }
        return 10;
      }

      return 1;

    case TASKSTATE_5:
      AbortNavigation();
      return -1;

    default:
      scfa::HandleAssertFailure(kAttackTaskAssertText, kAttackTaskAssertLine, kAttackTaskSourcePath);
      return -1;
    }
  }
} // namespace moho

namespace scfa
{
} // namespace scfa
