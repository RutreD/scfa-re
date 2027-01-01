// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiTransport.h"
#include "moho/unit/tasks/CFactoryBuildTask.h"

#include <cstddef>
#include <cstdlib>
#include <typeinfo>
#include <new>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/command/SSTITarget.h"
#include "moho/entity/Entity.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitCommandWeakPtrReflection.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimSharedField.h"

namespace
{

  constexpr std::uint64_t kUnitStateBuildingMask = (1ull << static_cast<std::uint32_t>(moho::UNITSTATE_Building));
  constexpr std::uint64_t kUnitStateBusyMask = (1ull << static_cast<std::uint32_t>(moho::UNITSTATE_Busy));

} // namespace

namespace moho
{
  /**
   * Initializes one detached factory-build task with empty dispatch, blueprint,
   * helper, rally-point, and command lanes.
   */
  CFactoryBuildTask::CFactoryBuildTask()
    : CCommandTask()
    , mDispatch(nullptr)
    , mBlueprint(nullptr)
    , mBuildHelper()
    , mRallyPointUnit{}
    , mBuildCount(0)
    , mHasCommand(false)
    , mCommand{}
  {}

  /**
   * Initializes one dispatch-bound factory build task, linking blueprint,
   * rally point unit weak pointer, and originating command weak pointer.
   */
  CFactoryBuildTask::CFactoryBuildTask(
    CCommandTask* const dispatchTask,
    const RUnitBlueprint* const blueprint,
    CUnitCommand* const command,
    Unit* const rallyPointUnit
  )
    : CCommandTask(dispatchTask)
    , mDispatch(dispatchTask)
    , mBlueprint(blueprint)
    , mBuildHelper("FactoryBuild", dispatchTask ? dispatchTask->mUnit : nullptr)
    , mRallyPointUnit(rallyPointUnit)
    , mBuildCount(0)
    , mHasCommand(false)
    , mCommand(command)
  {
    // If the command object exists (non-null, non-sentinel), mark that we have one.
    if (mCommand.GetObjectPtr() != nullptr) {
      mHasCommand = true;
    }
  }

  /**
   * Clears owner build/busy unit-state bits, resets work progress, dispatches
   * build stop + result lanes, and unlinks both weak-pointer member lanes.
   */
  CFactoryBuildTask::~CFactoryBuildTask()
  {
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(kUnitStateBuildingMask | kUnitStateBusyMask)
    );
    mUnit->mUnitVarDat.mWorkProgress = 0.0f;

    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    if (mTaskState == TASKSTATE_Complete) {
      *mDispatchResult = static_cast<EAiResult>(1);
      mBuildHelper.OnStopBuild(true, nullptr);
    } else {
      *mDispatchResult = static_cast<EAiResult>(2);
      mBuildHelper.OnStopBuild(false, nullptr);
    }

