// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiNavigatorAir.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/IAiSteering.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/entity/Entity.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ArchiveSerialization.h"

using namespace moho;

namespace
{
  [[nodiscard]] std::int16_t GridCellCoord(
    const float worldCoord,
    const std::uint8_t footprintAxisSize
  ) noexcept
  {
    // Bare fistp: round to nearest, ties to even.
    return static_cast<std::int16_t>(std::lrintf(worldCoord - (static_cast<float>(footprintAxisSize) * 0.5f)));
  }

  [[nodiscard]] bool IsUnitIdleState(
    const Unit& unit
  ) noexcept
  {
    const CUnitCommandQueue* const commandQueue = unit.CommandQueue;
    if (!commandQueue) {
      return true;
    }

    const auto* const begin = commandQueue->mCommandVec.begin();
    const auto* const end = commandQueue->mCommandVec.end();
    if (!begin || begin == end) {
      return true;
    }

    // The queue holds `WeakPtr<CUnitCommand>`.
    return begin->GetObjectPtr() == nullptr;
  }

  [[nodiscard]] bool HasMovedSincePrev(
    const Entity& entity
  ) noexcept
  {
    return entity.mVarDat.mCurTransform.pos_.x != entity.mVarDat.mLastTransform.pos_.x ||
      entity.mVarDat.mCurTransform.pos_.y != entity.mVarDat.mLastTransform.pos_.y ||
      entity.mVarDat.mCurTransform.pos_.z != entity.mVarDat.mLastTransform.pos_.z;
  }

  [[nodiscard]] moho::math::Vector3f EstimateAirAbortStopPosition(
    const Unit& unit
  ) noexcept
  {
    moho::math::Vector3f out = moho::math::Vector3f::Zero();
    unit.PredictAheadBomb(&out, 1.0f);
    return out;
  }

} // namespace

scfa::RType* CAiNavigatorAir::sType = nullptr;

CAiNavigatorAir::CAiNavigatorAir()
  : CAiNavigatorImpl()
  , mDestinationEntity{}
  , mCurrentTargetPos(moho::math::Vector3f::Zero())
  , mGoalPos(moho::math::Vector3f::Zero())
  , mTrackFormationTarget(0)
{}

CAiNavigatorAir::CAiNavigatorAir(
  Unit* const unit
)
  : CAiNavigatorImpl(unit)
  , mDestinationEntity{}
  , mCurrentTargetPos(moho::math::Vector3f::Zero())
  , mGoalPos(moho::math::Vector3f::Zero())
  , mTrackFormationTarget(0)
{}

CAiNavigatorAir::~CAiNavigatorAir()
{
  mDestinationEntity.ResetFromObject(nullptr);
}

/**
 * Loads base navigator state, destination weak link, current target, goal
 * position, and formation-tracking flag.
 */
void CAiNavigatorAir::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Read(scfa::RTypeOf<CAiNavigatorImpl>(), this, ownerRef);

  archive->Read(scfa::RTypeOf<WeakPtr<Entity>>(), &mDestinationEntity, ownerRef);
  archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCurrentTargetPos, ownerRef);
  archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mGoalPos, ownerRef);

  bool trackFormation = false;
  archive->ReadBool(&trackFormation);
  mTrackFormationTarget = trackFormation ? 1u : 0u;
}

/**
 * Saves base navigator state, destination weak link, current target, goal
 * position, and formation-tracking flag.
 */
void CAiNavigatorAir::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Write(scfa::RTypeOf<CAiNavigatorImpl>(), this, ownerRef);

  archive->Write(scfa::RTypeOf<WeakPtr<Entity>>(), &mDestinationEntity, ownerRef);
  archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCurrentTargetPos, ownerRef);
  archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mGoalPos, ownerRef);
  archive->WriteBool(mTrackFormationTarget != 0u);
}

