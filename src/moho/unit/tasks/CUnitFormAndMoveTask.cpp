// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitFormAndMoveTask.h"

#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/SimSharedField.h"

namespace
{

} // namespace

namespace moho
{
  scfa::RType* CUnitFormAndMoveTask::sType = nullptr;

  /**
   * Initializes one detached form-move task with self-linked listener lanes.
   */
  CUnitFormAndMoveTask::CUnitFormAndMoveTask()
    : CCommandTask()
    , Listener<EAiNavigatorEvent>()
    , Listener<EFormationdStatus>()
    , Listener<ECommandEvent>()
    , mFormation(nullptr)
    , mFormationArrivalSatisfied(0)
  {}

  /**
   * Allocates one form-move task when formation and dispatch navigator lanes
   * are valid, then forwards into constructor logic.
   */
  void CUnitFormAndMoveTask::Create(
    CAiFormationInstance* const formation,
    IAiCommandDispatchImpl* const dispatchTask
  )
  {
    if (!formation || !dispatchTask || !dispatchTask->mUnit || !dispatchTask->mUnit->AiNavigator) {
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitFormAndMoveTask));

    (void)new (storage) CUnitFormAndMoveTask(static_cast<CCommandTask*>(dispatchTask), formation);
  }

  /**
   * Initializes one form-move task from dispatch/formation context, seeds
   * the current formation-adjusted navigator goal, and links listener lanes.
   */
  CUnitFormAndMoveTask::CUnitFormAndMoveTask(
    CCommandTask* const dispatchTask,
    CAiFormationInstance* const formation
  )
    : CCommandTask(dispatchTask)
    , Listener<EAiNavigatorEvent>()
    , Listener<EFormationdStatus>()
    , Listener<ECommandEvent>()
    , mFormation(formation)
    , mFormationArrivalSatisfied(0)
  {
    if (!mUnit) {
      return;
    }

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | 0x0000000000000004ull);

    if (CUnitCommandQueue* const queue = mUnit->CommandQueue; queue != nullptr) {
      if (CUnitCommand* const currentCommand = queue->GetCurrentCommand(); currentCommand != nullptr) {
        currentCommand->AddListener(this);
      }
    }

    if (mFormation != nullptr) {
      mFormation->AddListener(this);
    }

    ApplyFormationGoalFromCurrentUnit();
    mTaskState = TASKSTATE_Waiting;

    if (mUnit->IsUnitState(UNITSTATE_Immobile)) {
      if (
        const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
        blueprint != nullptr && blueprint->AI.NeedUnpack && mUnit->AiAttacker != nullptr
      ) {
        CAiTarget stopTarget{};
        stopTarget.targetPoint = -1;
        stopTarget.targetIsMobile = false;
        // Added in our engine implementation: a script of the weapons can end the order, which deletes this task while
        // it is made.
        const CTaskDestroyWatch watch(*this);
        mUnit->AiAttacker->SetDesiredTarget(&stopTarget);
        if (IsTaskDestroyed(watch.Flag())) {
          return;
        }
      }
    }

    mUnit->UpdateSpeedThroughStatus();

    if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
      navigator->AddListener(this);
    }

    if (mOwnerThread != nullptr && !mOwnerThread->mStaged) {
      mOwnerThread->Stage();
    }
  }

  /**
   * Unlinks all listener lanes, aborts navigator movement, clears unit
   * form-move state bit, and tears down command-task ownership.
   */
  CUnitFormAndMoveTask::~CUnitFormAndMoveTask()
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~0x0000000000000004ull);
    }

    if (mUnit != nullptr && mUnit->CommandQueue != nullptr && mUnit->CommandQueue->GetCurrentCommand() != nullptr) {
      Listener<ECommandEvent>::ListUnlink();
    }

    if (mFormation != nullptr) {
      Listener<EFormationdStatus>::ListUnlink();
    }

    if (mUnit != nullptr) {
      if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
        Listener<EAiNavigatorEvent>::ListUnlink();
        navigator->AbortMove();
      }
    }
  }

  /**
   * Returns active-task status when formation lane is valid and the unit has
   * not yet consumed cached formation-speed data.
   */
  int CUnitFormAndMoveTask::Execute()
  {
    if (
      mFormationArrivalSatisfied != 0u || mFormation == nullptr || mUnit == nullptr ||
      mUnit->mInfoCache.mHasFormationSpeedData
    ) {
      return -1;
    }

    return 1;
  }

  /**
   * Deserializes base command-task state, weak formation pointer lane, and
   * the arrival-satisfied flag for one form-move task.
   */
  void CUnitFormAndMoveTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), owner);

    IFormationInstance* formationBase = static_cast<IFormationInstance*>(mFormation);
    archive->ReadPointer(&formationBase, &owner);
    mFormation = static_cast<CAiFormationInstance*>(formationBase);

    bool arrivalSatisfied = (mFormationArrivalSatisfied != 0u);
    archive->ReadBool(&arrivalSatisfied);
    mFormationArrivalSatisfied = arrivalSatisfied ? 1u : 0u;
  }

  /**
   * Serializes base command-task state, weak formation pointer lane, and the
   * arrival-satisfied flag for one form-move task.
   */
  void CUnitFormAndMoveTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(
      scfa::RTypeOf<moho::CCommandTask>(), const_cast<CCommandTask*>(static_cast<const CCommandTask*>(this)), owner
    );

    scfa::RRef formationRef{};
    scfa::RRef_IFormationInstance(&formationRef, mFormation);
    scfa::WriteRawPointer(archive, formationRef, scfa::TrackedPointerState::Unowned, owner);

    archive->WriteBool(mFormationArrivalSatisfied != 0u);
  }

  /**
   * Applies navigator event state transitions and resumes owner thread
   * processing.
   */
  void CUnitFormAndMoveTask::OnEvent(
    const EAiNavigatorEvent event
  )
  {
    // The result goes to the parent's slot through `mDispatchResult`, 2 for
    // Failed/Aborted and 1 for Succeeded, as in CUnitMoveTask.
    if (event == AINAVEVENT_Failed || event == AINAVEVENT_Aborted) {
      *mDispatchResult = static_cast<EAiResult>(2);
    } else if (event == AINAVEVENT_Succeeded) {
      *mDispatchResult = static_cast<EAiResult>(1);
    }

    ResumeOwnerThreadNow();
  }

  /**
   * Re-applies current formation-adjusted navigator goal when command
   * dispatch payload changes.
   */
  void CUnitFormAndMoveTask::OnEvent(
    const ECommandEvent
  )
  {
    ApplyFormationGoalFromCurrentUnit();
  }

  /**
   * Handles formation status transitions by refreshing current formation goal
   * or marking form-move completion when the unit reaches valid formation lane.
   */
  void CUnitFormAndMoveTask::OnEvent(
    const EFormationdStatus status
  )
  {
    if (status == FORMATIONSTATUS_FormationUpdated) {
      ApplyFormationGoalFromCurrentUnit();
      return;
    }

    if (status != FORMATIONSTATUS_FormationAtGoal) {
      return;
    }

    if (mFormation == nullptr || mUnit == nullptr) {
      return;
    }

    if (!mFormation->IsInFormation(mUnit)) {
      return;
    }

    mFormationArrivalSatisfied = 1u;
    ResumeOwnerThreadNow();
  }

  void CUnitFormAndMoveTask::ApplyFormationGoalFromCurrentUnit()
  {
    if (mFormation == nullptr || mUnit == nullptr) {
      return;
    }

    IAiNavigator* const navigator = mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    SOCellPos formationCell{};
    (void)mFormation->GetAdjustedFormationPosition(&formationCell, mUnit, nullptr);
    navigator->SetGoal(SNavGoal(formationCell));
  }

  void CUnitFormAndMoveTask::ResumeOwnerThreadNow()
  {
    if (mOwnerThread == nullptr) {
      return;
    }

    mOwnerThread->SetPendingFrames(0);
    if (mOwnerThread->mStaged) {
      mOwnerThread->Unstage();
    }
  }
} // namespace moho