    mCommand.UnlinkFromOwnerChain();
    mRallyPointUnit.UnlinkFromOwnerChain();
  }

  /**
   * Deserializes factory-build task state in binary lane order: base command task, dispatch pointer lane, blueprint
   * pointer lane, build helper lane, rally weak lane, build count, command-present flag, then command weak lane.
   */
  void CFactoryBuildTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);

    archive->ReadPointer(&mDispatch, &ownerRef);

    RUnitBlueprint* blueprint = nullptr;
    archive->ReadPointer(&blueprint, &ownerRef);
    mBlueprint = blueprint;

    archive->Read(scfa::RTypeOf<moho::CBuildTaskHelper>(), &mBuildHelper, ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mRallyPointUnit, ownerRef);
    archive->ReadInt(&mBuildCount);
    archive->ReadBool(&mHasCommand);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::CUnitCommand>>(), &mCommand, ownerRef);
  }

  /**
   * Serializes factory-build task state in binary lane order: base command task, dispatch pointer lane, blueprint
   * pointer lane, build helper lane, rally weak lane, build count, command-present flag, then command weak lane.
   */
  void CFactoryBuildTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchRef{};
    (void)scfa::RRef_CCommandTask(&dispatchRef, mDispatch);
    scfa::WriteRawPointer(archive, dispatchRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->WritePointer<moho::RUnitBlueprint>(
      const_cast<RUnitBlueprint*>(mBlueprint), scfa::TrackedPointerState::Unowned, ownerRef
    );

    archive->Write(scfa::RTypeOf<moho::CBuildTaskHelper>(), &mBuildHelper, ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mRallyPointUnit, ownerRef);
    archive->WriteInt(mBuildCount);
    archive->WriteBool(mHasCommand);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::CUnitCommand>>(), &mCommand, ownerRef);
  }

  /**
   * Allocates one CFactoryBuildTask and runs the dispatch-bound constructor in place, returning the
   * constructed task (or nullptr when the allocation fails).
   */
  CFactoryBuildTask* CFactoryBuildTask::Create(
    CCommandTask* const dispatchTask,
    const RUnitBlueprint* const blueprint,
    CUnitCommand* const command,
    Unit* const rallyPointUnit
  )
  {
    auto* const result = static_cast<CFactoryBuildTask*>(::operator new(sizeof(CFactoryBuildTask)));
    if (result == nullptr) {
      return nullptr;
    }
    return new (result) CFactoryBuildTask(dispatchTask, blueprint, command, rallyPointUnit);
  }

  namespace
  {
    /**
     * Copies the factory builder's command queue into `commands` (replaced by
     * the rally-point unit's builder queue when present).
     */
    void SnapshotFactoryCommandQueue(
      Unit* const factoryUnit,
      Unit* const rallyUnit,
      fa::vector<WeakPtr<CUnitCommand>>& commands
    )
    {
      // `fa::vector<WeakPtr<CUnitCommand>>`'s copy and, between the two copies.
      commands = factoryUnit->AiBuilder->BuilderGetFactoryCommandQueue();
      if (rallyUnit != nullptr && rallyUnit->AiBuilder != nullptr) {
        commands = rallyUnit->AiBuilder->BuilderGetFactoryCommandQueue();
      }
    }
  } // namespace

  /**
   * Re-queues the factory's pending builder commands onto the newly built unit, dropping TransportLoadUnits commands
   * when the built unit is AIR or NAVAL. No leading-Move suppression (the no-transport-guard path).
   */
  static void InheritQueuedCommandsTo(
    Unit* const factoryUnit,
    Unit* const rallyUnit,
    Entity* const builtUnit
  )
  {
    if (factoryUnit->AiBuilder == nullptr || factoryUnit->IsMobile()) {
      return;
    }

    fa::vector<WeakPtr<CUnitCommand>> commands{};
    SnapshotFactoryCommandQueue(factoryUnit, rallyUnit, commands);

    for (const WeakPtr<CUnitCommand>& commandLink : commands) {
      CUnitCommand* const command = commandLink.GetObjectPtr();
      if (command == nullptr) {
        continue;
      }
      if (
        command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits &&
        (builtUnit->IsInCategory("AIR") || builtUnit->IsInCategory("NAVAL"))
      ) {
        continue;
      }
      static_cast<Unit*>(builtUnit)->CommandQueue->AddCommandToQueue(command);
    }
  }

  /**
   * As InheritQueuedCommandsTo, but suppresses the leading run of Move commands (until the first non-Move command is
   * queued) so a transport-loaded unit does not drive off before loading.
   */
  static void InheritCommandsTo(
    Unit* const factoryUnit,
    Unit* const rallyUnit,
    Unit* const builtUnit
  )
  {
    if (factoryUnit->AiBuilder == nullptr || factoryUnit->IsMobile()) {
      return;
    }

    fa::vector<WeakPtr<CUnitCommand>> commands{};
    SnapshotFactoryCommandQueue(factoryUnit, rallyUnit, commands);

    bool suppressLeadingMove = true;
    for (const WeakPtr<CUnitCommand>& commandLink : commands) {
      CUnitCommand* const command = commandLink.GetObjectPtr();
      if (command == nullptr) {
        continue;
      }
      if (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits) {
        if (builtUnit->IsInCategory("AIR") || builtUnit->IsInCategory("NAVAL")) {
          continue;
        }
      }
      if (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Move && suppressLeadingMove) {
        continue;
      }
      suppressLeadingMove = false;
      builtUnit->CommandQueue->AddCommandToQueue(command);
    }
  }

  /**
   * Factory build-task state machine: prepares/spawns the target unit (shuffling blockers via SIM_TryToBuild when the
   * site is occupied), advances work progress.
   */
  int CFactoryBuildTask::Execute()
  {
    // Added in our engine implementation: a script below can end the order, which deletes this task.
    Unit* const factory = mUnit;
    const bool* const destroyed = mDestroyFlag;

    if (mHasCommand && mCommand.GetObjectPtr() == nullptr) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (!mUnit->CanBuild(mBlueprint)) {
        return -1;
      }
      if (!mUnit->CanStartBuilding(mBlueprint->Economy.BuildCostEnergy, mBlueprint->Economy.BuildCostMass)) {
        return 1;
      }
      if (mUnit->mUnitVarDat.mIsPaused) {
        return 10;
      }

      const moho::math::Vector3f& factoryPos = mUnit->GetPosition();
      const SCoordsVec2 factoryCoords{factoryPos.x, factoryPos.z};
      scfa::Rect2i footprintRect = mUnit->GetBlueprint()->GetFootprintRect(factoryCoords);

      if (!Sim::LocationIsFree(mSim, mUnit, &footprintRect, 1)) {
        SIM_TryToBuild(mSim, mUnit->ArmyRef, &footprintRect, 1);
        return 50;
      }

      const std::int32_t layerArg = mBlueprint->Air.CanFly;
      const bool instaBuild = ReadSimConVar(mSim, moho::gSimConVar_ai_InstaBuild);

      const moho::math::Vector3f& spawnPos = mUnit->GetPosition();
      SUnitConstructionParams params(layerArg, spawnPos, mUnit->ArmyRef, mBlueprint, mUnit, instaBuild);

      Unit* const newUnit = mSim->CreateUnitForScript(params, true);
      if (newUnit == nullptr) {
        return 10;
      }
      // Added in our engine implementation: the new unit's own script ended the order. It goes as one whose build is
      // cancelled goes, or it would stay on the factory.
      if (IsTaskDestroyed(destroyed)) {
        if (!newUnit->DestroyQueued()) {
          newUnit->RunScript("OnFailedToBeBuilt");
        }
        return 10;
      }

      if (const int wait = BeginBuild(*newUnit); wait != 0) {
        return wait;
      }
    }
      [[fallthrough]];

    case TASKSTATE_Waiting: {
      if (!mBuildHelper.IsGood()) {
        mBuildHelper.OnStopBuild(false, destroyed);
        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = TASKSTATE_Preparing;
        }
        return 10;
      }
      if (!mBuildHelper.UpdateWorkProgress(destroyed)) {
        return 1;
      }

      Unit* const newUnit = mBuildHelper.mFocus.GetObjectPtr();
      const WeakPtr<Unit> rallyPointUnit = mRallyPointUnit;
      mBuildHelper.OnStopBuild(true, destroyed);
      SIM_SharedWrite(
        factory->mUnitVarDat.mUnitStates,
        factory->mUnitVarDat.mUnitStates & ~(1ull << static_cast<std::uint32_t>(UNITSTATE_Building))
      );
      // Waiting -> Starting, the step the finished unit earns. Without it the
      // next tick re-enters Waiting with a build helper whose focus has just
      // been released, `IsGood()` answers false, and the case below resets to
      // Preparing -- so the factory builds the head command again, forever,
      // and never reaches Complete for the destructor to report success with.
      // The finished unit gets the factory's orders below also when a script ended the factory's own.
      if (!IsTaskDestroyed(destroyed)) {
        mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      }
      Unit* const rallyUnit = rallyPointUnit.GetObjectPtr();

      // Added in our engine implementation: a unit the script has just stored in a carrier takes no rally orders.
      if (SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && newUnit != nullptr) {
        const Unit* const carrier = newUnit->GetTransportedBy();
        if (
          carrier != nullptr && carrier->AiTransport != nullptr && carrier->AiTransport->TransportIsStoredUnit(newUnit)
        ) {
          return 0;
        }
      }

      Unit* const terminalGuarded = LastGuardedUnit(factory);

      // Select a TRANSPORTATION guard that is ferrying, preferring one that is
      // not currently moving; stop at the first stationary transport.
      Unit* selectedTransport = nullptr;
      for (Entity* const entry : terminalGuarded->GuardedByList.mVec) {
        if (entry == nullptr) {
          continue;
        }
        Unit* const guardUnit = static_cast<Unit*>(entry);
        if (guardUnit == nullptr) {
          continue;
        }
        if (!guardUnit->IsInCategory("TRANSPORTATION") || !guardUnit->IsUnitState(UNITSTATE_Ferrying)) {
          continue;
        }
        if (selectedTransport == nullptr || !guardUnit->IsUnitState(UNITSTATE_Moving)) {
          selectedTransport = guardUnit;
        }
        if (!selectedTransport->IsUnitState(UNITSTATE_Moving)) {
          break;
        }
      }

      // The selected transport is only null-tested. The load order goes to the
      // freshly built unit targeting the end of the guard chain (UpdateTarget).
      if (selectedTransport != nullptr) {
        EntitySetTemplate<Unit> dispatchSet{};
        (void)dispatchSet.Add(newUnit);

        CAiTarget aiTarget{};
        aiTarget.UpdateTarget(terminalGuarded);
        SSTITarget encodedTarget{};
        aiTarget.EncodeToSSTITarget(encodedTarget);

        SSTICommandIssueData issueData(EUnitCommandType::UNITCOMMAND_TransportLoadUnits);
        issueData.mTarget = encodedTarget;

        (void)IssueCommandToSelectedUnits(factory->SimulationRef, dispatchSet, issueData, false);
        InheritCommandsTo(factory, rallyUnit, newUnit);
      } else {
        InheritQueuedCommandsTo(factory, rallyUnit, newUnit);
      }
      return 0;
    }

    case TASKSTATE_Starting:
      if (mLinkResult == static_cast<EAiResult>(2)) {
        mTaskState = TASKSTATE_Preparing;
        return 0;
      }
      mUnit->mUnitVarDat.mWorkProgress = 0.0f;
      mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      return 1;

    case TASKSTATE_Processing:
      if (mUnit->IsUnitState(UNITSTATE_Busy)) {
        return 10;
      }
      mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
      return -1;

    default:
      scfa::HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 1713, __FILE__);
      return -1;
    }
  }

  int CFactoryBuildTask::BeginBuild(
    Unit& newUnit
  )
  {
    Unit* const factory = mUnit;
    const bool* const destroyed = mDestroyFlag;
    newUnit.SetFireState(factory->mUnitVarDat.mFireState);
    mBuildHelper.SetFocus(&newUnit, destroyed);
    SIM_SharedWrite(
      factory->mUnitVarDat.mUnitStates,
      factory->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_Building))
    );
    // A factory whose script refused the unit keeps the state and waits: old recordings only play back with both.
    if (IsTaskDestroyed(destroyed)) {
      return 10;
    }
    mTaskState = static_cast<ETaskState>(static_cast<int>(mTaskState) + 1);
    return 0;
  }

  bool AssistChainReaches(
    Unit* const unit,
    const Unit* const other
  )
  {
    EntitySetTemplate<Unit> visited{};
    for (Unit* next = unit; next != nullptr && !visited.Contains(next); next = next->GetGuardedUnit()) {
      if (next == other) {
        return true;
      }
      (void)visited.Add(next);
    }
    return false;
  }

  Unit* LastGuardedUnit(
    Unit* unit
  )
  {
    EntitySetTemplate<Unit> visited{};
    for (Unit* next = unit; next != nullptr && !visited.Contains(next); next = next->GetGuardedUnit()) {
      (void)visited.Add(next);
      unit = next;
    }
    return unit;
  }
} // namespace moho

