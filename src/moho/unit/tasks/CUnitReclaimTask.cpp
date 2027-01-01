// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitReclaimTask.h"
#include <utility>
#include "moho/misc/EconomyRequestRelease.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/entity/Prop.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "platform/NanSign.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  [[nodiscard]]
  bool
  PrepareMove(int moveFlags, Unit* unit, moho::math::Vector3f* inOutPos, scfa::Rect2f* outSkirtRect, bool useWholeMap);
} // namespace moho

namespace
{
  constexpr const char* kOnAssignedFocusEntityScript = "OnAssignedFocusEntity";
  constexpr const char* kReclaimableCategoryName = "RECLAIMABLE";
  constexpr const char* kOnReclaimedScript = "OnReclaimed";
  constexpr const char* kGetReclaimCostsScript = "GetReclaimCosts";
  constexpr const char* kFailedReclaimCostWarning = "Could not get valid reclaim costs from the target";
  constexpr const char* kInvalidReclaimCostWarning = "Reclaim costs from target are invalid";

  constexpr moho::EAiResult kAiResultInvalidTarget = static_cast<moho::EAiResult>(1);
  constexpr moho::EAiResult kAiResultRetryOrRetarget = static_cast<moho::EAiResult>(2);

  constexpr std::uint64_t kUnitStateNoReclaimMask = 0x0000000000008000ull;
  constexpr std::uint64_t kUnitStateReclaimingMask = 0x0000000010000000ull;

  struct ReclaimCostInfo
  {
    float reclaimTime = 1.0f;
    float reclaimEnergy = 0.0f;
    float reclaimMass = 0.0f;
  };

  struct PausedPropReclaimOverride
  {
    bool active = false;
    float savedReclaimRate = 0.0f;
    moho::SEconValue savedReclaimPerSecond{0.0f, 0.0f};
  };

