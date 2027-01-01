// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitRepairTask.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/NavRangeStop.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/math/MathReflection.h"
#include "moho/math/Vector3f.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/render/camera/VTransform.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/math/Vector3.h"
#include "moho/sim/SimSharedField.h"

namespace
{

} // namespace

namespace moho
{
  scfa::RType* CUnitRepairTask::sType = nullptr;

  /**
   * Deserializes repair-task runtime state in binary lane order: command-task
   * base, build-helper lane, command raw pointer, weak target lanes, then flags.
   */
  void CUnitRepairTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->Read(scfa::RTypeOf<moho::CBuildTaskHelper>(), &mBuildHelper, ownerRef);
    archive->ReadPointer(&mCommand, &ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mBuildTargetUnit, ownerRef);
    archive->ReadBool(&mInPosition);
    archive->ReadBool(&mIsSilo);
    archive->ReadBool(&mGuardAssistMode);
    archive->ReadBool(&mInheritingWork);
  }

  /**
   * Serializes repair-task runtime state in binary lane order: command-task
   * base, build-helper lane, command raw pointer, target weak lanes, then flags.
   */
  void CUnitRepairTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);
    archive->Write(scfa::RTypeOf<moho::CBuildTaskHelper>(), &mBuildHelper, ownerRef);

    archive->WritePointer<moho::CUnitCommand>(mCommand, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mBuildTargetUnit, ownerRef);

    archive->WriteBool(mInPosition);
    archive->WriteBool(mIsSilo);
    archive->WriteBool(mGuardAssistMode);
    archive->WriteBool(mInheritingWork);
  }

  /**
   * Builds the repair-task command/listener subobjects, initializes the shared
   * build helper, binds the target weak lane, and primes the repair mode flags.
   */
  CUnitRepairTask::CUnitRepairTask(
    CCommandTask* const parentTask,
    Unit* const targetUnit,
    const bool isSiloBuild
  )
    : CCommandTask(parentTask)
    , Listener<ECommandEvent>()
    , mBuildHelper("Repair", mUnit)
    , mCommand(nullptr)
    , mTargetUnit{}
    , mBuildTargetUnit{}
    , mInPosition(false)
    , mIsSilo(isSiloBuild)
    , mGuardAssistMode(false)
    , mInheritingWork(false)
  {

    if (parentTask != nullptr && parentTask->mUnit != nullptr && parentTask->mUnit->CommandQueue != nullptr) {
      mCommand = parentTask->mUnit->CommandQueue->GetCurrentCommand();
      if (mCommand != nullptr) {
        mCommand->AddListener(this);
      }
    }

    mTargetUnit.ResetFromObject(targetUnit);

    if (mUnit != nullptr) {
      if (
        Unit* const target = mTargetUnit.GetObjectPtr(); target != nullptr && target->IsUnitState(UNITSTATE_Enhancing)
      ) {
        // Added in our engine implementation: the script can end the order, which deletes this task while it is made.
        const CTaskDestroyWatch watch(*this);
        mUnit->RunScriptWeakUnit("InheritWork", mTargetUnit);
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }
        mInheritingWork = true;
      }
    }

    mGuardAssistMode =
      mUnit != nullptr && (mUnit->IsUnitState(UNITSTATE_Guarding) || mUnit->IsUnitState(UNITSTATE_AssistingCommander));
  }

  /**
   * Builds an empty task for the serializer to fill.
   */
  CUnitRepairTask::CUnitRepairTask()
    : CCommandTask()
    , Listener<ECommandEvent>()
    , mBuildHelper()
    , mCommand(nullptr)
    , mTargetUnit{}
    , mBuildTargetUnit{}
    , mInPosition(false)
    , mIsSilo(false)
    , mGuardAssistMode(false)
    , mInheritingWork(false)
  {}

  /**
   * Allocates a repair task's storage through the plain global `operator new`, constructs a repair task in that storage
   * when the allocation succeeded. Note this is the throwing `operator new` with an explicit null check.
   */
  void CUnitRepairTask::Allocate(
    CCommandTask* const parentTask,
    Unit* const targetUnit,
    const bool isSiloBuild
  )
  {
    void* const storage = ::operator new(sizeof(CUnitRepairTask));
    if (storage == nullptr) {
      return;
    }

    ::new (storage) CUnitRepairTask(parentTask, targetUnit, isSiloBuild);
  }

  /**
   * Runs the "ClearWork" unit script, detaches the embedded command-event listener, clears the owner unit's repairing
   * state bit, zeros its work progress and builder aim target.
   */
  CUnitRepairTask::~CUnitRepairTask()
  {
    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    // The result is 1 when the task finished in TASKSTATE_5, otherwise 2.
    *mDispatchResult = static_cast<EAiResult>(mTaskState == TASKSTATE_5 ? 1 : 2);

    // Notify the unit script that the active repair work is being torn down.
    mUnit->RunScript("ClearWork");

    // Detach the embedded command-event listener from whatever broadcaster
    // ring it currently sits in and reset it to a self-linked singleton.
    ListUnlink();

    // Drop the repairing state bit this task owns on the owner unit.
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Repairing));

    // Added in our engine implementation, flow-field pathing: a walk this task started no longer ends at
    // its target's range.
    NAV_ClearBuildRangeStop(*mUnit);

    // Clear the owner unit's cached work-progress and builder aim target.
    mUnit->mUnitVarDat.mWorkProgress = 0.0f;
    if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr) {
      builder->BuilderSetAimTarget(moho::math::Vector3f::Zero());
    }

    // Release the reserved ogrid footprint if we were still preparing and had
    // not yet reached the repair position (TASKSTATE_Waiting == 1).
    if (mTaskState == TASKSTATE_Waiting && !mInPosition) {
      mUnit->FreeOgridRect();
    }

    // Clear the no-reclaim protection bit on the unit we were building/assisting.
    if (Unit* const buildTarget = mBuildTargetUnit.GetObjectPtr(); buildTarget != nullptr) {
      SIM_SharedWrite(
        buildTarget->mUnitVarDat.mUnitStates, buildTarget->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_NoReclaim)
      );
    }

    // Stop the shared build helper (failed == true).
    mBuildHelper.OnStopBuild(true, nullptr);

    // Unlink both weak lanes from their owner chains. WeakPtr<T>'s generic
    // destructor is trivial in our model, so these detaches are explicit.
    mBuildTargetUnit.UnlinkFromOwnerChain();
    mTargetUnit.UnlinkFromOwnerChain();

    // Final explicit Listener sub-object detach (trivially-destructible in our
    // model, so the compiler does not emit it): unlink and reset to singleton.
  }

  namespace
  {
    constexpr int kRepairTaskAssertLine = 1388;
    constexpr char kAiUnitBuildSource[] = __FILE__;

    /**
     * Larger XZ footprint extent of the owner unit (max(mSizeX, mSizeZ)).
     */
    [[nodiscard]] float LargerFootprintExtent(
      const SFootprint& footprint
    ) noexcept
    {
      const std::uint8_t sizeX = footprint.mSizeX;
      const std::uint8_t sizeZ = footprint.mSizeZ;
      return static_cast<float>(sizeX > sizeZ ? sizeX : sizeZ);
    }

    /**
     * Larger skirt extent of the target blueprint (max(SkirtSizeX, SkirtSizeZ)).
     */
    [[nodiscard]] float LargerSkirtExtent(
      const RUnitBlueprint& blueprint
    ) noexcept
    {
      const float skirtX = blueprint.Physics.SkirtSizeX;
      const float skirtZ = blueprint.Physics.SkirtSizeZ;
      return skirtZ > skirtX ? skirtZ : skirtX;
    }

    /**
     * Horizontal (XZ) distance between two world positions, minus the owner's
     * footprint extent and the target blueprint's skirt extent.
     */
    [[nodiscard]] float BuildRangeGap(
      const moho::math::Vector3f& builderPos,
      const moho::math::Vector3f& targetPos,
      const SFootprint& builderFootprint,
      const RUnitBlueprint& targetBlueprint
    ) noexcept
    {
      const float dx = builderPos.x - targetPos.x;
      const float dz = builderPos.z - targetPos.z;
      const float planarDist = std::sqrt(dx * dx + dz * dz);
      return (planarDist - LargerFootprintExtent(builderFootprint)) - LargerSkirtExtent(targetBlueprint);
    }
  } // namespace

  /**
   * Returns whether the target may currently be repaired: false when the target needs refuel (fuel-using blueprint
   * below full fuel) or is a SHIELD whose shielded focus is itself damaged; true otherwise (including no target).
   */
  bool CUnitRepairTask::CanRepair()
  {
    Unit* const target = mTargetUnit.GetObjectPtr();
    if (target == nullptr) {
      return true;
    }

    if (target->GetBlueprint()->Physics.FuelUseTime > 0.0f && target->mUnitVarDat.mFuelRatio < 1.0f) {
      return false;
    }

    if (target->IsInCategory("SHIELD")) {
      if (Entity* const focus = target->FocusEntityRef.GetObjectPtr(); focus != nullptr) {
        if (focus->mVarDat.mMaxHealth > focus->mVarDat.mHealth) {
          return false;
        }
      }
    }

    return true;
  }

  /**
   * Repair/assist build-task state machine; see header.
   */
  int CUnitRepairTask::Execute()
  {
    Unit* target = mTargetUnit.GetObjectPtr();
    if (target == nullptr || target == mUnit) {
      return -1;
    }

    // Fully healed: if nothing else keeps us busy and CanRepair() clears us, stop.
    if (target->mVarDat.mHealth == target->mVarDat.mMaxHealth) {
      if (mGuardAssistMode) {
        if (mTaskState < TASKSTATE_Complete && !mIsSilo && !target->IsUnitState(UNITSTATE_Upgrading) && CanRepair()) {
          return -1;
        }
      } else if ((!target->IsBeingBuilt() || target->mVarDat.mFractionComplete == 1.0f) && CanRepair()) {
        return -1;
      }
    }

    // Added in our engine implementation: the building began its upgrade during the repair. This repair ends, and the
    // guard's next one goes to the upgrade.
    if (mGuardAssistMode && mTaskState > TASKSTATE_Preparing && !mIsSilo && target->IsUnitState(UNITSTATE_Upgrading)) {
      Entity* const upgrade = target->GetFocusEntity();
      if (upgrade != nullptr && upgrade->IsUnit() != nullptr && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
        return -1;
      }
    }

    // Grounded / being-built targets that have not moved this frame are idle;
    // an airborne flyer on the AIR layer cannot be repaired in place.
    if (!target->GetBlueprint()->Air.CanFly || target->IsBeingBuilt()) {
      if (target->mVarDat.mCurTransform.pos_ != target->mVarDat.mLastTransform.pos_) {
        return -1;
      }
    } else if (target->mVarDat.mLayerMask == LAYER_Air) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      // Off-map targets are unreachable unless this army uses the whole map.
      if (!mUnit->ArmyRef->UseWholeMap()) {
        STIMap* const mapData = mUnit->SimulationRef->mMapData;
        if (!mapData->IsWithin(target->GetPosition(), 0.0f, false)) {
          return 1;
        }
      }

      // In guard/assist mode, re-home onto the FACTORY that is building the
      // target, or onto the focus of an upgrading target.
      if (mGuardAssistMode) {
        bool retargetCreator = false;
        if (target->IsBeingBuilt() && target->GetCreator() != nullptr) {
          if (target->GetCreator()->IsInCategory("FACTORY")) {
            retargetCreator = true;
          }
        }

        if (retargetCreator) {
          target = target->GetCreator();
        } else if (target->IsUnitState(UNITSTATE_Upgrading)) {
          if (Entity* const focus = target->GetFocusEntity(); focus != nullptr) {
            if (Unit* const focusUnit = focus->IsUnit(); focusUnit != nullptr) {
              mTargetUnit.ResetFromObject(focusUnit);
              target = mTargetUnit.GetObjectPtr();
            }
          }
        }
      }

      // If not yet in position, reserve the build footprint and, when the site
      // does not fit or the target is out of build range, path into range.
      if (!mInPosition && target != nullptr) {
        const moho::math::Vector3f& builderPos = mUnit->GetPosition();
        const SCoordsVec2 builderCoords{builderPos.x, builderPos.z};
        const bool fits =
          mUnit->GetFootprint().FitsAt(builderCoords, *mUnit->SimulationRef->mOGrid) != static_cast<EOccupancyCaps>(0u);

        const RUnitBlueprint* const targetBlueprint = target->GetBlueprint();
        const float rangeGap =
          BuildRangeGap(mUnit->GetPosition(), target->GetPosition(), mUnit->GetFootprint(), *targetBlueprint);

        if (!fits || rangeGap > mUnit->GetBlueprint()->Economy.MaxBuildDistance) {
          scfa::Rect2f skirt = target->GetSkirtRect();
          skirt.x0 -= 1.0f;
          skirt.z0 -= 1.0f;
          skirt.x1 += 1.0f;
          skirt.z1 += 1.0f;

          const moho::math::Vector3f& targetPos = target->GetPosition();
          moho::math::Vector3f moveTarget{targetPos.x, targetPos.y, targetPos.z};
          const bool useWholeMap = mUnit->ArmyRef->UseWholeMap();
          const bool spread = SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing);
          // Added in our engine implementation, flow-field pathing: the spot is at the edge of build range,
          // nearest this engineer, so a crowd spreads around the target instead of packing the ring next to its
          // skirt.
          const float reach = mUnit->GetBlueprint()->Economy.MaxBuildDistance +
            LargerFootprintExtent(mUnit->GetFootprint()) + LargerSkirtExtent(*targetBlueprint);
          if (
            !spread || (NAV_AssistSpread() & kAssistSpreadOuterSpot) == 0 ||
            !mUnit->PrepareMoveWithinReach(&moveTarget, skirt, reach, useWholeMap)
          ) {
            (void)mUnit->PrepareMove(1, &moveTarget, &skirt, useWholeMap);
          }

          const SCoordsVec2 reserveCoords{moveTarget.x, moveTarget.z};
          scfa::Rect2i reserveRect{};
          COORDS_ToGridRect(&reserveRect, reserveCoords, mUnit->GetFootprint());
          mUnit->ReserveOgridRect(reserveRect);

          const SOCellPos goalCell = mUnit->GetFootprint().ToCellPos(moveTarget);
          if (spread && (NAV_AssistSpread() & kAssistSpreadRangeStop) != 0) {
            // Added in our engine implementation, flow-field pathing (NavRangeStop.h): the walk ends once the
            // engineer can work, so a crowd does not queue for the one spot chosen above.
            NAV_SetBuildRangeStop(*mUnit, *target);
          }
          if (!NewMoveTask(SNavGoal(goalCell), this, 0, nullptr, 0)) {
            return 0;
          }
        }
      }

      mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      return 0;
    }

    case TASKSTATE_Waiting: {
      const bool wasMoving = !mInPosition;
      mTaskState = TASKSTATE_Starting;
      NAV_ClearBuildRangeStop(*mUnit);

      if (wasMoving) {
        mUnit->FreeOgridRect();

        bool retargetCreator = false;
        if (target->IsBeingBuilt() && target->GetCreator() != nullptr) {
          if (target->GetCreator()->IsInCategory("FACTORY")) {
            retargetCreator = true;
          }
        }
        if (retargetCreator) {
          target = target->GetCreator();
        }

        const RUnitBlueprint* const targetBlueprint = target->GetBlueprint();
        const float rangeGap =
          BuildRangeGap(mUnit->GetPosition(), target->GetPosition(), mUnit->GetFootprint(), *targetBlueprint);
        if (rangeGap > mUnit->GetBlueprint()->Economy.MaxBuildDistance) {
          return -1;
        }
      }

      if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
        navigator->AbortMove();
      }

      mBuildTargetUnit.ResetFromObject(mTargetUnit.GetObjectPtr());

      if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr) {
        Unit* const buildTarget = mBuildTargetUnit.GetObjectPtr();
        const VTransform boneTransform = buildTarget->GetBoneWorldTransform(-1);
        const bool* const destroyed = mDestroyFlag;
        builder->BuilderSetAimTarget(boneTransform.pos_);
        // Added in our engine implementation: the script ended the order and deleted this task.
        if (IsTaskDestroyed(destroyed)) {
          return 0;
        }
      }
    }
      [[fallthrough]];

    case TASKSTATE_Starting: {
      if (!mUnit->GetBlueprint()->Economy.NeedToFaceTargetToBuild) {
        mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
        return 0;
      }

      const VTransform& transform = mUnit->GetTransform();
      const VAxes3 axes{transform.orient_};
      // The flattened forward goes through `NormalizeVectorInto` (zero only at
      // length 0), not `moho::math::Vector3f::Normalize`.
      const moho::math::Vector3f flatForward{axes.vZ.x, 0.0f, axes.vZ.z};
      moho::math::Vector3f forward{};
      (void)NormalizeVectorInto(&forward, flatForward);

      const moho::math::Vector3f& builderPos = mUnit->GetPosition();
      const moho::math::Vector3f& targetPos = target->GetPosition();
      moho::math::Vector3f toTarget{targetPos.x - builderPos.x, 0.0f, targetPos.z - builderPos.z};
      (void)toTarget.Normalize();

      const float dot = ((forward.z * toTarget.z) + (forward.y * toTarget.y)) + (forward.x * toTarget.x);
      if (dot > 0.94999999f) {
        mUnit->UnitMotion->SetFacing(moho::math::Vector3f::Zero());
        mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
        return 0;
      }
      mUnit->UnitMotion->SetFacing(toTarget);
      return 1;
    }

    case TASKSTATE_Processing: {
      if (IAiBuilder* const builder = mUnit->AiBuilder; builder != nullptr && !builder->BuilderGetOnTarget()) {
        return 1;
      }
      if (mUnit->mUnitVarDat.mIsPaused) {
        return 10;
      }

      Unit* const owner = mUnit;
      const bool* const destroyed = mDestroyFlag;
      if (Unit* const buildTarget = mBuildTargetUnit.GetObjectPtr(); buildTarget != nullptr) {
        SIM_SharedWrite(
          buildTarget->mUnitVarDat.mUnitStates,
          buildTarget->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_NoReclaim))
        );
        mBuildHelper.SetFocus(buildTarget, destroyed);
      }

      SIM_SharedWrite(
        owner->mUnitVarDat.mUnitStates,
        owner->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_Repairing))
      );
      // Added in our engine implementation: a script refused the repair and ended the order, so this task is deleted.
      // The builder keeps the state: old recordings only play back with it.
      if (IsTaskDestroyed(destroyed)) {
        return 0;
      }
      mBuildHelper.mIsSilo = mIsSilo;
      mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      return 0;
    }

    case TASKSTATE_Complete: {
      // Attached targets skip the range gate (they cannot drift away).
      if (!target->IsUnitState(UNITSTATE_Attached)) {
        const RUnitBlueprint* const targetBlueprint = target->GetBlueprint();
        const float rangeGap =
          BuildRangeGap(mUnit->GetPosition(), target->GetPosition(), mUnit->GetFootprint(), *targetBlueprint);
        if (rangeGap > (mUnit->GetBlueprint()->Economy.MaxBuildDistance * 2.0f)) {
          return -1;
        }
      }

      const bool* const destroyed = mDestroyFlag;
      if (!mBuildHelper.UpdateWorkProgress(destroyed)) {
        // Added in our engine implementation: the finished unit killed this builder, and this task is deleted.
        if (IsTaskDestroyed(destroyed)) {
          return 1;
        }

        // Not finished: keep working. The one exception is an inherited
        // enhancement whose subject has stopped enhancing.
        if (!mInheritingWork) {
          return 1;
        }
        Unit* const buildTarget = mBuildTargetUnit.GetObjectPtr();
        if (buildTarget == nullptr || buildTarget->IsUnitState(UNITSTATE_Enhancing)) {
          return 1;
        }
      }

      mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      return -1;
    }

    default:
      scfa::HandleAssertFailure(
        "invariant broken: Reached the supposably unreachable.", kRepairTaskAssertLine, kAiUnitBuildSource
      );
      return -1;
    }
  }

  /**
   * Cancels the active repair on any command event: clears the build-target's NoReclaim bit, zeros owner work progress,
   * stops the build helper, unlinks the build-target lane, rebinds the target lane from the command's focus unit.
   */
  void CUnitRepairTask::OnEvent(
    ECommandEvent /*event*/
  )
  {
    if (Unit* const buildTarget = mBuildTargetUnit.GetObjectPtr(); buildTarget != nullptr) {
      SIM_SharedWrite(
        buildTarget->mUnitVarDat.mUnitStates,
        buildTarget->mUnitVarDat.mUnitStates & ~(1ull << static_cast<std::uint32_t>(UNITSTATE_NoReclaim))
      );
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
      const CTaskDestroyWatch watch(*this);
      mBuildHelper.OnStopBuild(true, watch.Flag());
      if (IsTaskDestroyed(watch.Flag())) {
        return;
      }
      mBuildTargetUnit.UnlinkFromOwnerChain();
    }

    mTargetUnit.ResetFromObject(mCommand != nullptr ? CUnitCommand::GetTarget(mCommand) : nullptr);
    mInPosition = false;
    mTaskState = TASKSTATE_Preparing;
    TaskResume(false, 0);
  }
} // namespace moho