namespace moho
{
  /**
   * Confirmed empty derived class -- NOT a `using` alias (same nuance as
   * `CEfxTrailEmitterSerializer`, see `Reflection.h`). Both vtables carry the
   * *same* Init() address: `CUnitFormAndMoveTaskSerializer` overrides nothing
   * from the base template.
   *
   * `CUnitFormAndMoveTask::MemberDeserialize(ReadArchive*)`/
   * `MemberSerialize(WriteArchive*) const` are ordinary instance methods
   * matching the template's expected shape exactly, so the base template's
   * generic `Deserialize`/`Serialize` static methods apply unmodified.
   *
   * - The real ctor's tail is a plain `return atexit;` -- the compiler's own
   *   registration for this global's non-trivial destructor, inherited
   *   unchanged from `SerSaveLoadHelper<T>::~SerSaveLoadHelper()` -- so no
   *   destructor is declared here.
   * - (Formerly mis-modeled in this file as a standalone free function
   *   `CUnitFormAndMoveTaskMemberDeserializeThunk`)
   * - (Same correction as above, formerly
   *   `CUnitFormAndMoveTaskMemberSerializeThunk`.)
   */
  class CUnitFormAndMoveTaskSerializer : public scfa::SerSaveLoadHelper<CUnitFormAndMoveTask>
  {};
} // namespace moho

namespace
{
  /**
   * singleton.
   */
  moho::CUnitFormAndMoveTaskSerializer gCUnitFormAndMoveTaskSerializer;
} // namespace

namespace scfa
{

} // namespace scfa