void CAiNavigatorAir::SetGoal(
  const SAiNavigatorGoal& goal
)
{
  if (!mUnit || mUnit->IsUnitState(UNITSTATE_Attached)) {
    return;
  }

  mTrackFormationTarget = 0;
  mDestinationEntity.ResetFromObject(nullptr);

  // The chosen cell's centre at terrain/water height (COORDS_ToWorldPos), not
  // at the aircraft's own altitude.
  const SOCellPos goalCell = BuildGoalCell(goal);
  mGoalPos = COORDS_ToWorldPos(mUnit->SimulationRef->mMapData, goalCell, mUnit->GetFootprint());
  mCurrentTargetPos = mGoalPos;

  if (mUnit->UnitMotion) {
    ELayer targetLayer = static_cast<ELayer>(goal.aux4);
    if (targetLayer == LAYER_None) {
      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      if (blueprint && blueprint->Air.CanFly != 0u) {
        targetLayer = LAYER_Air;
      } else {
        targetLayer = mUnit->mVarDat.mLayerMask;
      }
    }
    mUnit->UnitMotion->SetTarget(mCurrentTargetPos, moho::math::Vector3f::Zero(), targetLayer);
  }

  mStatus = AINAVSTATUS_Steering;
#if SCFA_ARCH_64BIT // sim_TaskSleep
  TaskSleepWake(mOwnerThread);
#endif

  // Track the formation target while the unit belongs to a formation running a
  // Form* command.
  if (mIgnoreFormation == 0u) {
    IFormationInstance* const formation = mUnit->GetFormation();
    mTrackFormationTarget = static_cast<std::uint8_t>(formation != nullptr && formation->CommandIsForm());
  }
}

void CAiNavigatorAir::SetDestUnit(
  Entity* const destinationEntity
)
{
  mDestinationEntity.ResetFromObject(destinationEntity);
  UpdateCurrentTargetFromDestinationEntity();
}

void CAiNavigatorAir::AbortMove()
{
  if (mUnit && mUnit->UnitMotion) {
    const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
    if (blueprint && blueprint->Air.CanFly != 0u) {
      const moho::math::Vector3f stopPos = EstimateAirAbortStopPosition(*mUnit);
      mUnit->UnitMotion->Stop(&stopPos);
    } else if (blueprint) {
      // No acceleration or zero-speed gate. The speed sums
      // `(vz*vz + vy*vy) + vx*vx`, the braking distance is
      // `(10*speed)^2 / (MaxAcceleration*2)`, the velocity is turned into a
      // direction by `moho::math::Vector3f::Normalize` (zero below 1e-6), and
      // the unit is always stopped at `position + dir * braking`.
      moho::math::Vector3f direction = mUnit->GetVelocity();
      const float speedTimesTen =
        std::sqrt(((direction.z * direction.z) + (direction.y * direction.y)) + (direction.x * direction.x)) * 10.0f;
      const float brakingDistance = (speedTimesTen * speedTimesTen) / (blueprint->Physics.MaxAcceleration * 2.0f);
      (void)moho::math::Vector3f::Normalize(&direction);

      const moho::math::Vector3f& position = mUnit->GetPosition();
      const moho::math::Vector3f stopPos{
        position.x + (direction.x * brakingDistance),
        position.y + (direction.y * brakingDistance),
        position.z + (direction.z * brakingDistance),
      };
      mUnit->UnitMotion->Stop(&stopPos);
    } else {
      mUnit->UnitMotion->Stop(nullptr);
    }
  }

  mTrackFormationTarget = 0;
  CAiNavigatorImpl::AbortMove();
}

void CAiNavigatorAir::SetSpeedThroughGoal(
  const bool enabled
)
{
  if (!mUnit || !mUnit->AiSteering) {
    return;
  }

  mUnit->AiSteering->UseTopSpeed(true);
  mUnit->AiSteering->CalcAtTopSpeed1(enabled);
}

moho::math::Vector3f CAiNavigatorAir::GetCurrentTargetPos() const
{
  return mCurrentTargetPos;
}

moho::math::Vector3f CAiNavigatorAir::GetGoalPos() const
{
  if (mStatus == AINAVSTATUS_Steering) {
    return mGoalPos;
  }

  if (!mUnit) {
    return moho::math::Vector3f::Zero();
  }
  return mUnit->GetPosition();
}

bool CAiNavigatorAir::HasGoodPath() const
{
  return mStatus == AINAVSTATUS_Steering;
}

bool CAiNavigatorAir::FollowingLeader() const
{
  if (!mUnit || mUnit->GetFormation() == nullptr) {
    return false;
  }

  return FollowsLeader(*mUnit, mUnit->mInfoCache.mFormationLeadRef.GetObjectPtr());
}

bool CAiNavigatorAir::FollowsLeader(
  const Unit& unit,
  const Unit* const leader
) noexcept
{
  return leader != &unit;
}

