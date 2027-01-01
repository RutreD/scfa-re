// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCaptureTask.h"
#include <utility>
#include "legacy/math/X87Math.h"
#include "moho/misc/EconomyRequestRelease.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/render/camera/VTransform.h"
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
  constexpr const char* kOnStartBeingCapturedScript = "OnStartBeingCaptured";
  constexpr const char* kOnStartCaptureScript = "OnStartCapture";
  constexpr const char* kOnFailedBeingCapturedScript = "OnFailedBeingCaptured";
  constexpr const char* kOnFailedCaptureScript = "OnFailedCapture";
  constexpr const char* kOnStopCaptureScript = "OnStopCapture";
  constexpr const char* kOnStopBeingCapturedScript = "OnStopBeingCaptured";
  constexpr const char* kOnCapturedScript = "OnCaptured";
  constexpr const char* kGetCaptureCostsScript = "GetCaptureCosts";
  constexpr const char* kCaptureCostsError = "Could not get valid capture costs from the target";

  [[nodiscard]] moho::Entity* ResolveCaptureTargetEntity(
    const moho::CAiTarget* const commandTarget
  ) noexcept
  {
    if (commandTarget == nullptr) {
      return nullptr;
    }

    return commandTarget->targetEntity.GetObjectPtr();
  }

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState current
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<int>(current) + 1);
  }

  void ReplaceEconomyRequestPointer(
    moho::CEconRequest*& request,
    moho::CEconRequest* const replacement
  )
  {
    DestroyEconomyRequestPointer(request);
    request = replacement;
  }

  [[nodiscard]] moho::CEconRequest* CreateEconomyRequest(
    const moho::SEconValue& requested,
    moho::CEconomy* const economy
  )
  {
    auto* const request = new moho::CEconRequest{};
    request->mRequested = requested;
    request->mGranted.energy = 0.0f;
    request->mGranted.mass = 0.0f;

    if (economy != nullptr) {
      request->mNode.ListLinkBefore(&economy->mConsumptionData);
    }
    return request;
  }

  [[nodiscard]] int MaxFootprintExtent(
    const moho::SFootprint& footprint
  ) noexcept
  {
    return std::max(static_cast<int>(footprint.mSizeX), static_cast<int>(footprint.mSizeZ));
  }

  [[nodiscard]] float HorizontalDistanceToCaptureContact(
    const moho::Unit& unit,
    const moho::Entity& targetEntity
  )
  {
    const auto& unitPosition = unit.GetPosition();
    const auto& targetPosition = targetEntity.GetCurrentPosition();

    const float dx = targetPosition.x - unitPosition.x;
    const float dz = targetPosition.z - unitPosition.z;
    const float rawDistance = std::sqrt((dx * dx) + (dz * dz));

    const int unitExtent = MaxFootprintExtent(unit.GetFootprint());
    const int targetExtent = MaxFootprintExtent(targetEntity.GetFootprint());
    return rawDistance - static_cast<float>(unitExtent) - static_cast<float>(targetExtent);
  }

  [[nodiscard]] bool IsTargetCaptureCapable(
    const moho::Entity* const targetEntity,
    const moho::Unit* const targetUnit
  )
  {
    if (targetEntity == nullptr) {
      return false;
    }

    if (targetUnit == nullptr) {
      return true;
    }

    return std::as_const(*targetUnit).GetAttributes().mCapturable;
  }

} // namespace

namespace moho
{
  /**
   * Initializes capture-task command/listener slices and zeroes capture
   * bookkeeping/economy lanes.
   */
  CUnitCaptureTask::CUnitCaptureTask()
    : CCommandTask()
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetEntity{}
    , mHasStarted(false)
    , mCaptureProgress(0)
    , mCaptureTime(0)
    , mConsumptionData(nullptr)
    , mCaptureRate{0.0f, 0.0f}
  {}

