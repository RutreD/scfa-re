// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitMoveTask.h"

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <typeinfo>

#include "legacy/math/X87Math.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/containers/Rect2.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiTarget.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitCallTransport.h"
#include "moho/sim/SimSharedField.h"

namespace
{

  void ReadBoolIntoByteLane(
    scfa::ReadArchive* const archive,
    std::uint8_t& laneValue
  )
  {
    bool value = false;
    archive->ReadBool(&value);
    laneValue = value ? 1u : 0u;
  }

  [[nodiscard]] moho::Unit* ResolveAssignedTransportUnit(
    moho::Unit* const unit
  ) noexcept
  {
    if (!unit) {
      return nullptr;
    }

    return unit->AssignedTransportRef.GetObjectPtr();
  }

  [[nodiscard]] bool IsZeroVector(
    const moho::math::Vector3f& value
  ) noexcept
  {
    return value.x == 0.0f && value.y == 0.0f && value.z == 0.0f;
  }

  /**
   * Second gate on re-deriving a fresh destination in the `CUnitMoveTask` constructor, taken only when the
   * command-target gate above declined.
   */
  [[nodiscard]] bool ShouldRecentreOnGoalCell(
    moho::Unit& unit,
    const moho::SNavGoal& moveGoal
  )
  {
    const moho::RUnitBlueprint* const blueprint = unit.GetBlueprint();
    if (blueprint == nullptr || !blueprint->Air.CanFly) {
      return false;
    }

    if (moveGoal.mLayer != moho::LAYER_Land) {
      return false;
    }

    if (
      unit.IsInCategory("TRANSPORTATION") && !unit.IsUnitState(moho::UNITSTATE_LandingOnPlatform) &&
      !unit.IsUnitState(moho::UNITSTATE_Refueling)
    ) {
      return true;
    }

    return !unit.IsUnitState(moho::UNITSTATE_TransportLoading) && !unit.IsUnitState(moho::UNITSTATE_Refueling);
  }

  /**
   * Re-derives the move-task "next command is instant" decision used during teardown. When the queue head command
   * family is itself instant the flag is set.
   */
  [[nodiscard]] bool ComputeNextCommandIsInstant(
    moho::CUnitCommandQueue* const commandQueue
  ) noexcept
  {
    if (moho::CommandIsInstant(commandQueue->mCommandType)) {
      return true;
    }

    // Non-instant head: require a live second command whose family is instant.
    const auto& commands = commandQueue->mCommandVec;
    if (commands.size() < 2u || !commands[1].HasValue()) {
      return false;
    }

    moho::CUnitCommand* const nextCommand = commandQueue->GetNextCommand();
    if (nextCommand == nullptr) {
      return false;
    }

    const moho::EUnitCommandType nextType = nextCommand->mVarDat.mCmdType;
    if (
      static_cast<std::uint32_t>(nextType) > static_cast<std::uint32_t>(moho::EUnitCommandType::UNITCOMMAND_DestroySelf)
    ) {
      return false;
    }

    return moho::CommandIsInstant(nextType);
  }
} // namespace

namespace moho
{
  scfa::RType* CUnitMoveTask::sType = nullptr;

