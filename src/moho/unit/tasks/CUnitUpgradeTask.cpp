// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitUpgradeTask.h"
#include "moho/entity/EntityDb.h"

#include <utility>
#include <cstdint>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/entity/EntityId.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SFootprint.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uint64_t kUpgradeOwnerLowMask = 0x0000000000000040ull;
  constexpr std::uint64_t kUpgradeOwnerHighMask = 0x0000020000000000ull;
  constexpr std::uint64_t kUpgradeTargetHighMask = 0x0000002000000000ull;

  [[nodiscard]] moho::ETaskState AdvanceTaskState(
    const moho::ETaskState current
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<int>(current) + 1);
  }

  [[nodiscard]] bool ReadInstaBuildFlag(
    moho::Sim* const sim
  )
  {
    return sim != nullptr && moho::ReadSimConVar(sim, moho::gSimConVar_ai_InstaBuild);
  }

} // namespace

namespace moho
{
  /**
   * Deserializes upgrade-task runtime state (base command-task lane, target
   * blueprint pointer, build-helper lane, and upgraded-unit weak pointer).
   */
  void CUnitUpgradeTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};
    if (scfa::RType* const commandTaskType = scfa::RTypeOf<CCommandTask>()) {
      archive->Read(commandTaskType, this, ownerRef);
    }

    scfa::RRef blueprintRef{};
    RUnitBlueprint* toBlueprint = const_cast<RUnitBlueprint*>(mToBlueprint);
    archive->ReadPointer(&toBlueprint, &blueprintRef);
    mToBlueprint = toBlueprint;

    if (scfa::RType* const buildHelperType = scfa::RTypeOf<CBuildTaskHelper>()) {
      const scfa::RRef buildHelperRef{};
      archive->Read(buildHelperType, &mBuildHelper, buildHelperRef);
    }

    if (scfa::RType* const weakUnitType = scfa::RTypeOf<WeakPtr<Unit>>()) {
      const scfa::RRef upgradedUnitRef{};
      archive->Read(weakUnitType, &mUpgradedUnit, upgradedUnitRef);
    }
  }

  /**
   * Serializes upgrade-task runtime state (base command-task lane, target
   * blueprint pointer, build-helper lane, and upgraded-unit weak pointer).
   */
  void CUnitUpgradeTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    if (scfa::RType* const commandTaskType = scfa::RTypeOf<CCommandTask>()) {
      archive->Write(commandTaskType, this, ownerRef);
    }

    archive->WritePointer<moho::RUnitBlueprint>(
      const_cast<RUnitBlueprint*>(mToBlueprint), scfa::TrackedPointerState::Unowned, ownerRef
    );

    if (scfa::RType* const buildHelperType = scfa::RTypeOf<CBuildTaskHelper>()) {
      archive->Write(buildHelperType, &mBuildHelper, ownerRef);
    }

    if (scfa::RType* const weakUnitType = scfa::RTypeOf<WeakPtr<Unit>>()) {
      archive->Write(weakUnitType, &mUpgradedUnit, ownerRef);
    }
  }

  CUnitUpgradeTask::CUnitUpgradeTask()
    : CCommandTask()
    , mToBlueprint(nullptr)
    , mBuildHelper()
    , mUpgradedUnit{}
  {}

  CUnitUpgradeTask::CUnitUpgradeTask(
    CCommandTask* const dispatchTask,
    const RUnitBlueprint* const toBlueprint
  )
    : CCommandTask(dispatchTask)
    , mToBlueprint(toBlueprint)
    , mBuildHelper("Upgrade", dispatchTask ? dispatchTask->mUnit : nullptr)
    , mUpgradedUnit{}
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUpgradeOwnerLowMask);
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }
  }

  /**
   * The scalar-deleting wrapper is ordinary C++ `delete` semantics (`~CUnitUpgradeTask(); if (deleteFlag & 1) operator
   * delete(this);`), not modeled as a separate function.
   */
  CUnitUpgradeTask::~CUnitUpgradeTask()
  {
    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    if (mDispatchResult != nullptr) {
      *mDispatchResult = static_cast<EAiResult>(mTaskState == TASKSTATE_Processing ? 1 : 2);
    }

    if (mUnit != nullptr) {
      mUnit->FocusEntityRef.ResetFromObject(nullptr);
      if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
        mUnit->RunScript("OnAssignedFocusEntity");
      }
      mUnit->NeedSyncGameData = true;

      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUpgradeOwnerLowMask);
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUpgradeOwnerHighMask);
#if SCFA_ARCH_64BIT
      SIM_NoteUnitCostState(mUnit); // Added in our engine implementation (sim_SubsetUnitCap)
