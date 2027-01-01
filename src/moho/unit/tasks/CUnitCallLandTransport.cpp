// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/unit/tasks/CUnitCallLandTransport.h"
#include "legacy/math/X87Math.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <typeinfo>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/utils/Global.h"
#include "moho/ai/IAiTransport.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  constexpr std::uint64_t kUnitStateMaskCallLandTransportPending = 0x0000000000000100ull;
  constexpr std::uint64_t kUnitStateMaskWaitingForTransport = 0x0000000000000080ull;
  constexpr std::uint64_t kUnitStateMaskTeleporting = 0x0000000000080000ull;
  [[maybe_unused]] constexpr float kPi = 3.1415927f;
  constexpr std::int16_t kInvalidCellPosComponent = static_cast<std::int16_t>(0x8000);

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] bool IsValidCellPos(
    const moho::SOCellPos& cellPos
  ) noexcept
  {
    return cellPos.x != kInvalidCellPosComponent && cellPos.z != kInvalidCellPosComponent;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitCallLandTransport::sType = nullptr;

  /**
   * Tears down transport-call state, clears owner-unit transport flags,
   * finalizes dispatch result, and unlinks the target transport weak pointer.
   */
  CUnitCallLandTransport::~CUnitCallLandTransport()
  {
    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    *mDispatchResult = static_cast<EAiResult>(2 - static_cast<int>(mHasBeamupDestination));

    if (mIsOccupying) {
      mUnit->FreeOgridRect();
      mIsOccupying = false;
    }

    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskCallLandTransportPending
    );
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskWaitingForTransport
    );

    if (!mHasBeamupDestination) {
      if (mUnit->IsUnitState(UNITSTATE_Teleporting)) {
        (void)mUnit->RunScript("OnStopTransportBeamUp");
        SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTeleporting);
      }

      if (CUnitMotion* const unitMotion = mUnit->UnitMotion; unitMotion != nullptr && mBeamupTime < 10.0f) {
        unitMotion->NotifyDetached(static_cast<Entity*>(mUnit), false);
      }

      Unit* const transportUnit = mTargetTransportUnit.GetObjectPtr();
      if (transportUnit != nullptr && transportUnit->AiTransport != nullptr && !transportUnit->IsDead()) {
        transportUnit->AiTransport->TransportRemovePickupUnit(mUnit, true);
      }
    }

    mTargetTransportUnit.UnlinkFromOwnerChain();
  }

  /**
   * Runs land-transport call task state transitions from pickup assignment,
   * through beam-up alignment, to final transport attach completion.
   */
  int CUnitCallLandTransport::Execute()
  {
    if (mUnit->IsDead()) {
      return -1;
    }

    if (mUnit->UnitMotion == nullptr) {
      return -1;
    }

    Unit* const transportUnit = mTargetTransportUnit.GetObjectPtr();
    if (transportUnit == nullptr || transportUnit->IsDead()) {
      return -1;
    }

    if (mTaskState != TASKSTATE_Preparing && !transportUnit->IsUnitState(UNITSTATE_TransportLoading)) {
      return -1;
    }

    IAiTransport* const transport = transportUnit->AiTransport;
    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      const bool transportLoading = transportUnit->IsUnitState(UNITSTATE_TransportLoading);
      const bool commandHeadsMatch =
        transportUnit->CommandQueue->GetCurrentCommand() == mUnit->CommandQueue->GetCurrentCommand();
      const bool transportAssistMoving = transportUnit->IsUnitState(UNITSTATE_AssistMoving);
      if (transportLoading && (commandHeadsMatch || transportAssistMoving)) {
        mTaskState = NextTaskState(mTaskState);
        return 3;
      }
      return 10;
    }

    case TASKSTATE_Waiting: {
      if (!transport->TransportIsUnitAssignedForPickup(mUnit)) {
        return -1;
      }

      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskWaitingForTransport
      );
      if (transport->TransportIsReadyForUnit(mUnit)) {
        SOCellPos pickupCell = transportUnit->GetFootprint().ToCellPos(transportUnit->GetPosition());

        bool hasMeleeSpace = false;
        if (transportUnit->IsMobile()) {
          const SFootprint& transportFootprint = transportUnit->GetFootprint();
          std::uint8_t transportSize = transportFootprint.mSizeZ;
          if (transportFootprint.mSizeX > transportFootprint.mSizeZ) {
            transportSize = transportFootprint.mSizeX;
          }

          if (transportSize > 1u) {
            hasMeleeSpace = mUnit->HasMeleeSpaceAroundLargeTarget(transportUnit, &pickupCell, 1);
          } else {
            hasMeleeSpace = mUnit->HasMeleeSpaceAroundSmallTarget(transportUnit, &pickupCell);
          }
        } else {
          hasMeleeSpace = mUnit->HasMeleeSpaceAroundSmallTarget(transportUnit, &pickupCell);
        }

        if (!hasMeleeSpace || !IsValidCellPos(pickupCell)) {
          return -1;
        }

        const moho::math::Vector3f pickupWorldPos =
          COORDS_ToWorldPos(mSim->mMapData, pickupCell, mUnit->GetFootprint());
        const SCoordsVec2 pickupPosXZ{pickupWorldPos.x, pickupWorldPos.z};
        scfa::Rect2i pickupRect{};
        (void)COORDS_ToGridRect(&pickupRect, pickupPosXZ, mUnit->GetFootprint());
        mUnit->ReserveOgridRect(pickupRect);
        mTaskState = NextTaskState(mTaskState);
        mIsOccupying = true;
        (void)NewMoveTask(SNavGoal(pickupCell), this, 0, nullptr, 0);
      }
      return 10;
    }

    case TASKSTATE_Starting: {
      if (transport->TransportIsReadyForUnit(mUnit)) {
        static constexpr moho::math::Vector3f kZeroFacing{0.0f, 0.0f, 0.0f};
        mUnit->UnitMotion->SetFacing(kZeroFacing);
        mUnit->UnitMotion->mHeight = scfa::pInf;

        mSourceTransform = mUnit->GetTransform();
        mDestinationTransform = transport->TransportGetAttachBoneTransform(mUnit);
        Unit* const cargo = mUnit;
        const bool* const destroyed = mDestroyFlag;
        cargo->StartTransportBeamUp(mTargetTransportUnit, transport->TransportGetAttachBone(cargo));
        SIM_SharedWrite(cargo->mUnitVarDat.mUnitStates, cargo->mUnitVarDat.mUnitStates | kUnitStateMaskTeleporting);
        // Added in our engine implementation: the script found the slot taken and ended the order, so this task is
        // deleted. The unit keeps the state: old recordings only play back with it.
        if (IsTaskDestroyed(destroyed)) {
          return 1;
        }
        mTaskState = NextTaskState(mTaskState);
      }
      return 1;
    }

    case TASKSTATE_Processing: {
      if (mBeamupTime > 1.0f) {
        const float blend = (fa::cos(mBeamupTime * kPi * 0.1f) * 0.5f) + 0.5f;
        mDestinationTransform = transport->TransportGetAttachBoneTransform(mUnit);
        if (const RUnitBlueprint* const blueprint = mUnit->GetBlueprint(); blueprint != nullptr) {
          mDestinationTransform.pos_.y -= blueprint->mSizeY;
        }

        VTransform interpolated{};
        interpolated.pos_.x =
          mSourceTransform.pos_.x + ((mDestinationTransform.pos_.x - mSourceTransform.pos_.x) * blend);
        interpolated.pos_.y =
          mSourceTransform.pos_.y + ((mDestinationTransform.pos_.y - mSourceTransform.pos_.y) * blend);
        interpolated.pos_.z =
          mSourceTransform.pos_.z + ((mDestinationTransform.pos_.z - mSourceTransform.pos_.z) * blend);
        (void)SLERP(&mDestinationTransform.orient_, &mSourceTransform.orient_, &interpolated.orient_, blend);

        mUnit->SetPendingTransform(interpolated, 1.0f);
        mUnit->AdvanceCoords();
        mBeamupTime -= 1.0f;
        return 1;
      }

      // Added in our engine implementation: a script here or of the attaching can end the order and delete this task;
      // the unit has arrived and is attached all the same.
      Unit* const cargo = mUnit;
      const bool* const destroyed = mDestroyFlag;
      (void)cargo->RunScript("OnStopTransportBeamUp");
      SIM_SharedWrite(cargo->mUnitVarDat.mUnitStates, cargo->mUnitVarDat.mUnitStates & ~kUnitStateMaskTeleporting);
      if (transport->TransportAttachUnit(cargo)) {
        if (!IsTaskDestroyed(destroyed)) {
          mHasBeamupDestination = true;
        }
        // Added in our engine implementation: a loaded unit's weapons let go of their targets.
        if (SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && cargo->AiAttacker != nullptr) {
          cargo->AiAttacker->DropWeaponTargets();
        }
      }
      return -1;
    }

    default:
      return 1;
    }
  }

  /**
   * Initializes detached land-transport-call task state with identity
   * transforms and cleared weak-pointer/flag lanes.
   */
  CUnitCallLandTransport::CUnitCallLandTransport()
    : CCommandTask()
  {
    mTargetTransportUnit.ClearLinkState();
    mBeamupTime = 0.0f;
    mSourceTransform.orient_ = moho::math::Quaternionf::Identity();
    mSourceTransform.pos_ = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mDestinationTransform.orient_ = moho::math::Quaternionf::Identity();
    mDestinationTransform.pos_ = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mHasBeamupDestination = false;
    mIsOccupying = false;
  }

  /**
   * Initializes one parent-linked land-transport task, binds target transport weak pointer, snapshots
   * source/destination transforms, and sets owner-unit transport-pending state.
   */
  CUnitCallLandTransport::CUnitCallLandTransport(
    CCommandTask* const parentTask,
    Unit* const transportUnit
  )
    : CCommandTask(parentTask)
    , mTargetTransportUnit(transportUnit)
  {
    mBeamupTime = 10.0f;

    const VTransform& sourceTransform = transportUnit->GetTransform();
    mSourceTransform = sourceTransform;

    const VTransform& destinationTransform = transportUnit->GetTransform();
    mDestinationTransform = destinationTransform;

    mHasBeamupDestination = false;
    mIsOccupying = false;

    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskCallLandTransportPending
    );
    if (mUnit->IsUnitState(UNITSTATE_WaitForFerry)) {
      mTaskState = TASKSTATE_Waiting;
    }
  }

  /**
   * Loads base command-task state plus land-transport serialization fields.
   */
  void CUnitCallLandTransport::MemberDeserialize(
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
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetTransportUnit, nullOwner);
    archive->ReadBool(&mHasBeamupDestination);
    archive->ReadFloat(&mBeamupTime);
    archive->Read(scfa::RTypeOf<moho::VTransform>(), &mSourceTransform, nullOwner);
    archive->Read(scfa::RTypeOf<moho::VTransform>(), &mDestinationTransform, nullOwner);
    archive->ReadBool(&mIsOccupying);
  }

  /**
   * Saves base command-task state plus land-transport serialization fields.
   */
  void CUnitCallLandTransport::MemberSerialize(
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
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetTransportUnit, nullOwner);
    archive->WriteBool(mHasBeamupDestination);
    archive->WriteFloat(mBeamupTime);
    archive->Write(scfa::RTypeOf<moho::VTransform>(), &mSourceTransform, nullOwner);
    archive->Write(scfa::RTypeOf<moho::VTransform>(), &mDestinationTransform, nullOwner);
    archive->WriteBool(mIsOccupying);
  }

} // namespace moho

namespace scfa
{

} // namespace scfa

namespace moho
{
  struct CUnitCallLandTransportSerializer : scfa::SerSaveLoadHelper<CUnitCallLandTransport>
  {};
} // namespace moho

namespace
{
  moho::CUnitCallLandTransportSerializer gCUnitCallLandTransportSerializer;
} // namespace