void CAiNavigatorAir::IgnoreFormation(
  const bool ignore
)
{
  mIgnoreFormation = static_cast<std::uint8_t>(ignore);
  if (ignore) {
    mTrackFormationTarget = 0;
  }
}

bool CAiNavigatorAir::IsIgnoringFormation() const
{
  return mIgnoreFormation != 0;
}

bool CAiNavigatorAir::AtGoal() const
{
  if (!mUnit) {
    return false;
  }

  const SFootprint& footprint = mUnit->GetFootprint();
  const moho::math::Vector3f currentPos = mUnit->GetPosition();

  const std::int16_t currentCellX = GridCellCoord(currentPos.x, footprint.mSizeX);
  const std::int16_t currentCellZ = GridCellCoord(currentPos.z, footprint.mSizeZ);
  const std::int16_t goalCellX = GridCellCoord(mCurrentTargetPos.x, footprint.mSizeX);
  const std::int16_t goalCellZ = GridCellCoord(mCurrentTargetPos.z, footprint.mSizeZ);
  return currentCellX == goalCellX && currentCellZ == goalCellZ;
}

bool CAiNavigatorAir::CanPathTo(
  moho::math::Vector3f* outTargetPos,
  const SAiNavigatorGoal& goal
) const
{
  (void)outTargetPos;
  (void)goal;
  return true;
}

#if SCFA_ARCH_64BIT // sim_TaskSleep
/**
 * sim_TaskSleepCheck: a navigator that asked to sleep is on its way without the wake that comes with a goal.
 */
[[gnu::noinline]] static void ReportGoalWithoutWake(
  const CAiNavigatorAir& navigator
) noexcept
{
  static int sReported = 0;
  if (++sReported <= 20) {
    scfa::Warnf(
      "TASKSLEEP-CHECK: air navigator of unit 0x%08x has a goal without a wake",
      navigator.mUnit != nullptr ? static_cast<unsigned>(navigator.mUnit->GetEntityId()) : 0u
    );
  }
  navigator.mOwnerThread->mCheckAsleep = false;
}
#endif

int CAiNavigatorAir::Execute()
{
#if SCFA_ARCH_64BIT // sim_TaskSleep
  if (mStatus != AINAVSTATUS_Steering) {
    TaskSleepRequest(mOwnerThread); // without a goal every run returns here
    return 1;
  }
  if (mOwnerThread != nullptr && mOwnerThread->mCheckAsleep) {
    ReportGoalWithoutWake(*this);
  }
#endif
  if (mStatus != AINAVSTATUS_Steering || !mUnit) {
    return 1;
  }

  Entity* const destinationEntity = mDestinationEntity.GetObjectPtr();
  if (
    destinationEntity && destinationEntity->IsMobile() && HasMovedSincePrev(*destinationEntity) &&
    mUnit->IsInCategory("TARGETCHASER")
  ) {
    UpdateCurrentTargetFromDestinationEntity();
    return 1;
  }

  const SFootprint& footprint = mUnit->GetFootprint();
  const std::int16_t currentTargetCellX = GridCellCoord(mCurrentTargetPos.x, footprint.mSizeX);
  const std::int16_t currentTargetCellZ = GridCellCoord(mCurrentTargetPos.z, footprint.mSizeZ);
  const std::int16_t goalCellX = GridCellCoord(mGoalPos.x, footprint.mSizeX);
  const std::int16_t goalCellZ = GridCellCoord(mGoalPos.z, footprint.mSizeZ);

  if (
    mUnit->UnitMotion && mUnit->UnitMotion->AtTarget() &&
    static_cast<std::uint16_t>(currentTargetCellX) == static_cast<std::uint16_t>(goalCellX) &&
    static_cast<std::uint16_t>(currentTargetCellZ) == static_cast<std::uint16_t>(goalCellZ)
  ) {
    if (!mDestinationEntity.HasValue()) {
      mStatus = AINAVSTATUS_Idle;
      BroadcastEvent(AINAVEVENT_Succeeded);
      return 1;
    }

    UpdateCurrentTargetFromDestinationEntity();
    return 1;
  }

  if (mUnit->IsUnitState(UNITSTATE_Refueling)) {
    // `FocusEntityRef` is an *entity* weak ref, so the decoded pointer is an
    // `Entity*` and has to be narrowed before any `Unit` member is touched.
    //
    // The previous form decoded the slot straight to `Unit*`. That is a
    // different pointer: `Unit` is `IUnit, Entity`, so the Entity subobject is
    // not at the start and `IsUnit()` adjusts for it. Skipping the call left
    // every member access off by that adjustment. The formation lead a few
    // lines down does not need the narrowing, which is why only this site
    // narrows.
    Entity* const focusEntity = mUnit->FocusEntityRef.GetObjectPtr();
    Unit* const focusUnit = (focusEntity != nullptr) ? focusEntity->IsUnit() : nullptr;
    if (
      focusUnit && focusUnit->IsMobile() &&
      (focusUnit->IsDead() || focusUnit->DestroyQueued() || !IsUnitIdleState(*focusUnit) ||
       focusUnit->IsUnitState(UNITSTATE_MovingUp) || focusUnit->IsUnitState(UNITSTATE_MovingDown))
    ) {
      mStatus = AINAVSTATUS_Idle;
      BroadcastEvent(AINAVEVENT_Failed);
    }
  } else {
    UpdateCurrentTargetFromFormation();
  }

  return 1;
}