namespace
{
  struct CFactoryBuildTaskSerializerHelperNode : public scfa::SerHelperBase
  {
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the pending
     * `sNewHelpers` list), binds the load/save callbacks and installs this helper's vtable.
     */
    CFactoryBuildTaskSerializerHelperNode();

    /**
     * Unlinks this helper node from the serializer-helper list (the
     * `TDatListItem` base destructor).
     */
    ~CFactoryBuildTaskSerializerHelperNode() = default;

    /**
     * Binds this helper's already-cited load/save callbacks (`DeserializeCFactoryBuildTaskSerializerCallback` /
     * `SerializeCFactoryBuildTaskSerializerCallback`) onto `CFactoryBuildTask`'s reflected type descriptor.
     */
    void Init() override
    {
      scfa::RType* const type = scfa::RTypeOf<moho::CFactoryBuildTask>();
      SCFA_ASSERT(type != nullptr);
      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mSerLoadFunc;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSerSaveFunc;
    }

    scfa::RType::load_func_t mSerLoadFunc = nullptr;
    scfa::RType::save_func_t mSerSaveFunc = nullptr;
  };

  CFactoryBuildTaskSerializerHelperNode gCFactoryBuildTaskSerializer;

  /**
   * Reflection load-callback facade for `CFactoryBuildTask`. Forwards the reflected object pointer to
   * `CFactoryBuildTask::MemberDeserialize`; `version` and the owner-ref lane are unused by the member.
   */
  void DeserializeCFactoryBuildTaskSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<moho::CFactoryBuildTask*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberDeserialize(archive);
  }

  /**
   * Reflection save-callback facade for `CFactoryBuildTask`. Forwards the reflected object pointer to
   * `CFactoryBuildTask::MemberSerialize`; `version` and the owner-ref lane are unused by the member.
   */
  void SerializeCFactoryBuildTaskSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef* const
  )
  {
    auto* const task = static_cast<const moho::CFactoryBuildTask*>(objectPtr);
    if (task == nullptr) {
      return;
    }
    task->MemberSerialize(archive);
  }

  /**
   * Binds this helper's load/save callbacks.
   */
  CFactoryBuildTaskSerializerHelperNode::CFactoryBuildTaskSerializerHelperNode()
    : mSerLoadFunc(&DeserializeCFactoryBuildTaskSerializerCallback)
    , mSerSaveFunc(&SerializeCFactoryBuildTaskSerializerCallback)
  {}

} // namespace