namespace
{
  /**
   * A `scfa::SerHelperBase` serializer: the inherited `TDatListItem` link
   * pair, then the load/save callbacks.
   */
  class CUnitRepairTaskSerializerHelperNode : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list), then binds the load/save callback fields.
     */
    CUnitRepairTaskSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
     * registers it with `atexit` from the global's dynamic initializer.
     */
    ~CUnitRepairTaskSerializerHelperNode() = default;

    /**
     * Resolves `CUnitRepairTask` RTTI and installs this helper's load/save
     * callbacks into the reflected type descriptor.
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  CUnitRepairTaskSerializerHelperNode gCUnitRepairTaskSerializer;

  /**
   * Reflection load-callback facade for `CUnitRepairTask`. Forwards the reflected object pointer to
   * `CUnitRepairTask::MemberDeserialize`; `version` and the owner-ref lane are unused by the member.
   */
  void DeserializeCUnitRepairTaskSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<moho::CUnitRepairTask*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberDeserialize(archive);
  }

  /**
   * Reflection save-callback facade for `CUnitRepairTask`. Forwards the reflected object pointer to
   * `CUnitRepairTask::MemberSerialize`; `version` and the owner-ref lane are unused by the member.
   */
  void SerializeCUnitRepairTaskSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<const moho::CUnitRepairTask*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberSerialize(archive);
  }

  CUnitRepairTaskSerializerHelperNode::CUnitRepairTaskSerializerHelperNode()
    : mSerLoadFunc(&DeserializeCUnitRepairTaskSerializerCallback)
    , mSerSaveFunc(&SerializeCUnitRepairTaskSerializerCallback)
  {}

  void CUnitRepairTaskSerializerHelperNode::Init()
  {
    scfa::RType* const type = scfa::RTypeOf<moho::CUnitRepairTask>();
    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mSerLoadFunc;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSerSaveFunc;
  }
} // namespace