  [[nodiscard]] constexpr moho::ETaskState NextTaskState(
    const moho::ETaskState current
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<int>(current) + 1);
  }

  [[nodiscard]] constexpr int MaxFootprintExtent(
    const moho::SFootprint& footprint
  ) noexcept
  {
    return (footprint.mSizeX >= footprint.mSizeZ) ? static_cast<int>(footprint.mSizeX)
                                                  : static_cast<int>(footprint.mSizeZ);
  }

  [[nodiscard]] moho::SFootprint FallbackReclaimFootprint() noexcept
  {
    moho::SFootprint footprint{};
    footprint.mSizeX = 2;
    footprint.mSizeZ = 2;
    footprint.mOccupancyCaps = static_cast<moho::EOccupancyCaps>(0);
    footprint.mFlags = static_cast<moho::EFootprintFlags>(0);
    footprint.mMaxSlope = 0.0f;
    footprint.mMinWaterDepth = 0.0f;
    footprint.mMaxWaterDepth = 0.0f;
    return footprint;
  }

  [[nodiscard]] bool QueryReclaimCosts(
    moho::Unit* const unit,
    moho::Entity* const targetEntity,
    ReclaimCostInfo& outCosts
  )
  {
    if (unit == nullptr || targetEntity == nullptr) {
      return false;
    }

    scfa::core::FastVector<LuaPlus::LuaObject> reclaimResults;
    LuaPlus::LuaObject arg2{};
    LuaPlus::LuaObject arg3{};
    LuaPlus::LuaObject arg4{};
    LuaPlus::LuaObject arg5{};
    if (
      !unit->RunScriptMultiRet(kGetReclaimCostsScript, reclaimResults, targetEntity->mLuaObj, arg2, arg3, arg4, arg5) ||
      reclaimResults.size() != 3
    ) {
      return false;
    }

    outCosts.reclaimTime = static_cast<float>(reclaimResults[0].ToNumber() * 10.0);
    if (outCosts.reclaimTime < 1.0f) {
      outCosts.reclaimTime = 1.0f;
    }

    outCosts.reclaimEnergy = static_cast<float>(reclaimResults[1].ToNumber());
    outCosts.reclaimMass = static_cast<float>(reclaimResults[2].ToNumber());
    return true;
  }

  [[nodiscard]] moho::CEconomy* ResolveArmyEconomy(
    moho::Unit* const unit
  ) noexcept
  {
    if (unit == nullptr || unit->ArmyRef == nullptr) {
      return nullptr;
    }

    return unit->ArmyRef->GetEconomy();
  }

  void AwardReclaimedResources(
    moho::Unit* const unit,
    const float appliedFractionDelta,
    const float reclaimRate,
    const moho::SEconValue& reclaimPerSecond
  )
  {
    moho::CEconomy* const economy = ResolveArmyEconomy(unit);
    if (economy == nullptr) {
      return;
    }

    const float multiplier = appliedFractionDelta / reclaimRate;
    const float reclaimedEnergy = reclaimPerSecond.energy * multiplier;
    const float reclaimedMass = reclaimPerSecond.mass * multiplier;

    economy->mResources.energy += reclaimedEnergy;
    economy->mResources.mass += reclaimedMass;
    economy->mTotals.mReclaimed.ENERGY += reclaimedEnergy;
    economy->mTotals.mReclaimed.MASS += reclaimedMass;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitReclaimTask::sType = nullptr;

  /**
   * Initializes reclaim-task command/listener base slices and resets task
   * runtime lanes used by reflection allocation paths.
   */
  CUnitReclaimTask::CUnitReclaimTask()
    : CCommandTask()
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetEntity{}
    , mTargetHasNoMotor(false)
    , mTargetPosition{}
    , mHasStarted(false)
    , mConsumptionData(nullptr)
    , mReclaimRate(0.0f)
    , mReclaimPerSecond{}
  {
    mTargetPosition.x = 0.0f;
    mTargetPosition.y = 0.0f;
    mTargetPosition.z = 0.0f;
    mReclaimPerSecond.energy = 0.0f;
    mReclaimPerSecond.mass = 0.0f;
  }

  /**
   * Initializes one reclaim task from dispatch context, target entity, and target position snapshot, then seeds
   * economy/request and command-listener lanes.
   */
  CUnitReclaimTask::CUnitReclaimTask(
    CCommandTask* const parentTask,
    Entity* const targetEntity,
    const moho::math::Vector3f& targetPos
  )
    : CCommandTask(parentTask)
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetEntity{}
    , mTargetHasNoMotor(false)
    , mTargetPosition(targetPos)
    , mHasStarted(false)
    , mConsumptionData(nullptr)
    , mReclaimRate(0.0f)
    , mReclaimPerSecond{}
  {

    mTargetEntity.ResetFromObject(targetEntity);

    mConsumptionData = new CEconRequest{};
    mConsumptionData->mRequested.energy = 0.0f;
    mConsumptionData->mRequested.mass = 0.0f;
    mConsumptionData->mGranted.energy = 0.0f;
    mConsumptionData->mGranted.mass = 0.0f;

    if (mUnit != nullptr && mUnit->ArmyRef != nullptr) {
      if (CEconomy* const economyInfo = mUnit->ArmyRef->GetEconomy(); economyInfo != nullptr) {
        mConsumptionData->mNode.ListLinkBefore(&economyInfo->mConsumptionData);
      }
    }

    mReclaimRate = 0.0f;
    mReclaimPerSecond.energy = 0.0f;
    mReclaimPerSecond.mass = 0.0f;

    if (mUnit != nullptr && mUnit->CommandQueue != nullptr) {
      mCommand = mUnit->CommandQueue->GetCurrentCommand();
    }
    if (mCommand != nullptr) {
      mCommand->AddListener(this);
    }

    if (mUnit != nullptr && mUnit->AiNavigator != nullptr) {
      mUnit->AiNavigator->AbortMove();
    }

    mTargetHasNoMotor = (mTargetEntity.GetObjectPtr() == nullptr);
  }

  /**
   * Unlinks reclaim listeners/requests, clears reclaim/focus runtime state on
   * owner and target units, and tears down task/listener base slices.
   */
  CUnitReclaimTask::~CUnitReclaimTask()
  {
    ListUnlink();

    if (Entity* const targetEntity = mTargetEntity.GetObjectPtr(); targetEntity != nullptr) {
      if (Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
        SIM_SharedWrite(
          targetUnit->mUnitVarDat.mUnitStates, targetUnit->mUnitVarDat.mUnitStates & ~kUnitStateNoReclaimMask
        );
      }
    }

    if (mUnit != nullptr && mUnit->AiBuilder != nullptr) {
      mUnit->AiBuilder->BuilderSetAimTarget(moho::math::Vector3f::Zero());
    }

    SetReclaimScriptActive(false);

    if (mUnit != nullptr) {
      mUnit->FocusEntityRef.ResetFromObject(nullptr);
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        (void)mUnit->RunScript(kOnAssignedFocusEntityScript);
      }
      mUnit->NeedSyncGameData = true;
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateReclaimingMask);
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }

    DestroyEconomyRequestPointer(mConsumptionData);
    mTargetEntity.UnlinkFromOwnerChain();
  }

  /**
   * Refreshes reclaim target from current command payload, rebinds unit focus
   * target, clears per-task progress state, and wakes owner task thread.
   */
  void CUnitReclaimTask::OnEvent(
    ECommandEvent
  )
  {
    const CTaskDestroyWatch watch(*this);
    SetReclaimScriptActive(false);
    if (IsTaskDestroyed(watch.Flag())) {
      return;
    }

    Entity* commandTargetEntity = nullptr;
    if (mCommand != nullptr) {
      commandTargetEntity = mCommand->mTarget.targetEntity.GetObjectPtr();
      mTargetEntity.Set(commandTargetEntity);
      mTargetPosition = mCommand->mTarget.GetTargetPosGun(false);
    } else {
      mTargetEntity.Set(nullptr);
    }

    if (mUnit != nullptr) {
      mUnit->FocusEntityRef.ResetFromObject(commandTargetEntity);
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        (void)mUnit->RunScript(kOnAssignedFocusEntityScript);
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }
      }
      mUnit->NeedSyncGameData = true;
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }

    mTargetHasNoMotor = (commandTargetEntity == nullptr);
    mTaskState = TASKSTATE_Preparing;
    moho::WakeTaskThreadForImmediateTick(mOwnerThread);
  }

  /**
   * Runs reclaim task state transitions: validates target lanes, handles approach/setup, evaluates reclaim costs,
   * applies per-tick reclaim materialization, and credits reclaimed resources to army economy totals.
   */
  int CUnitReclaimTask::TaskTick()
  {
    // Added in our engine implementation: a script below can end the order, which deletes this task.
    Unit* const owner = mUnit;
    const bool* const destroyed = mDestroyFlag;

    Entity* targetEntity = mTargetEntity.GetObjectPtr();
    Unit* targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;

    if (!mTargetHasNoMotor) {
      if (targetUnit != nullptr && targetEntity->IsBeingBuilt() && targetUnit->IsUnitState(UNITSTATE_NoReclaim)) {
        if (mHasStarted) {
          SetReclaimScriptActive(false);
          if (IsTaskDestroyed(destroyed)) {
            return -1;
          }
        }
        *mDispatchResult = kAiResultRetryOrRetarget;
        return -1;
      }

      if (
        targetEntity == nullptr || targetEntity->DestroyQueuedFlag != 0u ||
        (targetUnit != nullptr && !std::as_const(*targetUnit).GetAttributes().mReclaimable)
      ) {
        if (mHasStarted) {
          SetReclaimScriptActive(false);
          if (IsTaskDestroyed(destroyed)) {
            return -1;
          }
        }
        *mDispatchResult = (targetEntity != nullptr) ? kAiResultRetryOrRetarget : kAiResultInvalidTarget;
        return -1;
      }

      if (!targetEntity->IsBeingBuilt() && targetEntity->mVarDat.mLayerMask == LAYER_Air) {
        *mDispatchResult = kAiResultRetryOrRetarget;
        return -1;
      }
    } else if (mUnit != nullptr && mUnit->ArmyRef != nullptr) {
      if (CAiReconDBImpl* const reconDB = mUnit->ArmyRef->GetReconDB(); reconDB != nullptr) {
        if (reconDB->ReconCanDetect(mTargetPosition, RECON_LOSNow) != RECON_None) {
          if (mHasStarted) {
            SetReclaimScriptActive(false);
            if (IsTaskDestroyed(destroyed)) {
              return -1;
            }
          }
          *mDispatchResult = kAiResultRetryOrRetarget;
          return -1;
        }
      }
    }

    targetEntity = mTargetEntity.GetObjectPtr();
    targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;

    const moho::math::Vector3f targetPosition =
      (targetEntity != nullptr) ? targetEntity->GetCurrentPosition() : mTargetPosition;
    const SFootprint targetFootprint =
      (targetEntity != nullptr) ? targetEntity->GetFootprint() : FallbackReclaimFootprint();

    const moho::math::Vector3f& unitPosition = mUnit->GetPosition();
    const float distanceX = unitPosition.x - targetPosition.x;
    const float distanceZ = unitPosition.z - targetPosition.z;
    const float rawDistance = std::sqrt((distanceX * distanceX) + (distanceZ * distanceZ));

    const int unitFootprintExtent = MaxFootprintExtent(mUnit->GetFootprint());
    const int targetFootprintExtent = MaxFootprintExtent(targetFootprint);
    const float contactDistance =
      rawDistance - static_cast<float>(unitFootprintExtent) - static_cast<float>(targetFootprintExtent);

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (targetEntity != nullptr && !targetEntity->IsBeingBuilt()) {
        bool invalidCategory = true;
        if (targetEntity->IsInCategory(kReclaimableCategoryName)) {
          invalidCategory = (targetEntity == static_cast<Entity*>(mUnit));
        }

        if (invalidCategory) {
          *mDispatchResult = kAiResultRetryOrRetarget;
          return -1;
        }
      }

      moho::math::Vector3f moveTargetPosition = targetPosition;
      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      if (contactDistance > blueprint->Economy.MaxBuildDistance || rawDistance < 1.0f) {
        const SCoordsVec2 goalXZ{moveTargetPosition.x, moveTargetPosition.z};
        scfa::Rect2i reserveRect{};
        (void)COORDS_ToGridRect(&reserveRect, goalXZ, targetFootprint);

        const bool useWholeMap = (mUnit->ArmyRef != nullptr) ? mUnit->ArmyRef->UseWholeMap() : false;
        scfa::Rect2f moveSkirt{
          static_cast<float>(reserveRect.x0),
          static_cast<float>(reserveRect.z0),
          static_cast<float>(reserveRect.x1),
          static_cast<float>(reserveRect.z1),
        };
        (void)PrepareMove(1, mUnit, &moveTargetPosition, &moveSkirt, useWholeMap);

        const SOCellPos targetCell = mUnit->GetFootprint().ToCellPos(moveTargetPosition);
        if (!NewMoveTask(SNavGoal(targetCell), this, 0, nullptr, 0)) {
          return 0;
        }
      }

      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Waiting: {
      if (mTargetHasNoMotor) {
        *mDispatchResult = kAiResultRetryOrRetarget;
        return -1;
      }

      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      float maxReclaimDistance = blueprint->Economy.MaxBuildDistance;
      if (mUnit->IsUnitState(UNITSTATE_Patrolling)) {
        maxReclaimDistance = std::max(maxReclaimDistance, blueprint->AI.GuardScanRadius);
      }

      if (contactDistance > maxReclaimDistance) {
        if (mHasStarted) {
          SetReclaimScriptActive(false);
          if (IsTaskDestroyed(destroyed)) {
            return -1;
          }
        }
        *mDispatchResult = kAiResultRetryOrRetarget;
        return -1;
      }

      if (targetEntity != nullptr) {
        if (ReconBlip* const reconBlip = targetEntity->IsReconBlip(); reconBlip != nullptr) {
          Unit* const creator = reconBlip->GetCreator();
          mTargetEntity.Set(static_cast<Entity*>(creator));
          targetEntity = mTargetEntity.GetObjectPtr();
          targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
          if (targetEntity == nullptr) {
            return -1;
          }
        }
      }

      if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr && targetEntity != nullptr) {
        builder->BuilderSetAimTarget(targetEntity->GetCurrentPosition());
        if (IsTaskDestroyed(destroyed)) {
          return 0;
        }
      }

      SetReclaimScriptActive(true);
      if (IsTaskDestroyed(destroyed)) {
        return 0;
      }
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Starting: {
      targetEntity = mTargetEntity.GetObjectPtr();
      targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
      if (targetEntity == nullptr || targetUnit == nullptr || targetEntity->IsBeingBuilt()) {
        mTaskState = NextTaskState(mTaskState);
        return 1;
      }

      if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr && rawDistance > 1.0f) {
        if (!builder->BuilderGetOnTarget()) {
          return 1;
        }
      }

      if (contactDistance > mUnit->GetBlueprint()->Economy.MaxBuildDistance) {
        return -1;
      }

      ReclaimCostInfo reclaimCosts{};
      if (!QueryReclaimCosts(mUnit, targetEntity, reclaimCosts)) {
        scfa::Warnf(kFailedReclaimCostWarning);
        return -1;
      }

      // From here on the step is finished also when a script ends the order.
      SIM_SharedWrite(owner->mUnitVarDat.mUnitStates, owner->mUnitVarDat.mUnitStates | kUnitStateReclaimingMask);
      owner->SetFocusEntity(targetEntity);

      float reclaimHealthDelta = targetEntity->mVarDat.mMaxHealth / reclaimCosts.reclaimTime;
      if (std::as_const(*targetUnit).GetAttributes().regenRate > 0.0f) {
        reclaimHealthDelta += std::as_const(*targetUnit).GetAttributes().regenRate * 0.1f;
      }

      if (targetEntity->mVarDat.mHealth <= reclaimHealthDelta) {
        if (!owner->IsUnitState(UNITSTATE_Guarding) && !owner->IsUnitState(UNITSTATE_AssistingCommander)) {
          targetEntity->RunScriptUnit(kOnReclaimedScript, owner);

          LuaPlus::LuaObject newEntityObject = targetEntity->RunScriptCreateWreckageProp(0.0f);
          targetEntity->Destroy();
          Entity* const wreck = newEntityObject.IsNil() ? nullptr : SCR_FromLua_EntityOpt(newEntityObject);
          if (!IsTaskDestroyed(destroyed)) {
            mTargetEntity.Set(wreck);
          }
          if (!newEntityObject.IsNil()) {
            owner->SetFocusEntity(wreck);
          }

          if (!IsTaskDestroyed(destroyed)) {
            mTaskState = NextTaskState(mTaskState);
          }
        }
      } else {
        targetEntity->AdjustHealth(nullptr, platform::Minus(reclaimHealthDelta));
        if (targetUnit != nullptr) {
          SIM_SharedWrite(
            targetUnit->mUnitVarDat.mUnitStates, targetUnit->mUnitVarDat.mUnitStates | kUnitStateNoReclaimMask
          );
        }
      }

      return 1;
    }

    case TASKSTATE_Processing: {
      if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr && rawDistance > 1.0f) {
        if (!builder->BuilderGetOnTarget()) {
          return 1;
        }
      }

      targetEntity = mTargetEntity.GetObjectPtr();
      if (targetEntity == nullptr) {
        return -1;
      }

      ReclaimCostInfo reclaimCosts{};
      if (!QueryReclaimCosts(mUnit, targetEntity, reclaimCosts)) {
        scfa::Warnf(kFailedReclaimCostWarning);
        return -1;
      }
      // Nothing is reclaimed yet.
      if (IsTaskDestroyed(destroyed)) {
        return -1;
      }

      const float reclaimRate = 1.0f / reclaimCosts.reclaimTime;
      mReclaimRate = platform::Minus(reclaimRate);
      if (reclaimCosts.reclaimEnergy >= 0.0f && reclaimCosts.reclaimMass >= 0.0f) {
        mReclaimPerSecond.energy = std::max(reclaimCosts.reclaimEnergy, 0.0f) * reclaimRate;
        mReclaimPerSecond.mass = std::max(reclaimCosts.reclaimMass, 0.0f) * reclaimRate;

        mTaskState = NextTaskState(mTaskState);
        SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateReclaimingMask);

        const float previousFraction = targetEntity->mVarDat.mFractionComplete;
        const float completionFromHealth = targetEntity->mVarDat.mHealth / targetEntity->mVarDat.mMaxHealth;
        const float clampedCompletion = std::min(completionFromHealth, previousFraction);
        (void)targetEntity->UpdateFractionComplete(clampedCompletion - previousFraction);
        return 1;
      }

      scfa::Warnf(kInvalidReclaimCostWarning);
      targetEntity->RunScriptUnit(kOnReclaimedScript, mUnit);
      return -1;
    }

    case TASKSTATE_Complete: {
      targetEntity = mTargetEntity.GetObjectPtr();
      targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
      if (targetUnit != nullptr && contactDistance > mUnit->GetBlueprint()->Economy.MaxBuildDistance) {
        if (mHasStarted) {
          SetReclaimScriptActive(false);
          if (IsTaskDestroyed(destroyed)) {
            return -1;
          }
        }
        *mDispatchResult = kAiResultRetryOrRetarget;
        return -1;
      }

      SetReclaimScriptActive(true);
      if (IsTaskDestroyed(destroyed)) {
        return 1;
      }

      const float limitingRate = mConsumptionData->LimitingRate();
      float appliedFractionDelta = 0.0f;
      float reclaimWorkProgress = mUnit->mUnitVarDat.mWorkProgress;
      PausedPropReclaimOverride pausedOverride{};
      float reclaimRate = mReclaimRate;
      SEconValue reclaimPerSecond = mReclaimPerSecond;
      if (targetUnit != nullptr) {
        appliedFractionDelta = targetEntity->Materialize(mReclaimRate * limitingRate);

        const float completionFromHealth = targetEntity->mVarDat.mHealth / targetEntity->mVarDat.mMaxHealth;
        const float clampedCompletion = std::min(targetEntity->mVarDat.mFractionComplete, completionFromHealth);
        const float clampedHealth = targetEntity->mVarDat.mMaxHealth * clampedCompletion;
        if (clampedHealth != targetEntity->mVarDat.mHealth) {
          targetEntity->SetHealth(clampedHealth);
        }

        reclaimWorkProgress = 1.0f - targetEntity->mVarDat.mFractionComplete;
      } else if (targetEntity != nullptr) {
        if (Prop* const propTarget = targetEntity->IsProp(); propTarget != nullptr) {
          // With the reclaimer paused it saves the three reclaim rates and writes
          // -1e-8f and two zeros; `pausedOverride` restores them on the only exit of this arm.
          if (mUnit->mUnitVarDat.mIsPaused) {
            pausedOverride.active = true;
            pausedOverride.savedReclaimRate = mReclaimRate;
            pausedOverride.savedReclaimPerSecond = mReclaimPerSecond;
            mReclaimRate = -0.0000000099999999f;
            mReclaimPerSecond.energy = 0.0f;
            mReclaimPerSecond.mass = 0.0f;
            reclaimRate = mReclaimRate;
            reclaimPerSecond = mReclaimPerSecond;
          }

          appliedFractionDelta = propTarget->Materialize(mReclaimRate * limitingRate);
          reclaimWorkProgress = 1.0f - targetEntity->mVarDat.mFractionComplete;
        }
      }

      // What this tick reclaimed is paid also when the target's scripts ended the order.
      owner->mUnitVarDat.mWorkProgress = reclaimWorkProgress;
      AwardReclaimedResources(owner, appliedFractionDelta, reclaimRate, reclaimPerSecond);

      if (pausedOverride.active && !IsTaskDestroyed(destroyed)) {
        mReclaimRate = pausedOverride.savedReclaimRate;
        mReclaimPerSecond = pausedOverride.savedReclaimPerSecond;
        return 1;
      }

      return 1;
    }

    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 427, __FILE__);
      return 1;
    }
  }

  int CUnitReclaimTask::Execute()
  {
    return TaskTick();
  }

  /**
   * Loads base command-task state and reclaim-task payload lanes, then
   * swaps owned economy request pointer ownership from archive state.
   */
  void CUnitReclaimTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), nullOwner);
    archive->ReadPointer(&mCommand, &nullOwner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mTargetEntity, nullOwner);
    archive->ReadBool(&mTargetHasNoMotor);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, nullOwner);
    archive->ReadBool(&mHasStarted);

    CEconRequest* loadedRequest = nullptr;
    archive->ReadPointerOwned(&loadedRequest, &nullOwner);

    CEconRequest* previousRequest = mConsumptionData;
    mConsumptionData = loadedRequest;
    DestroyEconomyRequestPointer(previousRequest);

    archive->ReadFloat(&mReclaimRate);
    archive->Read(scfa::RTypeOf<moho::SEconValue>(), &mReclaimPerSecond, nullOwner);
  }

  /**
   * Saves base command-task state and reclaim-task payload lanes including
   * tracked pointer ownership for command and economy request references.
   */
  void CUnitReclaimTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), nullOwner);

    archive->WritePointer<moho::CUnitCommand>(mCommand, scfa::TrackedPointerState::Unowned, nullOwner);

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mTargetEntity, nullOwner);
    archive->WriteBool(mTargetHasNoMotor);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mTargetPosition, nullOwner);
    archive->WriteBool(mHasStarted);

    archive->WritePointer<moho::CEconRequest>(mConsumptionData, scfa::TrackedPointerState::Owned, nullOwner);

    archive->WriteFloat(mReclaimRate);
    archive->Write(scfa::RTypeOf<moho::SEconValue>(), &mReclaimPerSecond, nullOwner);
  }

  /**
   * Toggles reclaim-script active state and dispatches
   * `OnStartReclaim`/`OnStopReclaim` callbacks when state changes.
   */
  void CUnitReclaimTask::SetReclaimScriptActive(
    const bool active
  )
  {
    if (mHasStarted == active) {
      return;
    }

    mHasStarted = active;
    if (mUnit == nullptr) {
      return;
    }

    mUnit->RunScriptWeakEntity(active ? "OnStartReclaim" : "OnStopReclaim", mTargetEntity);
  }

} // namespace moho

namespace moho
{
} // namespace moho

namespace
{
} // namespace

namespace moho
{
  /**
   * See the declaration.
   */
  void IssueReclaimTask(
    CCommandTask* const parentTask,
    const CAiTarget& target
  )
  {
    Entity* const targetEntity = target.targetEntity.GetObjectPtr();
    if (targetEntity == nullptr) {
      if (parentTask != nullptr) {
        parentTask->mLinkResult = static_cast<EAiResult>(2);
      }
      return;
    }

    const moho::math::Vector3f targetPos = const_cast<CAiTarget&>(target).GetTargetPosGun(false);
    (void)new CUnitReclaimTask(parentTask, targetEntity, targetPos);
  }
} // namespace moho

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CUnitReclaimTask*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CUnitReclaimTask(
    scfa::RRef* const outRef,
    moho::CUnitReclaimTask* const value
  )
  {
    return scfa::WriteDerivedRef(outRef, value);
  }
} // namespace scfa

namespace moho
{
  struct CUnitReclaimTaskSerializer : scfa::SerSaveLoadHelper<CUnitReclaimTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitReclaimTaskSerializer gCUnitReclaimTaskSerializer;
} // namespace
