// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitSacrificeTask.h"

#include <algorithm>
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
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/misc/CEconomyEvent.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  /**
   * Category a still-under-construction recipient's creator must carry before
   * the approach is redirected onto that creator.
   */
  constexpr const char* kFactoryCategoryName = "FACTORY";

  /**
   * Script hooks fired on entering and leaving the paying phase.
   */
  constexpr const char* kOnStartSacrificeScript = "OnStartSacrifice";
  constexpr const char* kOnStopSacrificeScript = "OnStopSacrifice";

  /**
   * Script-side enhancement bookkeeping read/written while the recipient is
   * enhancing.
   */
  constexpr const char* kWorkProgressKey = "WorkProgress";
  constexpr const char* kWorkItemBuildCostMassKey = "WorkItemBuildCostMass";
  constexpr const char* kWorkItemBuildCostEnergyKey = "WorkItemBuildCostEnergy";

  /**
   * scfa assert lane taken when `mTaskState` is outside the three sacrifice
   * phases.
   */
  constexpr const char* kUnreachableStateText = "Entered the supposedly unreachable.";
  constexpr int kUnreachableStateLine = 1896;
  constexpr const char* kAiUnitBuildSourcePath = __FILE__;

  /**
   * Fraction substituted whenever a cost divisor is not positive.
   */
  constexpr float kUnknownCostFraction = 0.5f;
  /**
   * Enhancement progress saturates here.
   */
  constexpr float kCompleteWorkProgress = 1.0f;

  /**
   * Build-range tests measure the gap between footprint edges, so each unit
   * contributes its widest side.
   */
  [[nodiscard]] float FootprintExtent(
    const moho::SFootprint& footprint
  ) noexcept
  {
    return static_cast<float>(std::max(footprint.mSizeX, footprint.mSizeZ));
  }

  /**
   * Share of `value` one unit of `cost` buys.
   */
  [[nodiscard]] float CostFraction(
    const float value,
    const float cost
  ) noexcept
  {
    return (cost > 0.0f) ? (value / cost) : kUnknownCostFraction;
  }

} // namespace

namespace moho
{
  /**
   * Initializes one detached sacrifice-task lane with default listener-link,
   * null current-command pointer, and cleared weak target lane.
   */
  CUnitSacrificeTask::CUnitSacrificeTask()
    : CCommandTask()
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetUnit{}
  {
    mTargetUnit.ClearLinkState();
  }

  /**
   * Initializes one sacrifice-task lane from parent command-task and command
   * payload ownership context.
   */
  CUnitSacrificeTask::CUnitSacrificeTask(
    CCommandTask* const parentTask,
    Unit* const targetUnit
  )
    : CCommandTask(parentTask)
    , Listener<ECommandEvent>()
    , mCommand(nullptr)
    , mTargetUnit{}
  {
    mTargetUnit.ResetFromObject(targetUnit);

    if (mUnit != nullptr && mUnit->CommandQueue != nullptr) {
      mCommand = mUnit->CommandQueue->GetCurrentCommand();
      if (mCommand != nullptr) {
        mCommand->AddListener(this);
      }
    }
  }

