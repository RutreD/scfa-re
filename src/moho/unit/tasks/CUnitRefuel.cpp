// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitRefuel.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/IAiTransport.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/math/MathReflection.h"
#include "moho/math/Vector3f.h"
#include "moho/path/SNavGoal.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SFootprint.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/sim/SimSharedField.h"

namespace
{
  /**
   * Fuel is treated as "full" slightly below 1.0 so a tick of consumption
   * while docked cannot push the task back out of its completion test.
   */
  constexpr float kRefuelCompleteFuelRatio = 0.99f;
  /**
   * Cosine of the largest heading error tolerated before the platform is
   * allowed to grab the unit; a landing unit must be nearly aligned with the
   * attach facing (land units skip the test entirely).
   */
  constexpr float kAttachFacingAlignment = 0.95f;

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  /**
   * The health half of the undock test, shared by the carrier `TASKSTATE_Waiting` and the air
   * staging `TASKSTATE_Processing` branches: `ucomiss health, maxHealth`.
   */
  [[nodiscard]] bool IsRepairedForUndock(
    const moho::Unit& unit
  ) noexcept
  {
    if (moho::SCFA_IsSimFixActive(moho::EScfaSimFix::RefuelUndockAboveMaxHealth)) {
      return unit.mVarDat.mHealth >= unit.mVarDat.mMaxHealth;
    }
    return unit.mVarDat.mHealth == unit.mVarDat.mMaxHealth;
  }

  /**
   * Local +Z ("forward") of an orientation, in world space.
   */
  [[nodiscard]] moho::math::Vector3f OrientationForwardAxis(
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    const moho::math::Quaternionf& q = orientation;
    return moho::math::Vector3f{
      ((q.x * q.z) + (q.w * q.y)) * 2.0f,
      ((q.y * q.z) - (q.w * q.x)) * 2.0f,
      1.0f - (((q.x * q.x) + (q.y * q.y)) * 2.0f),
    };
  }

  [[nodiscard]] float DotProduct(
    const moho::math::Vector3f& lhs,
    const moho::math::Vector3f& rhs
  ) noexcept
  {
    return ((lhs.z * rhs.z) + (lhs.y * rhs.y)) + (lhs.x * rhs.x);
  }

  /**
   * One-cell navigation goal covering `worldPos`, sized against `footprint`
   * (the moving unit's own footprint, never the platform's).
   */
  [[nodiscard]] moho::SNavGoal SingleCellGoalAt(
    const moho::math::Vector3f& worldPos,
    const moho::SFootprint& footprint
  )
  {
    return moho::SNavGoal{footprint.ToCellPos(worldPos)};
  }

  /**
   * True when `command` still targets an air unit that is refuelling and is not the staging structure itself — i.e. the
   * shared dock command has more work left.
   */
  [[nodiscard]] bool CommandHasRefuellingAirUnit(
    const moho::CUnitCommand* const command,
    const char* const excludedCategory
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

      if (candidate->IsInCategory(excludedCategory)) {
        continue;
      }

      if (candidate->IsUnitState(moho::UNITSTATE_Refueling)) {
        return true;
      }
    }