  /**
   * Returns whether one command type is considered instant for move-task
   * chain decisions (no queued motion duration lane).
   */
  bool CommandIsInstant(
    const EUnitCommandType commandType
  ) noexcept
  {
    switch (commandType) {
    case EUnitCommandType::UNITCOMMAND_None:
    case EUnitCommandType::UNITCOMMAND_Stop:
    case EUnitCommandType::UNITCOMMAND_Dive:
    case EUnitCommandType::UNITCOMMAND_BuildMobile:
    case EUnitCommandType::UNITCOMMAND_Nuke:
    case EUnitCommandType::UNITCOMMAND_Tactical:
    case EUnitCommandType::UNITCOMMAND_Teleport:
    case EUnitCommandType::UNITCOMMAND_Reclaim:
    case EUnitCommandType::UNITCOMMAND_Capture:
    case EUnitCommandType::UNITCOMMAND_DetachFromTransport:
    case EUnitCommandType::UNITCOMMAND_Upgrade:
    case EUnitCommandType::UNITCOMMAND_KillSelf:
    case EUnitCommandType::UNITCOMMAND_DestroySelf:
      return true;

    case EUnitCommandType::UNITCOMMAND_Move:
    case EUnitCommandType::UNITCOMMAND_FormMove:
    case EUnitCommandType::UNITCOMMAND_BuildSiloTactical:
    case EUnitCommandType::UNITCOMMAND_BuildSiloNuke:
    case EUnitCommandType::UNITCOMMAND_BuildFactory:
    case EUnitCommandType::UNITCOMMAND_BuildAssist:
    case EUnitCommandType::UNITCOMMAND_Attack:
    case EUnitCommandType::UNITCOMMAND_FormAttack:
    case EUnitCommandType::UNITCOMMAND_Guard:
    case EUnitCommandType::UNITCOMMAND_Patrol:
    case EUnitCommandType::UNITCOMMAND_Ferry:
    case EUnitCommandType::UNITCOMMAND_FormPatrol:
    case EUnitCommandType::UNITCOMMAND_Repair:
    case EUnitCommandType::UNITCOMMAND_TransportLoadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportReverseLoadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportUnloadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits:
    case EUnitCommandType::UNITCOMMAND_Script:
    case EUnitCommandType::UNITCOMMAND_AssistCommander:
    default:
      return false;
    }
  }

  /**
   * Initializes one detached move-task with self-linked listener nodes and
   * empty dispatch/goal/command lanes.
   */
  CUnitMoveTask::CUnitMoveTask()
    : CCommandTask()
    , Listener<EAiNavigatorEvent>()
    , Listener<EFormationdStatus>()
    , Listener<ECommandEvent>()
    , mDispatchTask(nullptr)
    , mMoveGoal()
    , mCommandRef{}
    , mNextCmdIsInstant(1)
    , mRequiresTransportCategoryCheck(0)
    , mIsOccupying(0)
    , mTransportDispatchIssued(0)
    , mMoveVariant(0)
    , mHasPreparedDynamicGoal(0)
  {}

  /**
   * Complete-object destructor. In order: (1) if the command weak reference still resolves, unlink the
   * command-event listener lane.
   */
  CUnitMoveTask::~CUnitMoveTask()
  {
    // (2 in binary head order) Command-event listener lane: unlink only while
    // the command weak reference still resolves to a live command object.
    if (mCommandRef.GetObjectPtr() != nullptr) {
      Listener<ECommandEvent>::ListUnlink();
    }

    // (3) Ferry-transport weak link: when this task required a transport
    // category check it linked the owner unit's assigned-transport weak
    // reference into the transport's owner chain; splice it back out here.
    if (mRequiresTransportCategoryCheck != 0u && mUnit != nullptr) {
      WeakPtr<Unit>& ferryRef = mUnit->AssignedTransportRef;
      ferryRef.UnlinkFromOwnerChain();
    }

    // (4) Clear the unit's move-in-progress state bit (bit 2 of UnitStateMask).
    if (mUnit != nullptr) {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~static_cast<std::uint64_t>(0x4u)
      );
    }

    // (5) Trace teardown for the owning unit.
    if (mUnit != nullptr && mUnit->SimulationRef != nullptr) {
      mUnit->SimulationRef->Logf(
        "  CUnitMoveTask::~CUnitMoveTask(), mUnit=0x%08x\n", static_cast<std::uint32_t>(mUnit->id_)
      );
    }

    // (6) Re-derive the "next command is instant" flag from the queue head/next
    // command.
    if (mUnit != nullptr) {
      if (CUnitCommandQueue* const commandQueue = mUnit->CommandQueue; commandQueue != nullptr) {
        mNextCmdIsInstant = ComputeNextCommandIsInstant(commandQueue) ? 1u : 0u;
      }
    }