  /**
   * Unlinks command/listener lanes, clears repairing-state ownership bits,
   * writes dispatch result state, and tears down weak-target ownership links.
   */
  CUnitSacrificeTask::~CUnitSacrificeTask()
  {
    ListUnlink();

    if (mUnit != nullptr) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Repairing));

      if (mTaskState == TASKSTATE_Waiting) {
        mUnit->FreeOgridRect();
      }

      if (mDispatchResult != nullptr) {
        if (mTaskState == TASKSTATE_Starting) {
          *mDispatchResult = static_cast<EAiResult>(1);
          static_cast<Entity*>(mUnit)->Destroy();
        } else {
          *mDispatchResult = static_cast<EAiResult>(2);
        }
      }
    }

    mTargetUnit.UnlinkFromOwnerChain();
  }

  /**
   * Allocates one sacrifice-task object and forwards constructor arguments
   * into in-place construction.
   */
  CUnitSacrificeTask* CUnitSacrificeTask::Create(
    CCommandTask* const parentTask,
    Unit* const targetUnit
  )
  {
    void* const storage = ::operator new(sizeof(CUnitSacrificeTask));
    if (!storage) {
      return nullptr;
    }

    try {
      return ::new (storage) CUnitSacrificeTask(parentTask, targetUnit);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Refreshes sacrifice target weak-unit ownership from current command target
   * payload, resets task state to preparing, and wakes owner task thread.
   */
  void CUnitSacrificeTask::OnEvent(
    ECommandEvent
  )
  {
    if (mTaskState >= TASKSTATE_Starting) {
      return;
    }

    Unit* commandTargetUnit = nullptr;
    if (mCommand != nullptr) {
      Entity* const commandTargetEntity = mCommand->mTarget.targetEntity.GetObjectPtr();
      commandTargetUnit = (commandTargetEntity != nullptr) ? commandTargetEntity->IsUnit() : nullptr;
    }

    mTargetUnit.Set(commandTargetUnit);
    mTaskState = TASKSTATE_Preparing;
    moho::WakeTaskThreadForImmediateTick(mOwnerThread);
  }

  /**
   * Deserializes sacrifice-task runtime state in binary lane order: command-task
   * base, current command pointer lane, then target weak unit lane.
   */
  void CUnitSacrificeTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->ReadPointer(&mCommand, &ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, ownerRef);
  }

  /**
   * Serializes sacrifice-task runtime state in binary lane order: command-task
   * base, current command raw pointer lane, then target weak unit lane.
   */
  void CUnitSacrificeTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    archive->WritePointer<moho::CUnitCommand>(mCommand, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, ownerRef);
  }

  /**
   * Sacrifice state machine. Return values: -1 abort, 0 reschedule, 10 idle delay. Asm-verified field/dispatch
   */
  int CUnitSacrificeTask::Execute()
  {
    // A recipient that vanished, died, or took to the air can no longer be
    // sacrificed into.
    Unit* const target = mTargetUnit.GetObjectPtr();
    if (target == nullptr || target->mVarDat.mLayerMask == LAYER_Air || target->IsDead()) {
      return -1;
    }

    Unit& owner = *mUnit;

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      // Drop any aim the build arm still holds, then walk to the recipient.
      if (IAiBuilder* const builder = owner.AiBuilder; builder != nullptr) {
        builder->BuilderSetAimTarget(moho::math::Vector3f(0.0f, 0.0f, 0.0f));
      }

      Unit* approachTarget = target;
      if (
        target->IsBeingBuilt() && target->GetCreator() != nullptr &&
        target->GetCreator()->IsInCategory(kFactoryCategoryName)
      ) {
        // Still on the factory pad: stand at the factory, not inside it.
        approachTarget = target->GetCreator();
      } else if (
        target->IsUnitState(UNITSTATE_Upgrading) && target->GetFocusEntity() != nullptr &&
        target->GetFocusEntity()->IsUnit() != nullptr
      ) {
        // An upgrading recipient hands the sacrifice on to the unit it is
        // becoming; that unit is adopted as the task target for good.
        mTargetUnit.Set(target->GetFocusEntity()->IsUnit());
        approachTarget = mTargetUnit.GetObjectPtr();
      }

      // PrepareMove nudges the destination onto a cell the owner may legally
      // occupy, keeping clear of the recipient's skirt.
      moho::math::Vector3f movePos = approachTarget->GetPosition();
      const bool useWholeMap = owner.ArmyRef->UseWholeMap();
      scfa::Rect2f skirtRect = approachTarget->GetSkirtRect();
      (void)owner.PrepareMove(1, &movePos, &skirtRect, useWholeMap);

      // Hold the destination cells so nothing else builds into them while the
      // owner is still walking over.
      const SCoordsVec2 moveCoords{movePos.x, movePos.z};
      scfa::Rect2i reservedRect{};
      (void)COORDS_ToGridRect(&reservedRect, moveCoords, owner.GetFootprint());
      owner.ReserveOgridRect(reservedRect);

      if (NewMoveTask(SNavGoal(owner.GetFootprint().ToCellPos(movePos)), this, 0, nullptr, 0)) {
        mTaskState = TASKSTATE_Waiting;
      }
      return 0;
    }

    case TASKSTATE_Waiting: {
      // Range is measured edge to edge, so both footprints come off the
      // centre-to-centre distance.
      const moho::math::Vector3f& targetPos = target->GetPosition();
      const moho::math::Vector3f& ownerPos = owner.GetPosition();
      const float deltaX = ownerPos.x - targetPos.x;
      const float deltaZ = ownerPos.z - targetPos.z;
      const float gap = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ)) - FootprintExtent(owner.GetFootprint()) -
        FootprintExtent(target->GetFootprint());

      if (gap > owner.GetBlueprint()->Economy.MaxBuildDistance) {
        return -1;
      }

      // A recipient mid-enhancement only has somewhere to put the donation
      // while the enhancement is actually running and drawing resources.
      if (target->IsUnitState(UNITSTATE_Enhancing)) {
        if (target->mUnitVarDat.mIsPaused) {
          return -1;
        }

        const SEconValue& request = target->mConsumptionData->mRequested;
        if (std::max(request.energy, request.mass) <= 0.0f) {
          return -1;
        }
      }

      if (gap > owner.GetBlueprint()->Economy.MaxBuildDistance) {
        return -1;
      }

      mTaskState = TASKSTATE_Starting;
      owner.RunScriptWeakUnit(kOnStartSacrificeScript, mTargetUnit);
      return 10;
    }

    default:
      scfa::HandleAssertFailure(kUnreachableStateText, kUnreachableStateLine, kAiUnitBuildSourcePath);
      [[fallthrough]];

    case TASKSTATE_Starting: {
      // The donation is the owner's own build cost scaled by its sacrifice
      // multipliers.
      const RUnitBlueprintEconomy& ownerEconomy = owner.GetBlueprint()->Economy;
      const float massValue = ownerEconomy.BuildCostMass * ownerEconomy.SacrificeMassMult;
      const float energyValue = ownerEconomy.BuildCostEnergy * ownerEconomy.SacrificeEnergyMult;

      if (target->IsUnitState(UNITSTATE_Enhancing)) {
        // Enhancing recipients bank the donation in the script-side work item
        // rather than in their own construction progress. Whichever resource
        // buys less decides the step, and progress saturates at 1.
        const float progress = target->GetLuaValue(kWorkProgressKey);
        const float massFraction = CostFraction(massValue, target->GetLuaValue(kWorkItemBuildCostMassKey));
        const float energyFraction = CostFraction(energyValue, target->GetLuaValue(kWorkItemBuildCostEnergyKey));

        const float advanced = progress + std::min(massFraction, energyFraction);
        target->SetLuaValue(kWorkProgressKey, std::min(advanced, kCompleteWorkProgress));
      } else {
        // Everything else takes the donation as construction progress, again
        // limited by the scarcer of the two resources.
        const RUnitBlueprintEconomy& targetEconomy = target->GetBlueprint()->Economy;
        const float massFraction = CostFraction(massValue, targetEconomy.BuildCostMass);
        const float energyFraction = CostFraction(energyValue, targetEconomy.BuildCostEnergy);

        const bool* const destroyed = mDestroyFlag;
        (void)target->Materialize(std::min(massFraction, energyFraction));
        // Added in our engine implementation: the finished unit killed this one, and this task is deleted.
        if (destroyed != nullptr && *destroyed) {
          return -1;
        }
      }

      owner.RunScriptWeakUnit(kOnStopSacrificeScript, mTargetUnit);
      return -1;
    }
    }
  }

} // namespace moho

namespace
{

} // namespace

namespace moho
{
  struct CUnitSacrificeTaskSerializer : scfa::SerSaveLoadHelper<CUnitSacrificeTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitSacrificeTaskSerializer gCUnitSacrificeTaskSerializer;
} // namespace