  /**
   * Initializes one capture-task lane from parent dispatch context, binds
   * target/listener ownership links, and seeds owner focus/target blip state.
   */
  CUnitCaptureTask::CUnitCaptureTask(
    CCommandTask* const parentTask,
    Entity* const targetEntity
  )
    : CCommandTask(parentTask)
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetEntity{}
    , mHasStarted(false)
    , mCaptureProgress(0)
    , mCaptureTime(0)
    , mConsumptionData(nullptr)
    , mCaptureRate{0.0f, 0.0f}
  {
    mTargetEntity.ResetFromObject(targetEntity);

    if (mUnit != nullptr) {
      CAiTarget updatedTarget{};
      updatedTarget.UpdateTarget(targetEntity);
      mUnit->FocusEntityRef.ResetFromObject(updatedTarget.GetEntity());
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        // Added in our engine implementation: the script can end the order, which deletes this task while it is made.
        const CTaskDestroyWatch watch(*this);
        mUnit->RunScript(kOnAssignedFocusEntityScript);
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }
      }
      mUnit->NeedSyncGameData = true;

      Entity* const targetBlip = (targetEntity != nullptr) ? targetEntity->IsReconBlip() : nullptr;
      mUnit->TargetBlipEntityRef.ResetFromObject(targetBlip);
      mUnit->NeedSyncGameData = true;
    }

    if (mUnit != nullptr && mUnit->CommandQueue != nullptr) {
      mCommand = mUnit->CommandQueue->GetCurrentCommand();
      if (mCommand != nullptr) {
        mCommand->AddListener(this);
      }
    }
  }

  /**
   * Resolves one capture target from command payload, writes dispatch failure
   * result when absent, and allocates/constructs one capture-task object.
   */
  void CUnitCaptureTask::Create(
    CCommandTask* const parentTask,
    CAiTarget* const commandTarget
  )
  {
    Entity* const targetEntity = ResolveCaptureTargetEntity(commandTarget);
    if (targetEntity == nullptr) {
      if (parentTask != nullptr) {
        parentTask->mLinkResult = static_cast<EAiResult>(2);
      }
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitCaptureTask));
    if (storage == nullptr) {
      return;
    }

    try {
      ::new (storage) CUnitCaptureTask(parentTask, targetEntity);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Runs capture-task state transitions from range/setup through capture-cost
   * budgeting, economy-consumption progress, and final capture callbacks.
   */
  int CUnitCaptureTask::TaskTick()
  {
    // Added in our engine implementation: a script below can end the order, which deletes this task.
    const bool* const destroyed = mDestroyFlag;

    Entity* targetEntity = mTargetEntity.GetObjectPtr();
    Unit* targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
    if (!IsTargetCaptureCapable(targetEntity, targetUnit)) {
      mUnit->RunScriptUnit(kOnStopCaptureScript, mUnit);
      if (!IsTaskDestroyed(destroyed)) {
        *mDispatchResult = static_cast<EAiResult>(1);
      }
      return -1;
    }

    if (
      targetEntity->ArmyRef == nullptr || targetEntity->mVarDat.mLayerMask == LAYER_Air ||
      targetEntity->ArmyRef->GetAllianceWith(mUnit->ArmyRef) == ALLIANCE_Ally
    ) {
      *mDispatchResult = static_cast<EAiResult>(2);
      return -1;
    }

    const float distance = HorizontalDistanceToCaptureContact(*mUnit, *targetEntity);
    // Only the weak target is null-tested before IsUnit /
    // IsUnitState(BeingCaptured) / `dist > 10` -- no motor check.
    if (targetUnit != nullptr && targetUnit->IsUnitState(UNITSTATE_BeingCaptured) && distance > 10.0f) {
      *mDispatchResult = static_cast<EAiResult>(2);
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (distance > 5.0f) {
        moho::math::Vector3f targetPosition = targetEntity->GetCurrentTransform().pos_;
        if (!mUnit->mIsAir) {
          scfa::Rect2f moveSkirt{0.0f, 0.0f, 0.0f, 0.0f};
          if (Unit* const unitTarget = targetEntity->IsUnit(); unitTarget != nullptr) {
            moveSkirt = unitTarget->GetSkirtRect();
          }

          const bool useWholeMap = (mUnit->ArmyRef != nullptr) ? mUnit->ArmyRef->UseWholeMap() : false;
          (void)PrepareMove(1, mUnit, &targetPosition, &moveSkirt, useWholeMap);

          const SCoordsVec2 targetPos2d{targetPosition.x, targetPosition.z};
          scfa::Rect2i reserveRect{};
          (void)COORDS_ToGridRect(&reserveRect, targetPos2d, mUnit->GetFootprint());
          mUnit->ReserveOgridRect(reserveRect);
        }

        const SOCellPos targetCell = mUnit->GetFootprint().ToCellPos(targetPosition);
        if (!NewMoveTask(SNavGoal(targetCell), this, 0, nullptr, 0)) {
          return 0;
        }
      }

      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Waiting: {
      if (distance > 10.0f) {
        *mDispatchResult = static_cast<EAiResult>(2);
        return -1;
      }

      if (ReconBlip* const reconBlip = targetEntity->IsReconBlip(); reconBlip != nullptr) {
        Unit* const creator = reconBlip->GetCreator();
        mTargetEntity.Set(static_cast<Entity*>(creator));
        targetEntity = mTargetEntity.GetObjectPtr();
        targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
      }

      if (targetEntity == nullptr || targetUnit == nullptr || targetUnit->IsDead() || targetUnit->DestroyQueued()) {
        return -1;
      }

      if (mUnit->AiBuilder != nullptr) {
        const VTransform targetTransform = targetEntity->GetBoneWorldTransform(-1);
        mUnit->AiBuilder->BuilderSetAimTarget(targetTransform.pos_);
        if (IsTaskDestroyed(destroyed)) {
          return 0;
        }
      }

      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_Capturing));
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Starting: {
      if (targetEntity == nullptr) {
        return -1;
      }

      scfa::core::FastVector<LuaPlus::LuaObject> captureCostResults;
      LuaPlus::LuaObject arg2{};
      LuaPlus::LuaObject arg3{};
      LuaPlus::LuaObject arg4{};
      LuaPlus::LuaObject arg5{};
      if (
        !mUnit->RunScriptMultiRet(
          kGetCaptureCostsScript, captureCostResults, targetEntity->mLuaObj, arg2, arg3, arg4, arg5
        ) ||
        captureCostResults.size() != 3
      ) {
        scfa::Warnf(kCaptureCostsError);
        return -1;
      }
      if (IsTaskDestroyed(destroyed)) {
        return -1;
      }

      // `cvttss2si((float)mCaptureTime + max(1, t))`.
      mCaptureTime = fa::TruncateToInt(
        static_cast<float>(mCaptureTime) + std::max(1.0f, static_cast<float>(captureCostResults[0].ToNumber() * 10.0))
      );
      float energyCost = captureCostResults[1].ToNumber();
      float massCost = captureCostResults[2].ToNumber();

      // The body runs the `GetCaptureCosts` script on each attached unit, so
      // the compiler cannot hoist that load and neither may we: a script that
      // destroys an attached unit erases it from this very list, and a cached
      // `end()` would then read the slot the erase vacated.
      const fa::vector<Entity*>& attachedEntities = targetEntity->GetAttachedEntities();
      for (Entity* const* cursor = attachedEntities.begin(); cursor != attachedEntities.end(); ++cursor) {
        Entity* const attachedEntity = *cursor;
        Unit* const attachedUnit = (attachedEntity != nullptr) ? attachedEntity->IsUnit() : nullptr;
        if (attachedUnit == nullptr || attachedUnit->IsDead()) {
          continue;
        }

        scfa::core::FastVector<LuaPlus::LuaObject> attachedCaptureCosts;
        LuaPlus::LuaObject attachedArg2{};
        LuaPlus::LuaObject attachedArg3{};
        LuaPlus::LuaObject attachedArg4{};
        LuaPlus::LuaObject attachedArg5{};
        const bool ran = mUnit->RunScriptMultiRet(
          kGetCaptureCostsScript,
          attachedCaptureCosts,
          attachedUnit->mLuaObj,
          attachedArg2,
          attachedArg3,
          attachedArg4,
          attachedArg5
        );
        if (IsTaskDestroyed(destroyed)) {
          return -1;
        }
        if (!ran || attachedCaptureCosts.size() != 3) {
          continue;
        }

        mCaptureTime = fa::TruncateToInt(
          static_cast<float>(mCaptureTime) +
          std::max(1.0f, static_cast<float>(attachedCaptureCosts[0].ToNumber() * 10.0))
        );
        energyCost += attachedCaptureCosts[1].ToNumber();
        massCost += attachedCaptureCosts[2].ToNumber();
      }

      if (energyCost < 0.0f) {
        energyCost = 0.0f;
      }
      if (massCost < 0.0f) {
        massCost = 0.0f;
      }

      const float captureTimeAsFloat = static_cast<float>(mCaptureTime);
      mCaptureRate.energy = energyCost / captureTimeAsFloat;
      mCaptureRate.mass = massCost / captureTimeAsFloat;

      CEconomy* const economyInfo = mUnit->ArmyRef->GetEconomy();
      ReplaceEconomyRequestPointer(mConsumptionData, CreateEconomyRequest(mCaptureRate, economyInfo));

      // Added in our engine implementation: what an earlier task showed is no capture progress.
      if (SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes)) {
        mUnit->mUnitVarDat.mWorkProgress = 0.0f;
      }
      DoCallback(true);
      if (IsTaskDestroyed(destroyed)) {
        return 0;
      }
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Processing: {
      if (
        mConsumptionData->mGranted.energy >= mCaptureRate.energy && mConsumptionData->mGranted.mass >= mCaptureRate.mass
      ) {
        const SEconValue granted = TakeGrantedResourcesAndReset(mConsumptionData);
        mUnit->mUnitVarDat.mResourcesSpent.ENERGY += granted.energy;
        mUnit->mUnitVarDat.mResourcesSpent.MASS += granted.mass;

        targetEntity = mTargetEntity.GetObjectPtr();
        targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
        if (targetUnit != nullptr) {
          // Added in our engine implementation: the scripts show every captor the highest progress of all of them, and
          // what is shown counts, so a captor that joined late doesn't fall back when the first one leaves.
          if (SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes)) {
            const float shown = mUnit->mUnitVarDat.mWorkProgress * static_cast<float>(mCaptureTime);
            mCaptureProgress = std::max(mCaptureProgress, static_cast<int>(shown + 0.5f));
          }
          int captureProgress = mCaptureProgress + targetUnit->CaptorCount;
          if (captureProgress > mCaptureTime) {
            captureProgress = mCaptureTime;
          }
          mCaptureProgress = captureProgress;
          mUnit->mUnitVarDat.mWorkProgress = static_cast<float>(mCaptureProgress) / static_cast<float>(mCaptureTime);
        }
      }

      if (mCaptureProgress < mCaptureTime) {
        return 1;
      }

      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Complete: {
      // The capture is done: the target changes hands also when the first script ends the order.
      Unit* const captor = mUnit;
      const WeakPtr<Entity> captured = mTargetEntity;
      captor->RunScriptWeakEntity(kOnStopCaptureScript, captured);

      targetEntity = captured.GetObjectPtr();
      if (targetEntity != nullptr) {
        targetEntity->RunScriptUnit(kOnStopBeingCapturedScript, captor);
        targetEntity->RunScriptUnit(kOnCapturedScript, captor);
      }

      return -1;
    }

    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 276, __FILE__);
      return 1;
    }
  }

  int CUnitCaptureTask::Execute()
  {
    return TaskTick();
  }

  /**
   * Saves base command-task state plus capture-task command/target/economy
   * ownership lanes and capture progress/rate values.
   */
  void CUnitCaptureTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    archive->WritePointer<moho::CUnitCommand>(mCommand, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mTargetEntity, ownerRef);
    archive->WriteBool(mHasStarted);
    archive->WriteInt(mCaptureProgress);
    archive->WriteInt(mCaptureTime);

    archive->WritePointer<moho::CEconRequest>(mConsumptionData, scfa::TrackedPointerState::Owned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::SEconValue>(), &mCaptureRate, ownerRef);
  }

  /**
   * Loads base command-task state, capture-task command/target/economy ownership lanes, capture progress/rate values,
   * and replaces the owned economy request, unlinking the prior pointer from its intrusive lane.
   */
  void CUnitCaptureTask::MemberDeserialize(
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
    archive->ReadBool(&mHasStarted);
    archive->ReadInt(&mCaptureProgress);
    archive->ReadInt(&mCaptureTime);

    CEconRequest* loadedConsumption = nullptr;
    archive->ReadPointerOwned(&loadedConsumption, &nullOwner);

    CEconRequest* previousConsumption = mConsumptionData;
    mConsumptionData = loadedConsumption;
    DestroyEconomyRequestPointer(previousConsumption);

    archive->Read(scfa::RTypeOf<moho::SEconValue>(), &mCaptureRate, nullOwner);
  }

  /**
   * Unlinks command/listener lanes, clears capture state from owner/target,
   * flushes economy request ownership, and tears down weak-target links.
   */
  CUnitCaptureTask::~CUnitCaptureTask()
  {
    ListUnlink();

    if (mUnit != nullptr) {
      mUnit->FocusEntityRef.ResetFromObject(nullptr);
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        mUnit->RunScript(kOnAssignedFocusEntityScript);
      }
      mUnit->NeedSyncGameData = true;

      mUnit->TargetBlipEntityRef.ResetFromObject(nullptr);
      mUnit->NeedSyncGameData = true;

      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Capturing));
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }

    DoCallback(false);

    if (mUnit != nullptr) {
      if (mUnit->AiBuilder != nullptr) {
        mUnit->AiBuilder->BuilderSetAimTarget(moho::math::Vector3f::Zero());
      }

      mUnit->FreeOgridRect();
    }

    DestroyEconomyRequestPointer(mConsumptionData);
    mTargetEntity.UnlinkFromOwnerChain();
  }

  /**
   * Toggles target capture-state/captor-count bookkeeping and dispatches
   * start/failed capture script callbacks on owner and target lanes.
   */
  void CUnitCaptureTask::DoCallback(
    const bool start
  )
  {
    if (start == mHasStarted) {
      return;
    }

    mHasStarted = start;
    // Added in our engine implementation: the target's script can end the order and delete this task; the captor still
    // hears its own.
    Unit* const captor = mUnit;
    const WeakPtr<Entity> target = mTargetEntity;

    Entity* const targetEntity = mTargetEntity.GetObjectPtr();
    Unit* const targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
    if (start) {
      if (targetUnit == nullptr || mUnit == nullptr) {
        return;
      }

      SIM_SharedWrite(
        targetUnit->mUnitVarDat.mUnitStates, targetUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_BeingCaptured)
      );
      ++targetUnit->CaptorCount;

      targetUnit->RunScriptUnit(kOnStartBeingCapturedScript, captor);
      captor->RunScriptWeakEntity(kOnStartCaptureScript, target);
      return;
    }

    if (targetUnit == nullptr || mUnit == nullptr) {
      return;
    }

    // `mIsDead`, then DestroyQueued.
    if (targetUnit->IsDead() || targetUnit->DestroyQueued()) {
      return;
    }

    targetUnit->DecrementCapturers();
    if (targetUnit->IsUnitState(UNITSTATE_BeingCaptured) && targetUnit->CaptorCount == 0) {
      SIM_SharedWrite(
        targetUnit->mUnitVarDat.mUnitStates, targetUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_BeingCaptured)
      );
    }

    targetUnit->RunScriptUnit(kOnFailedBeingCapturedScript, captor);
    captor->RunScriptWeakEntity(kOnFailedCaptureScript, target);
  }

  /**
   * Refreshes target/focus links from current command payload, resets capture
   * progress/economy lanes, and wakes owner task thread for immediate retick.
   */
  void CUnitCaptureTask::OnEvent(
    ECommandEvent
  )
  {
    const CTaskDestroyWatch watch(*this);
    DoCallback(false);
    if (IsTaskDestroyed(watch.Flag())) {
      return;
    }

    Entity* const commandTargetEntity = mCommand->mTarget.GetEntity();
    Entity* const rawTargetEntity = mCommand->mTarget.targetEntity.GetObjectPtr();
    Entity* const commandTargetBlip = (rawTargetEntity != nullptr) ? rawTargetEntity->IsReconBlip() : nullptr;
    mTargetEntity.Set(commandTargetEntity);

    mUnit->FocusEntityRef.ResetFromObject(commandTargetEntity);
    if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
      mUnit->RunScript(kOnAssignedFocusEntityScript);
      if (IsTaskDestroyed(watch.Flag())) {
        return;
      }
    }
    mUnit->NeedSyncGameData = true;

    mUnit->TargetBlipEntityRef.ResetFromObject(commandTargetBlip);
    mUnit->NeedSyncGameData = true;
    mUnit->mUnitVarDat.mWorkProgress = 0.0f;

    DestroyEconomyRequestPointer(mConsumptionData);
    mCaptureProgress = 0;
    mCaptureTime = 0;
    mTaskState = TASKSTATE_Preparing;
    moho::WakeTaskThreadForImmediateTick(mOwnerThread);
  }
} // namespace moho

namespace moho
{
  struct CUnitCaptureTaskSerializer : scfa::SerSaveLoadHelper<CUnitCaptureTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitCaptureTaskSerializer gCUnitCaptureTaskSerializer;
} // namespace