SOCellPos CAiNavigatorAir::BuildGoalCell(
  const SAiNavigatorGoal& goal
) const
{
  if (!mUnit) {
    return SOCellPos{};
  }

  const SFootprint& footprint = mUnit->GetFootprint();
  const moho::math::Vector3f unitPos = mUnit->GetPosition();

  return NearestGoalEdgeCell(
    goal, SOCellPos{GridCellCoord(unitPos.x, footprint.mSizeX), GridCellCoord(unitPos.z, footprint.mSizeZ)}
  );
}

void CAiNavigatorAir::ApplyCurrentTargetToMotion()
{
  if (!mUnit || !mUnit->UnitMotion) {
    return;
  }

  ELayer targetLayer = mUnit->mVarDat.mLayerMask;
  const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
  if (blueprint && blueprint->Air.CanFly != 0u) {
    targetLayer = LAYER_Air;
  }

  mUnit->UnitMotion->SetTarget(mCurrentTargetPos, moho::math::Vector3f::Zero(), targetLayer);
}

void CAiNavigatorAir::UpdateCurrentTargetFromDestinationEntity()
{
  Entity* const destinationEntity = mDestinationEntity.GetObjectPtr();
  if (!destinationEntity) {
    AbortMove();
    return;
  }

  if (mUnit && mUnit->UnitMotion) {
    mUnit->UnitMotion->SetTarget(
      destinationEntity->mVarDat.mCurTransform.pos_, moho::math::Vector3f::Zero(), LAYER_None
    );
  }
  mStatus = AINAVSTATUS_Steering;
#if SCFA_ARCH_64BIT // sim_TaskSleep
  TaskSleepWake(mOwnerThread);
#endif
}

void CAiNavigatorAir::UpdateCurrentTargetFromFormation()
{
  if (!mUnit || mTrackFormationTarget == 0u || mIgnoreFormation != 0u || mUnit->IsUnitState(UNITSTATE_Ferrying)) {
    return;
  }

  // Only a unit still in a formation, with a leader other than itself, keeps
  // tracking; anything else falls back to the goal.
  Unit* const leaderUnit =
    (mUnit->GetFormation() != nullptr) ? mUnit->mInfoCache.mFormationLeadRef.GetObjectPtr() : nullptr;
  if (leaderUnit == nullptr || leaderUnit == mUnit) {
    mTrackFormationTarget = 0;
    mCurrentTargetPos = mGoalPos;
    ApplyCurrentTargetToMotion();
    return;
  }

  // A leader without a navigator, or one that is not steering, leaves the
  // current target alone for this tick.
  if (leaderUnit->AiNavigator == nullptr || !leaderUnit->AiNavigator->HasGoodPath()) {
    return;
  }

  mCurrentTargetPos = mUnit->mInfoCache.mFormationHeadingHint;
  ApplyCurrentTargetToMotion();
}

namespace moho
{
  void CAiNavigatorAir::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAiNavigatorAir()), 0u);
  }

  struct CAiNavigatorAirConstruct : scfa::SerConstructHelper<CAiNavigatorAir>
  {};
} // namespace moho

namespace
{
  moho::CAiNavigatorAirConstruct gCAiNavigatorAirConstruct;
} // namespace

namespace moho
{
  struct CAiNavigatorAirSerializer : scfa::SerSaveLoadHelper<CAiNavigatorAir>
  {};
} // namespace moho

namespace
{
  moho::CAiNavigatorAirSerializer gCAiNavigatorAirSerializer;
} // namespace