    return false;
  }

  /**
   * Points the owning unit's navigator at the platform's cell. When `speedThrough` is set the unit is additionally
   * flagged `UNITSTATE_ForceSpeedThrough` and the navigator is told to fly through the goal rather than stop on it.
   */
  void SteerTowardPlatform(
    moho::Unit& unit,
    moho::Unit& platform,
    const bool speedThrough
  )
  {
    const moho::SNavGoal goal = SingleCellGoalAt(platform.GetPosition(), unit.GetFootprint());

    if (speedThrough) {
      moho::SIM_SharedWrite(
        unit.mUnitVarDat.mUnitStates, unit.mUnitVarDat.mUnitStates | (1ull << moho::UNITSTATE_ForceSpeedThrough)
      );
    }

    moho::IAiNavigator* const navigator = unit.AiNavigator;
    if (!navigator) {
      return;
    }

    if (speedThrough) {
      navigator->SetSpeedThroughGoal(true);
    }
    navigator->SetGoal(goal);
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitRefuel::sType = nullptr;

  /**
   * Builds one default refuel-task lane with null target and cleared
   * reservation/carrier flags.
   */
  CUnitRefuel::CUnitRefuel()
    : CCommandTask()
    , mTargetUnit{}
    , mHasTransportReservation(false)
    , mIsCarrier(false)
  {}

  CUnitRefuel::CUnitRefuel(
    Unit* const targetUnit,
    IAiCommandDispatchImpl* const dispatchTask
  )
    : CCommandTask(static_cast<CCommandTask*>(dispatchTask))
    , mTargetUnit{}
    , mHasTransportReservation(false)
    , mIsCarrier(false)
  {
    mTargetUnit.ResetFromObject(targetUnit);

    if (mUnit != nullptr) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_Refueling));
      mUnit->UpdateSpeedThroughStatus();
    }

    Unit* const linkedTarget = mTargetUnit.GetObjectPtr();
    mIsCarrier = (linkedTarget != nullptr) && linkedTarget->IsInCategory("CARRIER");

    if (mUnit != nullptr && mUnit->AiNavigator != nullptr) {
      mUnit->AiNavigator->IgnoreFormation(true);
    }
  }

  /**
   * The second address is the deleting-destructor thunk MSVC emits for the vtable slot of any class with a virtual
   * destructor: it runs the body above, then calls operator delete when bit 0 of its flag argument is set.
   */
  CUnitRefuel::~CUnitRefuel()
  {
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
    );
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Refueling));
    mUnit->UpdateSpeedThroughStatus();

    if (mUnit->AiNavigator != nullptr) {
      mUnit->AiNavigator->IgnoreFormation(false);
    }

    Unit* const targetUnit = mTargetUnit.GetObjectPtr();
    if (mHasTransportReservation) {
      if (mUnit->UnitMotion != nullptr) {
        mUnit->UnitMotion->mHeight = scfa::pInf;
      }

      if (targetUnit != nullptr && !targetUnit->IsDead() && !mIsCarrier) {
        targetUnit->AiTransport->TransportRemovePickupUnit(mUnit, true);
      }
    }

    bool targetIsCarrier = false;
    if (targetUnit != nullptr && !targetUnit->IsDead()) {
      targetIsCarrier = targetUnit->IsInCategory("CARRIER");
    }

    if (targetIsCarrier) {
      targetUnit->AiTransport->TransportResetReservation();
    }

    *mDispatchResult = static_cast<EAiResult>(1);
    mTargetUnit.UnlinkFromOwnerChain();
  }

  /**
   * Reads `CCommandTask` base state, then reads target weak pointer and
   * refuel-mode booleans from archive lanes.
   */
  void CUnitRefuel::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef baseRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), this, baseRef);

    const scfa::RRef targetRef{};
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, targetRef);

    archive->ReadBool(&mHasTransportReservation);
    archive->ReadBool(&mIsCarrier);
  }

  /**
   * Writes `CCommandTask` base state, then writes target weak pointer and
   * refuel-mode booleans into archive lanes.
   */
  void CUnitRefuel::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef baseRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), this, baseRef);

    const scfa::RRef targetRef{};
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTargetUnit, targetRef);

    archive->WriteBool(mHasTransportReservation);
    archive->WriteBool(mIsCarrier);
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
   * Refuel/rearm state machine. See the header for the abort conditions; the
   * per-state behaviour is documented inline below.
   */
  int CUnitRefuel::Execute()
  {
    Unit* const unit = mUnit;
    if (unit->IsDead()) {
      return -1;
    }

    // Every remaining guard interrogates the *platform*, not the unit: a
    // platform that dies, lifts off, sets down, or picks up any command of its
    // own kills the refuel task of everything currently docked on it.
    Unit* const platform = mTargetUnit.GetObjectPtr();
    if (!platform || platform->IsDead()) {
      return -1;
    }

    if (platform->IsUnitState(UNITSTATE_MovingUp) || platform->IsUnitState(UNITSTATE_MovingDown)) {
      return -1;
    }

    if (!platform->IsIdleState()) {
      return -1;
    }

    if (platform->mVarDat.mLayerMask == LAYER_Seabed || platform->mVarDat.mLayerMask == LAYER_Sub) {
      // The platform submerged. This is the one abort path that releases an
      // already-attached unit before tearing the task down.
      if (unit->IsUnitState(UNITSTATE_Attached) && platform->AiTransport != nullptr) {
        platform->AiTransport->TransportDetachUnit(unit);
      }
      return -1;
    }

    IAiTransport* const transport = platform->AiTransport;

    if (mIsCarrier) {
      switch (mTaskState) {
      case TASKSTATE_Preparing:
        // Reserve a bay. Once the carrier confirms free storage the unit stops
        // speed-through flying and a dedicated carrier-land task takes over the
        // approach; otherwise keep steering at the carrier (unless the unit is
        // patrolling or guarding, where the refuel attempt is simply dropped).
        if (transport != nullptr && transport->TransportHasAvailableStorage()) {
          SIM_SharedWrite(
            unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
          );
          // Added in our engine implementation: a script of the landing's start can end the order and delete this task.
          const bool* const destroyed = mDestroyFlag;
          IAiCommandDispatchImpl::IssueCarrierLandTask(platform, this);
          if (IsTaskDestroyed(destroyed)) {
            return 0;
          }
          mTaskState = NextTaskState(mTaskState);
          mHasTransportReservation = true;
          return 0;
        }

        if (unit->IsUnitState(UNITSTATE_Patrolling) || unit->IsUnitState(UNITSTATE_Guarding)) {
          return -1;
        }

        SteerTowardPlatform(*unit, *platform, true);
        return 10;

      case TASKSTATE_Waiting: {
        // Stowed inside the carrier. Wait for a full tank and full health, then
        // pop back out: the carrier hands back the launch transform, the unit is
        // snapped onto it, and it leaves along its own forward axis at the
        // blueprint's maximum airspeed.
        if (!unit->IsUnitState(UNITSTATE_Attached)) {
          return -1;
        }

        if (unit->mUnitVarDat.mFuelRatio <= kRefuelCompleteFuelRatio || !IsRepairedForUndock(*unit)) {
          return 10;
        }

        VTransform launchTransform{
          moho::math::Vector3f{0.0f, 0.0f, 0.0f}, moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f}
        };
        const bool* const destroyed = mDestroyFlag;
        if (transport != nullptr) {
          transport->TransportRemoveFromStorage(unit, launchTransform);
        }

        unit->SetPendingTransform(launchTransform, 1.0f);
        unit->AdvanceCoords();
        unit->AdvanceCoords();

        const moho::math::Vector3f launchDirection = OrientationForwardAxis(launchTransform.orient_);
        const float launchSpeed = unit->GetBlueprint()->Air.MaxAirspeed;
        const moho::math::Vector3f launchVelocity{
          launchDirection.x * launchSpeed, launchDirection.y * launchSpeed, launchDirection.z * launchSpeed
        };

        if (unit->UnitMotion != nullptr) {
          unit->UnitMotion->SetImmediateVelocity(launchVelocity, launchTransform.orient_);
        }

        // Added in our engine implementation: unless a script of the launch ended the order and deleted this task.
        if (!IsTaskDestroyed(destroyed)) {
          mTaskState = NextTaskState(mTaskState);
        }
        return 1;
      }

      case TASKSTATE_Starting:
        // Launched. Drop the refuel flag and, if the shared command still has
        // another aircraft waiting on this carrier, clear the deck by moving
        // off; otherwise just park where we are and end the task.
        SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Refueling));

        if (unit->IsUnitState(UNITSTATE_Patrolling) || unit->IsUnitState(UNITSTATE_Guarding)) {
          return -1;
        }

        if (
          unit->CommandQueue != nullptr &&
          CommandHasRefuellingAirUnit(unit->CommandQueue->GetCurrentCommand(), "CARRIER")
        ) {
          SteerTowardPlatform(*unit, *platform, true);
          return 10;
        }

        SteerTowardPlatform(*unit, *platform, false);
        return -1;

      default:
        return 1;
      }
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing:
      // Ask the pad for a landing slot. `-1` lets the platform pick the hook.
      if (transport != nullptr && transport->TransportAssignSlot(unit, -1)) {
        SIM_SharedWrite(
          unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_ForceSpeedThrough)
        );
        transport->TransportAtPickupPosition();
        mTaskState = NextTaskState(mTaskState);
        mHasTransportReservation = true;
        return 0;
      }

      if (unit->IsUnitState(UNITSTATE_Patrolling) || unit->IsUnitState(UNITSTATE_Guarding)) {
        return -1;
      }

      SteerTowardPlatform(*unit, *platform, true);
      return 10;

    case TASKSTATE_Waiting: {
      // Slot granted: fly to the attach bone and adopt its height and facing.
      if (!transport) {
        return -1;
      }

      const moho::math::Vector3f attachPosition = transport->TransportGetAttachBonePosition(unit);
      const moho::math::Vector3f attachFacing = transport->TransportGetAttachFacing(unit);
      if (!IsValidVector3f(attachPosition)) {
        return -1;
      }

      SNavGoal goal = SingleCellGoalAt(attachPosition, unit->GetFootprint());
      goal.mLayer = LAYER_Land;
      if (!NewMoveTask(goal, this, 0, nullptr, 0)) {
        return 1;
      }

      if (unit->UnitMotion != nullptr) {
        unit->UnitMotion->mHeight = attachPosition.y;
        unit->UnitMotion->SetFacing(attachFacing);
      }

      mTaskState = NextTaskState(mTaskState);
      return 1;
    }

    case TASKSTATE_Starting: {
      // Hovering over the bone. Keep turning until the unit's forward axis is
      // aligned with the attach facing (ground units are exempt), then stop
      // steering, release the height hold, and let the pad take the unit.
      if (!transport) {
        return -1;
      }

      const moho::math::Vector3f attachFacing = transport->TransportGetAttachFacing(unit);
      if (unit->UnitMotion != nullptr) {
        unit->UnitMotion->SetFacing(attachFacing);
      }

      const float alignment = DotProduct(attachFacing, OrientationForwardAxis(unit->GetTransform().orient_));
      if (alignment > kAttachFacingAlignment || unit->mVarDat.mLayerMask == LAYER_Land) {
        if (unit->UnitMotion != nullptr) {
          unit->UnitMotion->SetFacing(moho::math::Vector3f{0.0f, 0.0f, 0.0f});
          unit->UnitMotion->mHeight = scfa::pInf;
        }

        const bool* const destroyed = mDestroyFlag;
        // Added in our engine implementation: a script of the attaching can end the order and delete this task.
        if (transport->TransportAttachUnit(unit) && !IsTaskDestroyed(destroyed)) {
          mTaskState = NextTaskState(mTaskState);
          mHasTransportReservation = false;
        }
      }
      return 1;
    }

    case TASKSTATE_Processing:
      // Docked and refuelling. This is the only place the engine undocks a
      // repaired, refuelled aircraft: once both conditions hold the pad
      // detaches it and a move task lifts it back into the air layer.
      if (unit->mUnitVarDat.mFuelRatio > kRefuelCompleteFuelRatio && IsRepairedForUndock(*unit)) {
        if (transport != nullptr) {
          const bool* const destroyed = mDestroyFlag;
          transport->TransportDetachUnit(unit);
          // Added in our engine implementation: a script of the detaching ended the order and deleted this task.
          if (IsTaskDestroyed(destroyed)) {
            return 10;
          }
        }

        SNavGoal goal = SingleCellGoalAt(unit->GetPosition(), unit->GetFootprint());
        goal.mLayer = LAYER_Air;
        if (NewMoveTask(goal, this, 0, nullptr, 0)) {
          mTaskState = NextTaskState(mTaskState);
        }
      }
      return 10;

    case TASKSTATE_Complete:
      // Airborne again. Drop the refuel flag, and if the shared dock command
      // still lists another refuelling aircraft, vacate the pad for it.
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_Refueling));

      if (unit->IsUnitState(UNITSTATE_Patrolling) || unit->IsUnitState(UNITSTATE_Guarding)) {
        return -1;
      }

      if (
        unit->CommandQueue != nullptr && unit->CommandQueue->GetNextCommand() != nullptr &&
        CommandHasRefuellingAirUnit(unit->CommandQueue->GetCurrentCommand(), "AIRSTAGINGPLATFORM")
      ) {
        SteerTowardPlatform(*unit, *platform, true);
        return 10;
      }

      SteerTowardPlatform(*unit, *platform, false);
      return -1;

    default:
      return 1;
    }
  }
} // namespace moho

namespace scfa
{
} // namespace scfa

namespace moho
{
  struct CUnitRefuelSerializer : scfa::SerSaveLoadHelper<CUnitRefuel>
  {};
} // namespace moho

namespace
{
  moho::CUnitRefuelSerializer gCUnitRefuelSerializer;
} // namespace