    // (7) Navigator listener lane: unlink, and abort the active move when the
    // next command was classified instant.
    if (mUnit != nullptr) {
      if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
        Listener<EAiNavigatorEvent>::ListUnlink();
        if (mNextCmdIsInstant != 0u) {
          navigator->AbortMove();
        }
      }
    }

    // (8) Release the reserved occupancy rectangle when this task took one.
    if (mIsOccupying != 0u && mUnit != nullptr) {
      mUnit->FreeOgridRect();
    }

    // (9) Formation-status listener lane: unlink only when the source command's
    // formation still reports this unit as a member.
    if (CUnitCommand* const command = mCommandRef.GetObjectPtr(); command != nullptr) {
      CAiFormationInstance* const formation = command->mFormationInstance;
      if (
        formation != nullptr && mUnit != nullptr && formation->Contains(mUnit, true) &&
        command->mFormationInstance != nullptr
      ) {
        Listener<EFormationdStatus>::ListUnlink();
      }
    }

    // (10) Splice the command weak reference out of its owner chain.
    mCommandRef.UnlinkFromOwnerChain();

    // (11) Final unconditional relink of all three listener lanes to self.
  }

  /**
   * Deserializes move-task runtime state in binary read order: base command task payload, dispatch pointer, move goal,
   * command weak link, and command-lane state bytes read as booleans.
   */
  void CUnitMoveTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchTaskRef{};
    archive->ReadPointer(&mDispatchTask, &dispatchTaskRef);

    const scfa::RRef moveGoalOwnerRef{};
    archive->Read(scfa::RTypeOf<moho::SNavGoal>(), &mMoveGoal, moveGoalOwnerRef);

    const scfa::RRef commandOwnerRef{};
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::CUnitCommand>>(), &mCommandRef, commandOwnerRef);

    ReadBoolIntoByteLane(archive, mNextCmdIsInstant);
    ReadBoolIntoByteLane(archive, mRequiresTransportCategoryCheck);
    ReadBoolIntoByteLane(archive, mIsOccupying);
    ReadBoolIntoByteLane(archive, mTransportDispatchIssued);
    ReadBoolIntoByteLane(archive, mMoveVariant);
    ReadBoolIntoByteLane(archive, mHasPreparedDynamicGoal);
  }

  /**
   * Serializes move-task runtime state in binary write order: base command task payload, dispatch pointer, move goal,
   * command weak link, and command-lane state bytes emitted as booleans.
   */
  void CUnitMoveTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    scfa::RRef dispatchTaskRef{};
    (void)scfa::RRef_CCommandTask(&dispatchTaskRef, mDispatchTask);
    scfa::WriteRawPointer(archive, dispatchTaskRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::SNavGoal>(), &mMoveGoal, ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::CUnitCommand>>(), &mCommandRef, ownerRef);

    archive->WriteBool(mNextCmdIsInstant != 0u);
    archive->WriteBool(mRequiresTransportCategoryCheck != 0u);
    archive->WriteBool(mIsOccupying != 0u);
    archive->WriteBool(mTransportDispatchIssued != 0u);
    archive->WriteBool(mMoveVariant != 0u);
    archive->WriteBool(mHasPreparedDynamicGoal != 0u);
  }

  /**
   * Returns true when this move task is the unit's only active command and
   * the command lane allows target-position derived movement.
   */
  bool CUnitMoveTask::ShouldUseCurrentCommandTargetPosition() const
  {
    if (!mUnit) {
      return false;
    }

    // `Unit::IsUnitState` - `TransportLoading`,
    // `Teleporting` and `Guarding`. A unit in any of those three is moving
    // under someone else's control, so its goal must not be re-derived from
    // the command it happens to be carrying.
    if (mUnit->IsUnitState(UNITSTATE_TransportLoading)) {
      return false;
    }
    if (mUnit->IsUnitState(UNITSTATE_Teleporting)) {
      return false;
    }
    if (mUnit->IsUnitState(UNITSTATE_Guarding)) {
      return false;
    }

    CUnitCommandQueue* const commandQueue = mUnit->CommandQueue;
    if (!commandQueue) {
      return false;
    }

    CUnitCommand* const currentCommand = commandQueue->GetCurrentCommand();
    if (!currentCommand) {
      return false;
    }

    if (!currentCommand->mFactoryIssued) {
      return false;
    }

    return commandQueue->GetNextCommand() == nullptr;
  }

  /**
   * Applies navigator-event result transitions, clears instant-command lane,
   * and resumes owner-thread execution immediately.
   */
  void CUnitMoveTask::OnEvent(
    const EAiNavigatorEvent event
  )
  {
    switch (event) {
    case AINAVEVENT_Failed:
    case AINAVEVENT_Aborted:
      if (mDispatchResult != nullptr) {
        *mDispatchResult = static_cast<EAiResult>(2);
      }
      break;

    case AINAVEVENT_Succeeded:
      if (mDispatchResult != nullptr) {
        *mDispatchResult = static_cast<EAiResult>(1);
      }
      break;

    case AINAVEVENT_ResumeTask:
      // This entry is reached through the `Listener<EAiNavigatorEvent>`
      // subobject. The guard byte is `mRequiresTransportCategoryCheck`, not
      // `mTransportDispatchIssued`.
      if (mRequiresTransportCategoryCheck == 0u) {
        return;
      }
      if (mDispatchResult != nullptr) {
        *mDispatchResult = static_cast<EAiResult>(1);
      }
      break;

    default:
      break;
    }

    mNextCmdIsInstant = 0u;

    if (mOwnerThread == nullptr) {
      return;
    }

    mOwnerThread->SetPendingFrames(0);
    if (mOwnerThread->mStaged) {
      mOwnerThread->Unstage();
    }
  }

  /**
   * Intentional no-op; `CUnitMoveTask` does not react to formation-status
   * events (unlike sibling command tasks such as `CUnitPatrolTask`).
   */
  void CUnitMoveTask::OnEvent(
    const EFormationdStatus /*event*/
  )
  {}

  /**
   * Initializes move-task listener/dispatch lanes, seeds command weak-link
   * ownership, and derives an initial move goal from command target context.
   */
  CUnitMoveTask::CUnitMoveTask(
    CCommandTask* const dispatchTask,
    const SNavGoal& moveGoal,
    const std::uint8_t requiresTransportCategoryCheck,
    CUnitCommand* const sourceCommand,
    const std::uint8_t moveVariant
  )
    : CCommandTask(dispatchTask)
    , Listener<EAiNavigatorEvent>()
    , Listener<EFormationdStatus>()
    , Listener<ECommandEvent>()
    , mDispatchTask(dispatchTask)
    , mMoveGoal(moveGoal)
    , mCommandRef(sourceCommand)
    , mNextCmdIsInstant(1)
    , mRequiresTransportCategoryCheck(requiresTransportCategoryCheck)
    , mIsOccupying(0)
    , mTransportDispatchIssued(0)
    , mMoveVariant(moveVariant)
    , mHasPreparedDynamicGoal(0)
  {
    // An early return here is worse than a crash: it silently skips the tail `Stage()` below, which is the one thing
    // that suspends the owning task thread while the move runs.
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | 0x0000000000000004ull);

    if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
      navigator->AddListener(this);
    }

    CUnitCommand* command = mCommandRef.GetObjectPtr();
    if (!command) {
      if (CUnitCommandQueue* const commandQueue = mUnit->CommandQueue; commandQueue != nullptr) {
        command = commandQueue->GetCurrentCommand();
        mCommandRef.ResetFromObject(command);
      }
    }

    if (command) {
      command->AddListener(this);

      if (
        CAiFormationInstance* const formation = command->mFormationInstance;
        formation != nullptr && formation->Contains(mUnit, true)
      ) {
        formation->AddListener(this);
      }

      // If neither fires, the compare finds it still zero and the whole tail is
      // skipped - which is how the goal our caller just published on the
      // navigator survives.
      //
      // That "leave the caller's goal alone" case is the common one, and it
      // matters: `CUnitMobileBuildTask` hands `NewMoveTask` a cell it picked
      // with `Unit::PrepareMove` precisely so the builder stands clear of the
      // structure's skirt. Re-deriving the goal from the build order's own
      // target here walks the engineer into the middle of its own footprint
      // instead.
      moho::math::Vector3f destination = moho::math::Vector3f::Zero();

      if (ShouldUseCurrentCommandTargetPosition()) {
        // The command's live gun-target position with X and Z snapped to whole
        // world units (two `fld`/`fistp` round-trips through the x87 rounding
        // mode, i.e. round-to-nearest, not truncate). Y is carried through
        // untouched.
        const moho::math::Vector3f targetPosition = command->mTarget.GetTargetPosGun(false);
        destination.x = static_cast<float>(fa::RoundToInt(targetPosition.x));
        destination.y = targetPosition.y;
        destination.z = static_cast<float>(fa::RoundToInt(targetPosition.z));
      } else if (ShouldRecentreOnGoalCell(*mUnit, moveGoal)) {
        // Re-centre on the goal cell this task was constructed with, so a flier
        // settles on the middle of the cell it was sent to.
        const SOCellPos goalCell{
          static_cast<std::int16_t>(mMoveGoal.minX),
          static_cast<std::int16_t>(mMoveGoal.minZ),
        };
        destination = COORDS_ToWorldPos(mUnit->SimulationRef->mMapData, goalCell, mUnit->GetFootprint());
      }

      if (!IsZeroVector(destination)) {
        mHasPreparedDynamicGoal = 1;

        // Coerce the destination onto a reachable cell with an empty exclusion
        // rect, then rebuild the goal from where it actually landed.
        scfa::Rect2f skirtRect{};
        (void)mUnit->PrepareMove(/*moveFlags=*/0, &destination, &skirtRect, mUnit->ArmyRef->UseWholeMap());

        const ELayer preservedLayer = moveGoal.mLayer;
        mMoveGoal = SNavGoal(mUnit->GetFootprint().ToCellPos(destination));
        mMoveGoal.mLayer = preservedLayer;

        if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
          navigator->SetGoal(mMoveGoal);
        }

        const SCoordsVec2 destinationXZ{destination.x, destination.z};
        scfa::Rect2i ogridRect{};
        (void)COORDS_ToGridRect(&ogridRect, destinationXZ, mUnit->GetFootprint());
        mUnit->ReserveOgridRect(ogridRect);
        mIsOccupying = 1;
      }
    }

    if (mUnit->IsUnitState(UNITSTATE_Immobile)) {
      if (
        const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
        blueprint != nullptr && blueprint->AI.NeedUnpack && mUnit->AiAttacker != nullptr
      ) {
        CAiTarget stopTarget{};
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

    if (mOwnerThread != nullptr && !mOwnerThread->mStaged) {
      mOwnerThread->Stage();
    }
  }

  /**
   * Issues one transport-call command for the assigned ferry transport when
   * transport-category gating passes, then marks dispatch complete.
   */
  int CUnitMoveTask::Execute()
  {
    if (mTransportDispatchIssued != 0u) {
      return -1;
    }

    bool shouldIssueTransportCall = false;
    if (mRequiresTransportCategoryCheck != 0u) {
      Unit* const transportUnit = ResolveAssignedTransportUnit(mUnit);
      if (transportUnit != nullptr && transportUnit->IsInCategory("TRANSPORTATION")) {
        shouldIssueTransportCall = true;
      }
    }

    if (!shouldIssueTransportCall) {
      return -1;
    }

    if (mUnit->AiNavigator != nullptr) {
      Listener<EAiNavigatorEvent>::ListUnlink();
    }

    Unit* const transportUnit = ResolveAssignedTransportUnit(mUnit);
    NewCallTransportCommand(mDispatchTask, transportUnit);
    mTransportDispatchIssued = 1u;
    return 1;
  }

  /**
   * Rebuilds `mMoveGoal` from the bound command whenever this task is not itself a ferry-transport move variant, the
   * unit still has a navigator, and the command weak reference still resolves.
   */
  void CUnitMoveTask::OnEvent(
    const ECommandEvent /*event*/
  )
  {
    if (mMoveVariant != 0u) {
      return;
    }

    IAiNavigator* const navigator = mUnit->AiNavigator;
    if (navigator == nullptr) {
      return;
    }

    CUnitCommand* const command = mCommandRef.GetObjectPtr();
    if (command == nullptr) {
      return;
    }

    if (mHasPreparedDynamicGoal == 0u) {
      SOCellPos commandCell{};
      (void)CUnitCommand::GetPosition(command, mUnit, &commandCell);
      mMoveGoal = SNavGoal(commandCell);
      navigator->SetGoal(mMoveGoal);
      return;
    }

    STIMap* const mapData = mUnit->SimulationRef->mMapData;
    const SFootprint& footprint = mUnit->GetFootprint();

    SOCellPos commandCell{};
    (void)CUnitCommand::GetPosition(command, mUnit, &commandCell);
    moho::math::Vector3f worldPos = COORDS_ToWorldPos(mapData, commandCell, footprint);

    scfa::Rect2f skirtRect{};
    (void)mUnit->PrepareMove(/*moveFlags=*/0, &worldPos, &skirtRect, mUnit->ArmyRef->UseWholeMap());

    const ELayer preservedLayer = mMoveGoal.mLayer;
    mMoveGoal = SNavGoal(mUnit->GetFootprint().ToCellPos(worldPos));
    mMoveGoal.mLayer = preservedLayer;
    navigator->SetGoal(mMoveGoal);

    if (mIsOccupying != 0u) {
      mUnit->FreeOgridRect();
      const SCoordsVec2 worldPosXZ{worldPos.x, worldPos.z};
      scfa::Rect2i ogridRect{};
      (void)COORDS_ToGridRect(&ogridRect, worldPosXZ, mUnit->GetFootprint());
      mUnit->ReserveOgridRect(ogridRect);
    }
  }

  /**
   * Sets one navigator goal for the dispatch unit and allocates one
   * `CUnitMoveTask` child command task when navigator state is present.
   */
  bool NewMoveTask(
    const SNavGoal& goal,
    CCommandTask* const dispatchTask,
    const std::uint8_t requiresTransportCategoryCheck,
    CUnitCommand* const sourceCommand,
    const std::uint8_t moveVariant
  )
  {
    if (!dispatchTask || !dispatchTask->mUnit) {
      return true;
    }

    IAiNavigator* const navigator = dispatchTask->mUnit->AiNavigator;
    if (!navigator) {
      return true;
    }

    navigator->SetGoal(goal);

    // The constructor pushes itself onto the dispatch's task thread and stages
    // that thread, which is what suspends the caller until the move finishes.
    const CTaskThread* const thread = dispatchTask->mOwnerThread;
    const CTask* const move =
      new CUnitMoveTask(dispatchTask, goal, requiresTransportCategoryCheck, sourceCommand, moveVariant);
    // The end of an order deletes every task above the unit's dispatcher, the new one first.
    return thread == nullptr || thread->mTaskTop == move;
  }
} // namespace moho