#endif
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    }

    Unit* const upgradedUnit = mUpgradedUnit.GetObjectPtr();
    if (mTaskState == TASKSTATE_Processing) {
      if (mUnit != nullptr) {
        mUnit->FootprintDown = false;
      }
      if (upgradedUnit != nullptr) {
        SIM_SharedWrite(
          upgradedUnit->mUnitVarDat.mUnitStates, upgradedUnit->mUnitVarDat.mUnitStates & ~kUpgradeTargetHighMask
        );
      }
      mBuildHelper.OnStopBuild(true, nullptr);
    } else {
      if (upgradedUnit != nullptr) {
        // Leaving it to the unit's destructor (run at the next entity purge)
        // cleared those cells after the owner had marked them, so the owner
        // vanished from the grid.
        upgradedUnit->ReleaseOccupyGround();
        upgradedUnit->Destroy();
      }

      if (mUnit != nullptr) {
        mUnit->ExecuteOccupyGround();
      }

      mBuildHelper.OnStopBuild(false, nullptr);
      if (mUnit != nullptr) {
        mUnit->mUnitVarDat.mSelectionInheritorId = static_cast<EntId>(ToRaw(EEntityIdSentinel::Invalid));
      }
    }

    mUpgradedUnit.UnlinkFromOwnerChain();
  }

  int CUnitUpgradeTask::TaskTick()
  {
    // Added in our engine implementation: a script below can end the order, which deletes this task.
    const bool* const destroyed = mDestroyFlag;
    auto finishOrContinueBuild = [this, destroyed]() -> int {
      Unit* const focusUnit = mBuildHelper.mFocus.GetObjectPtr();

      // Under the restricted-upgrade path (notably restricted mex tier-up),
      // this can become a null-vtable dereference and CTD.
      // Fixed behavior: resolve `WeakPtr<Unit>` first and bail out on null.
      // Related: https://github.com/FAForever/FA-Binary-Patches/issues/125
      if (focusUnit == nullptr || focusUnit->IsDead()) {
        mBuildHelper.OnStopBuild(false, destroyed);
        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = TASKSTATE_Preparing;
        }
        return 10;
      }

      if (mBuildHelper.UpdateWorkProgress(destroyed)) {
        mTaskState = AdvanceTaskState(mTaskState);
        return -1;
      }

      return 1;
    };

    switch (mTaskState) {
    case TASKSTATE_Preparing:
      if (
        mUnit != nullptr && mUnit->IsMobile() && mUnit->mVarDat.mCurTransform.pos_ != mUnit->mVarDat.mLastTransform.pos_
      ) {
        if (mUnit->AiNavigator != nullptr) {
          mUnit->AiNavigator->AbortMove();
          return 1;
        }
      }
      mTaskState = AdvanceTaskState(mTaskState);
      break;

    case TASKSTATE_Waiting:
      break;

    case TASKSTATE_Starting:
      return finishOrContinueBuild();

    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 1032, __FILE__);
      return finishOrContinueBuild();
    }

    if (mUnit == nullptr || mUnit->mUnitVarDat.mIsPaused) {
      return 10;
    }

    // The upgraded unit is constructed at the upgrading unit's own position,
    // unshifted.
    //
    // Feeding that shifted vector to the constructor instead spawned every
    // upgrade half its own footprint toward -X/-Z - up and to the left on
    // screen - so the upgrade's placement mesh sat beside the structure it was
    // replacing and read as a second, duplicated building.
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUpgradeOwnerHighMask);
#if SCFA_ARCH_64BIT
    SIM_NoteUnitCostState(mUnit); // Added in our engine implementation (sim_SubsetUnitCap)
#endif

    SUnitConstructionParams params(
      std::to_underlying(mUnit->mVarDat.mLayerMask),
      mUnit->GetPosition(),
      mUnit->ArmyRef,
      mToBlueprint,
      mUnit,
      ReadInstaBuildFlag(mSim)
    );
    // Nothing touches `params` between the ctor (mUseLayerOverride = 0,
    // mFixElevation = layer != 0, mComplete = insta build) and Unit::Unit, so
    // the ctor's own values stand.

    // `operator new` + `Unit::Unit(params)` directly -- no
    // `Sim::CreateUnit` unit-cap gate, so an upgrade always proceeds even when
    // the army is at its cap.
    Unit* const owner = mUnit;
    Unit* const upgradedUnit = new Unit(params);
    if (IsTaskDestroyed(destroyed)) {
      upgradedUnit->ReleaseOccupyGround();
      upgradedUnit->Destroy();
      owner->ExecuteOccupyGround();
      return 10;
    }

    if (const int wait = BeginBuild(*upgradedUnit); wait != 0) {
      return wait;
    }

    return finishOrContinueBuild();
  }

  int CUnitUpgradeTask::BeginBuild(
    Unit& newUnit
  )
  {
    const bool* const destroyed = mDestroyFlag;
    mUpgradedUnit.ResetFromObject(&newUnit);

    mUnit->mUnitVarDat.mSelectionInheritorId = newUnit.id_;
    mUnit->FocusEntityRef.ResetFromObject(&newUnit);
    if (mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
      mUnit->RunScript("OnAssignedFocusEntity");
      if (IsTaskDestroyed(destroyed)) {
        return 10;
      }
    }
    mUnit->NeedSyncGameData = true;

    if (newUnit.mUnitVarDat.mFireState != mUnit->mUnitVarDat.mFireState) {
      newUnit.mUnitVarDat.mFireState = mUnit->mUnitVarDat.mFireState;
      newUnit.mVarDat.mRequestRefreshUI = 1;
    }

    SIM_SharedWrite(newUnit.mUnitVarDat.mUnitStates, newUnit.mUnitVarDat.mUnitStates | kUpgradeTargetHighMask);
    mBuildHelper.SetFocus(&newUnit, destroyed);
    if (IsTaskDestroyed(destroyed)) {
      return 10;
    }
    mTaskState = AdvanceTaskState(mTaskState);
    return 0;
  }

  CUnitUpgradeTask* CUnitUpgradeTask::Create(
    CCommandTask* const dispatchTask,
    const RUnitBlueprint* const toBlueprint
  )
  {
    return new CUnitUpgradeTask(dispatchTask, toBlueprint);
  }

  int CUnitUpgradeTask::Execute()
  {
    return TaskTick();
  }

} // namespace moho

namespace moho
{
  struct CUnitUpgradeTaskSerializer : scfa::SerSaveLoadHelper<CUnitUpgradeTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitUpgradeTaskSerializer gCUnitUpgradeTaskSerializer;
} // namespace
