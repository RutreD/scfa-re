// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCallAirStagingPlatform.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/path/SNavGoal.h"
#include "moho/sim/SFootprint.h"
#include "moho/math/Vector3f.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  /**
   * Air-staging-call uses four 64-bit state-vector lanes on the owning unit:
   *   bit  7  (0x0000000000000080) = UNITSTATE_WaitingForTransport
   *   bit  8  (0x0000000000000100) = UNITSTATE_TransportLoading
   *   bit 32  (0x0000000100000000) = UNITSTATE_ForceSpeedThrough
   *   bit 35  (0x0000000800000000) = UNITSTATE_LandingOnPlatform
   * The ctor and Execute() previously referred to bit 8 as `TaskPending` and
   * bit 35 as `AirStagingPending`; the canonical enum names are kept as the
   * primary constants below to match the rest of the unit-task subsystem.
   */
  constexpr std::uint64_t kUnitStateMaskWaitingForTransport = 0x0000000000000080ull;
  constexpr std::uint64_t kUnitStateMaskTransportLoading = 0x0000000000000100ull;
  constexpr std::uint64_t kUnitStateMaskForceSpeedThrough = 0x0000000100000000ull;
  constexpr std::uint64_t kUnitStateMaskLandingOnPlatform = 0x0000000800000000ull;
  /**
   * Back-compat aliases retained for unchanged ctor/Execute() bodies.
   */
  constexpr std::uint64_t kUnitStateMaskTaskPending = kUnitStateMaskTransportLoading;
  constexpr std::uint64_t kUnitStateMaskAirStagingPending = kUnitStateMaskLandingOnPlatform;

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] moho::SOCellPos ToCellPos(
    const moho::math::Vector3f& position,
    const moho::SFootprint& footprint
  ) noexcept
  {
    moho::SOCellPos cell{};
    cell.x = static_cast<std::int16_t>(std::lrintf(position.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    cell.z = static_cast<std::int16_t>(std::lrintf(position.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
    return cell;
  }

  [[nodiscard]] moho::SNavGoal BuildSingleCellGoal(
    const moho::SOCellPos& cell,
    const moho::ELayer layer
  ) noexcept
  {
    moho::SNavGoal goal{};
    goal.minX = static_cast<std::int32_t>(cell.x);
    goal.minZ = static_cast<std::int32_t>(cell.z);
    goal.maxX = static_cast<std::int32_t>(cell.x) + 1;
    goal.maxZ = static_cast<std::int32_t>(cell.z) + 1;
    goal.aux0 = 0;
    goal.aux1 = 0;
    goal.aux2 = 0;
    goal.aux3 = 0;
    goal.mLayer = layer;
    return goal;
  }

  [[nodiscard]] bool QueueMoveGoal(
    moho::CCommandTask* const ownerTask,
    const moho::SNavGoal& goal
  )
  {
    return moho::NewMoveTask(goal, ownerTask, 0, nullptr, 0);
  }

  [[nodiscard]] bool CommandHeadsMatch(
    moho::Unit* const a,
    moho::Unit* const b
  )
  {
    const moho::CUnitCommand* const aHead = (a && a->CommandQueue) ? a->CommandQueue->GetCurrentCommand() : nullptr;
    const moho::CUnitCommand* const bHead = (b && b->CommandQueue) ? b->CommandQueue->GetCurrentCommand() : nullptr;
    return aHead == bHead;
  }

  [[nodiscard]] bool HasLandingAirUnit(
    const moho::CUnitCommand* const command
  )
  {
    if (!command) {
      return false;
    }

    for (moho::Entity* const entry : command->mUnitSet.mVec) {
      moho::Unit* const candidate = static_cast<moho::Unit*>(entry);
      if (!candidate || !candidate->mIsAir) {
        continue;
      }

      if (candidate->IsInCategory("AIRSTAGINGPLATFORM")) {
        continue;
      }

      if (candidate->IsUnitState(moho::UNITSTATE_LandingOnPlatform)) {
        return true;
      }
    }

    return false;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitCallAirStagingPlatform::sType = nullptr;

  /**
   * Runs the air-staging call task state machine, steering the owner unit to
   * pickup/attach goals and finalizing transport attach completion.
   */
  int CUnitCallAirStagingPlatform::Execute()
  {
    Unit* const unit = mUnit;
    if (!unit || unit->IsDead()) {
      return -1;
    }

    Unit* const platformUnit = mPlatform.GetObjectPtr();
    if (!platformUnit || platformUnit->IsDead()) {
      return -1;
    }

    if (platformUnit->mVarDat.mLayerMask == LAYER_Seabed) {
      return -1;
    }

    if (mTaskState != TASKSTATE_Preparing && !platformUnit->IsUnitState(UNITSTATE_TransportLoading)) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing:
      if (!platformUnit->IsUnitState(UNITSTATE_TransportLoading)) {
        return 10;
      }
      if (!CommandHeadsMatch(platformUnit, unit)) {
        return 10;
      }
      mTaskState = NextTaskState(mTaskState);
      return 3;

    case TASKSTATE_Waiting: {
      IAiTransport* const transport = platformUnit->AiTransport;
      if (!transport) {
        return -1;
      }

      if (transport->TransportIsUnitAssignedForPickup(unit)) {
        SIM_SharedWrite(
          unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~kUnitStateMaskForceSpeedThrough
        );
        if (transport->TransportIsReadyForUnit(unit)) {
          mTaskState = NextTaskState(mTaskState);
        }
        return 1;
      }

      if (platformUnit->IsInCategory("CARRIER")) {
        return -1;
      }

      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | kUnitStateMaskForceSpeedThrough);
      const SOCellPos goalCell = ToCellPos(platformUnit->GetPosition(), unit->GetFootprint());
      const SNavGoal goal = BuildSingleCellGoal(goalCell, LAYER_Air);
      (void)QueueMoveGoal(this, goal);
      return 10;
    }

    case TASKSTATE_Starting: {
      IAiTransport* const transport = platformUnit->AiTransport;
      if (!transport) {
        return -1;
      }

      const moho::math::Vector3f attachPosition = transport->TransportGetAttachBonePosition(unit);
      const moho::math::Vector3f attachFacing = transport->TransportGetAttachFacing(unit);
      if (!IsValidVector3f(attachPosition)) {
        return -1;
      }

      const SOCellPos goalCell = ToCellPos(attachPosition, unit->GetFootprint());
      const SNavGoal goal = BuildSingleCellGoal(goalCell, LAYER_Land);
      if (!QueueMoveGoal(this, goal)) {
        return 1;
      }
      mTaskState = NextTaskState(mTaskState);

      if (unit->UnitMotion) {
        unit->UnitMotion->mHeight = attachPosition.y;
        unit->UnitMotion->SetFacing(attachFacing);
      }
      return 1;
    }

    case TASKSTATE_Processing: {
      IAiTransport* const transport = platformUnit->AiTransport;
      if (!transport) {
        return -1;
      }

      const bool* const destroyed = mDestroyFlag;
      const bool attached = transport->TransportAttachUnit(unit);
      // Added in our engine implementation: a script of the attaching can end the order and delete this task.
      if (!IsTaskDestroyed(destroyed)) {
        mDone = mDone || attached;
        mTaskState = NextTaskState(mTaskState);
      }
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~kUnitStateMaskAirStagingPending);
      return 1;
    }

    case TASKSTATE_Complete: {
      CUnitCommandQueue* const queue = unit->CommandQueue;
      if (!queue || !queue->GetNextCommand()) {
        return -1;
      }

      const CUnitCommand* const currentCommand = queue->GetCurrentCommand();
      if (!HasLandingAirUnit(currentCommand)) {
        return -1;
      }

      const SOCellPos goalCell = ToCellPos(platformUnit->GetPosition(), unit->GetFootprint());
      const SNavGoal goal = BuildSingleCellGoal(goalCell, LAYER_None);

      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | kUnitStateMaskForceSpeedThrough);
      if (IAiNavigator* const navigator = unit->AiNavigator; navigator != nullptr) {
        navigator->SetSpeedThroughGoal(true);
        navigator->SetGoal(goal);
      }
      return 10;
    }

    default:
      return 1;
    }
  }

  CUnitCallAirStagingPlatform::CUnitCallAirStagingPlatform(
    CCommandTask* const parentTask,
    Unit* const platformUnit
  )
    : CCommandTask(parentTask)
    , mPlatform(platformUnit)
  {
    mDone = false;

    if (mUnit) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskTaskPending);
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskAirStagingPending);
    }
  }

  /**
   * Tears down one air-staging call task. Clears the four owner-unit state lanes the task owns (`ForceSpeedThrough`,
   * `LandingOnPlatform`, `TransportLoading`, `WaitingForTransport`).
   */
  CUnitCallAirStagingPlatform::~CUnitCallAirStagingPlatform()
  {
    // Drop the four state-mask lanes the air-staging-call task owns on the
    // owning unit (`mUnit` is non-null on a constructed task — the ctor stores
    // through it -- so the explicit guard is omitted).
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskForceSpeedThrough);
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskLandingOnPlatform);
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTransportLoading);
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskWaitingForTransport
    );

    if (!mDone) {
      // Cancellation path: the platform never finished the load handshake. The
      // `IsDead()` guard avoids dispatching through a stale vtable when the
      // platform was destroyed mid-flight.
      if (CUnitMotion* const unitMotion = mUnit->UnitMotion; unitMotion != nullptr) {
        unitMotion->mHeight = scfa::pInf;
      }

      if (
        Unit* const platformUnit = mPlatform.GetObjectPtr();
        platformUnit != nullptr && platformUnit->AiTransport != nullptr && !platformUnit->IsDead()
      ) {
        platformUnit->AiTransport->TransportRemovePickupUnit(mUnit, true);
      }
    }

    // Dispatch result: success (mDone) writes 1, cancellation writes 2. The
    // binary computes `*mDispatchResult = 2 - mDone` literally; the typed
    // form preserves the cast through `EAiResult` for the same width.
    *mDispatchResult = static_cast<EAiResult>(2 - static_cast<int>(mDone));

    // Detach the platform weak-pointer slot from the platform Unit's intrusive
    // weak-link chain.
    mPlatform.UnlinkFromOwnerChain();

    // ~CCommandTask runs implicitly here.
  }

  /**
   * Loads base command-task state plus air-staging platform weak pointer and
   * completion flag from archive data.
   */
  void CUnitCallAirStagingPlatform::MemberDeserialize(
    scfa::ReadArchive* const archive,
    int,
    const scfa::RRef&
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), nullOwner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mPlatform, nullOwner);
    archive->ReadBool(&mDone);
  }

  /**
   * Saves base command-task state plus air-staging platform weak pointer and
   * completion flag into archive data.
   */
  void CUnitCallAirStagingPlatform::MemberSerialize(
    scfa::WriteArchive* const archive,
    int,
    const scfa::RRef&
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    scfa::RRef nullOwner{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), nullOwner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mPlatform, nullOwner);
    archive->WriteBool(mDone);
  }

} // namespace moho

namespace scfa
{

} // namespace scfa

namespace moho
{
  struct CUnitCallAirStagingPlatformSerializer : scfa::SerSaveLoadHelper<CUnitCallAirStagingPlatform>
  {};
} // namespace moho

namespace
{
  moho::CUnitCallAirStagingPlatformSerializer gCUnitCallAirStagingPlatformSerializer;
} // namespace