namespace scfa
{

} // namespace scfa

namespace
{
  /**
   * A `scfa::SerHelperBase` serializer: the inherited `TDatListItem` link
   * pair, then the load/save callbacks.
   */
  class CUnitMoveTaskSerializerHelper : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
     * `sNewHelpers` pending list), then binds the load/save callback fields.
     */
    CUnitMoveTaskSerializerHelper();

    /**
     * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
     * registers it with `atexit` from the global's dynamic initializer.
     */
    ~CUnitMoveTaskSerializerHelper() = default;

    /**
     * Resolves `CUnitMoveTask` RTTI and installs this helper's load/save
     * callbacks into the reflected type descriptor.
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mLoadCallback;
    scfa::RType::save_func_t mSaveCallback;
  };

  CUnitMoveTaskSerializerHelper gCUnitMoveTaskSerializer;

  void DeserializeCUnitMoveTaskSerializerCallback(
    scfa::ReadArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<moho::CUnitMoveTask*>(objectPtr)->MemberDeserialize(archive);
  }

  void SerializeCUnitMoveTaskSerializerCallback(
    scfa::WriteArchive* const archive,
    void* const objectPtr,
    const int,
    scfa::RRef*
  )
  {
    static_cast<const moho::CUnitMoveTask*>(objectPtr)->MemberSerialize(archive);
  }

  CUnitMoveTaskSerializerHelper::CUnitMoveTaskSerializerHelper()
    : mLoadCallback(&DeserializeCUnitMoveTaskSerializerCallback)
    , mSaveCallback(&SerializeCUnitMoveTaskSerializerCallback)
  {}

  void CUnitMoveTaskSerializerHelper::Init()
  {
    scfa::RType* const type = scfa::RTypeOf<moho::CUnitMoveTask>();
    SCFA_ASSERT(type->serLoadFunc_ == nullptr);
    type->serLoadFunc_ = mLoadCallback;
    SCFA_ASSERT(type->serSaveFunc_ == nullptr);
    type->serSaveFunc_ = mSaveCallback;
  }
} // namespace
