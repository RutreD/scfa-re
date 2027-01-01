// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiNavigatorLand.h"

#include <cmath>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "moho/ai/IAiSteering.h"
#include "moho/ai/NavRangeStop.h"
#include "moho/path/PathAhead.h"
#include "moho/task/CTaskThread.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/Reflection.h"

#include <algorithm>

using namespace moho;

namespace moho
{
  /**
   * Footprint placement search; defined in CUnitCallTeleport.cpp, declared
   * here with the same shape as CAiBrain.cpp's declaration.
   */
  [[nodiscard]] bool TryBuildStructureAt(
    SCoordsVec2* const tryPos,
    const RUnitBlueprint* const blueprint,
    Sim* const sim,
    const int border,
    const bool wholeMap,
    const bool doCoerce,
    const bool useSkirt
  );
} // namespace moho

namespace
{
  struct SRect2i
  {
    std::int32_t x0;
    std::int32_t z0;
    std::int32_t x1;
    std::int32_t z1;
  };

  [[nodiscard]] bool IsRegularRect(
    const SRect2i& rect
  ) noexcept
  {
    return rect.x0 >= rect.x1 || rect.z0 >= rect.z1;
  }

  [[nodiscard]] bool RectsOverlapStrict(
    const SRect2i& lhs,
    const SRect2i& rhs
  ) noexcept
  {
    return lhs.x0 < rhs.x1 && rhs.x0 < lhs.x1 && lhs.z0 < rhs.z1 && rhs.z0 < lhs.z1;
  }

  /**
   * `fistp` (round to nearest), then `movsx word`.
   */
  [[nodiscard]] std::int32_t GridCoordFromWorldCenter(
    const float worldCoord,
    const std::uint8_t footprintSize
  ) noexcept
  {
    return static_cast<std::int16_t>(std::lrintf(worldCoord - (static_cast<float>(footprintSize) * 0.5f)));
  }

  /**
   * The goal anchor cell placed on the map surface by COORDS_ToWorldPos
   * (terrain, or the water plane for non-seabed footprints).
   */
  [[nodiscard]] moho::math::Vector3f GoalCellToWorldPos(
    const Unit& unit,
    const SAiNavigatorGoal& goal
  )
  {
    const SOCellPos cell{static_cast<std::int16_t>(goal.minX), static_cast<std::int16_t>(goal.minZ)};
    return COORDS_ToWorldPos(unit.SimulationRef->mMapData, cell, unit.GetFootprint());
  }

  [[nodiscard]] bool GoalMatchForSetGoalDedup(
    const SAiNavigatorGoal& lhs,
    const SAiNavigatorGoal& rhs
  ) noexcept
  {
    return lhs.minX == rhs.minX && lhs.minZ == rhs.minZ && lhs.maxX == rhs.maxX && lhs.maxZ == rhs.maxZ &&
      lhs.aux0 == rhs.aux0 && lhs.aux1 == rhs.aux1 && lhs.aux2 == rhs.aux2 && lhs.aux3 == rhs.aux3;
  }

  [[nodiscard]] bool IsSingleCellGoal(
    const SAiNavigatorGoal& goal
  ) noexcept
  {
    return goal.minX == (goal.maxX - 1) && goal.minZ == (goal.maxZ - 1);
  }

  [[nodiscard]] SAiNavigatorGoal BuildSingleCellGoal(
    const std::int32_t cellX,
    const std::int32_t cellZ
  ) noexcept
  {
    SAiNavigatorGoal goal{};
    goal.minX = cellX;
    goal.minZ = cellZ;
    goal.maxX = cellX + 1;
    goal.maxZ = cellZ + 1;
    return goal;
  }

  /**
   * Converts one world-space center position into the lower-left goal-cell
   * coordinate for the provided footprint dimensions (inlined in `Execute`).
   */
  [[nodiscard]] SOCellPos TargetWorldToCell(
    const moho::math::Vector3f& worldPos,
    const SFootprint& footprint
  ) noexcept
  {
    // Bare fistp, never __ftol: this rounds to nearest rather than truncating.
    // Same computation as SFootprint::ToCellPos.
    return footprint.ToCellPos(moho::math::Vector3f{worldPos.x, worldPos.y, worldPos.z});
  }

  /**
   * Converts a resolved XZ placement centre back into the lower-left cell of
   * the footprint standing there. Only `CAiNavigatorLand::SetGoal` calls it.
   */
  [[nodiscard]] SOCellPos PlacementToGoalCell(
    const SCoordsVec2& placement,
    const SFootprint& footprint
  ) noexcept
  {
    // Both coordinates go through bare fistp (round to nearest), as in
    // SFootprint::ToCellPos.
    return footprint.ToCellPos(moho::math::Vector3f{placement.x, 0.0f, placement.z});
  }

  /**
   * Whether the path navigator is in this state once its army's path queue had its turn of this tick.
   */
  [[nodiscard]] bool HasPathState(
    const CAiPathNavigator* const navigator,
    const EAiPathNavigatorState state
  )
  {
    if (navigator == nullptr) {
      return false;
    }
    PATH_BeforeNavigatorUse(*navigator); // Added in our engine implementation (sim_PathWorkLater)
    return navigator->mState == state;
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef objectRef = scfa::MakeDerivedRef(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, ownerRef);
  }
} // namespace

scfa::RType* CAiNavigatorLand::sType = nullptr;

CAiNavigatorLand::CAiNavigatorLand()
  : CAiNavigatorImpl()
  , mPathNavigator(nullptr)
  , mDestinationEntity{}
  , mGoal{}
{
  mGoal = BuildSingleCellGoal(0, 0);
}

CAiNavigatorLand::CAiNavigatorLand(
  Unit* const unit
)
  : CAiNavigatorImpl(unit)
  , mPathNavigator(nullptr)
  , mDestinationEntity{}
  , mGoal{}
{
  if (unit) {
    unit->GetBlueprint();
    mPathNavigator = new CAiPathNavigator(unit);
  }
}

CAiNavigatorLand::~CAiNavigatorLand()
{
  mDestinationEntity.ResetFromObject(nullptr);

  SCFA_NONVIRTUAL_DESTROY(delete mPathNavigator);
  mPathNavigator = nullptr;
}

/**
 * Loads base navigator state, owned path-navigator pointer, destination-unit
 * weak link, and goal rectangle payload.
 */
void CAiNavigatorLand::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Read(scfa::RTypeOf<CAiNavigatorImpl>(), this, ownerRef);

  CAiPathNavigator* loadedPathNavigator = nullptr;
  archive->ReadPointerOwned(&loadedPathNavigator, &ownerRef);

  CAiPathNavigator* const oldPathNavigator = mPathNavigator;
  mPathNavigator = loadedPathNavigator;
  if (oldPathNavigator) {
    SCFA_NONVIRTUAL_DESTROY(delete oldPathNavigator);
  }

  archive->Read(scfa::RTypeOf<WeakPtr<Entity>>(), &mDestinationEntity, ownerRef);
  archive->Read(scfa::RTypeOf<SAiNavigatorGoal>(), &mGoal, ownerRef);
}

/**
 * Saves base navigator state, owned path-navigator pointer,
 * destination-unit weak link, and goal rectangle payload.
 */
void CAiNavigatorLand::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Write(scfa::RTypeOf<CAiNavigatorImpl>(), this, ownerRef);

  WritePointerWithType(
    archive, mPathNavigator, scfa::RTypeOf<CAiPathNavigator>(), scfa::TrackedPointerState::Owned, ownerRef
  );
  archive->Write(scfa::RTypeOf<WeakPtr<Entity>>(), &mDestinationEntity, ownerRef);
  archive->Write(scfa::RTypeOf<SAiNavigatorGoal>(), &mGoal, ownerRef);
}

void CAiNavigatorLand::SetGoal(
  const SAiNavigatorGoal& goal
)
{
  if (mStatus == AINAVSTATUS_Thinking && GoalMatchForSetGoalDedup(goal, mGoal)) {
    return;
  }

  if (goal.minX == 0 && goal.minZ == 0) {
    return;
  }

  SAiNavigatorGoal finalGoal = goal;
  if (IsSingleCellGoal(goal)) {
    // A single-cell goal is moved to the nearest spot the unit's footprint
    // actually fits, searched outward from the cell's centre in steps of the
    // footprint's larger side.
    SOCellPos cell{static_cast<std::int16_t>(goal.minX), static_cast<std::int16_t>(goal.minZ)};
    const SFootprint& footprint = mUnit->GetFootprint();
    const moho::math::Vector3f center = COORDS_ToWorldPos(mUnit->SimulationRef->mMapData, cell, footprint);
    SCoordsVec2 placement{center.x, center.z};
    const int border = static_cast<int>(std::max(footprint.mSizeX, footprint.mSizeZ));
    if (
      TryBuildStructureAt(
        &placement, mUnit->GetBlueprint(), mUnit->SimulationRef, border, mUnit->ArmyRef->UseWholeMap(), false, false
      )
    ) {
      cell = PlacementToGoalCell(placement, footprint);
    }

    if (mStatus == AINAVSTATUS_Thinking && cell.x == mGoal.minX && cell.z == mGoal.minZ) {
      return;
    }
    finalGoal = BuildSingleCellGoal(cell.x, cell.z);
  }

  ApplyGoalAndStartPathing(finalGoal);
}

void CAiNavigatorLand::SetDestUnit(
  Entity* const destinationEntity
)
{
  if (!destinationEntity) {
    mDestinationEntity.ResetFromObject(nullptr);
    return;
  }

  const moho::math::Vector3f& targetPos = destinationEntity->mVarDat.mCurTransform.pos_;
  const std::int32_t cellX = static_cast<std::int32_t>(std::lrintf(targetPos.x - 0.5f));
  const std::int32_t cellZ = static_cast<std::int32_t>(std::lrintf(targetPos.z - 0.5f));
  SetGoal(BuildSingleCellGoal(cellX, cellZ));
  mDestinationEntity.ResetFromObject(destinationEntity);
}

void CAiNavigatorLand::SetSpeedThroughGoal(
  const bool enabled
)
{
  if (!mUnit || !mUnit->AiSteering) {
    return;
  }
  mUnit->AiSteering->CalcAtTopSpeed1(enabled);
}

moho::math::Vector3f CAiNavigatorLand::GetCurrentTargetPos() const
{
  if (!mPathNavigator) {
    return mUnit ? mUnit->GetPosition() : moho::math::Vector3f::Zero();
  }
  PATH_BeforeNavigatorUse(*mPathNavigator); // Added in our engine implementation (sim_PathWorkLater)
  return mPathNavigator->GetTargetPos();
}

moho::math::Vector3f CAiNavigatorLand::GetGoalPos() const
{
  if (mStatus == AINAVSTATUS_Idle || !mUnit) {
    return mUnit ? mUnit->GetPosition() : moho::math::Vector3f::Zero();
  }
  return GoalCellToWorldPos(*mUnit, mGoal);
}

bool CAiNavigatorLand::HasGoodPath() const
{
  return HasPathState(mPathNavigator, AIPATHNAVSTATE_HasPath);
}

bool CAiNavigatorLand::FollowingLeader() const
{
  return HasPathState(mPathNavigator, AIPATHNAVSTATE_FollowingLeader);
}

void CAiNavigatorLand::IgnoreFormation(
  const bool ignore
)
{
  mIgnoreFormation = static_cast<std::uint8_t>(ignore);
  NoteNavigatorInput();
}

bool CAiNavigatorLand::IsIgnoringFormation() const
{
  return mIgnoreFormation != 0u;
}

bool CAiNavigatorLand::AtGoal() const
{
  if (!mUnit) {
    return false;
  }

  const SFootprint& footprint = mUnit->GetFootprint();
  const moho::math::Vector3f pos = mUnit->GetPosition();

  const std::int32_t baseX = GridCoordFromWorldCenter(pos.x, footprint.mSizeX);
  const std::int32_t baseZ = GridCoordFromWorldCenter(pos.z, footprint.mSizeZ);
  const std::int32_t spanX = static_cast<std::int32_t>(footprint.mSizeX);
  const std::int32_t spanZ = static_cast<std::int32_t>(footprint.mSizeZ);

  const SRect2i unitRect{
    baseX - spanX,
    baseZ - spanZ,
    baseX + spanX,
    baseZ + spanZ,
  };

  const SRect2i goalRect{
    mGoal.minX,
    mGoal.minZ,
    mGoal.maxX,
    mGoal.maxZ,
  };

  if (IsRegularRect(goalRect) || IsRegularRect(unitRect)) {
    return false;
  }

  return RectsOverlapStrict(goalRect, unitRect);
}

bool CAiNavigatorLand::CanPathTo(
  moho::math::Vector3f* outTargetPos,
  const SAiNavigatorGoal& goal
) const
{
  if (!mUnit) {
    return false;
  }

  CAiPathNavigator tempPathNavigator{mUnit};
  tempPathNavigator.SetCurrentPosition(mUnit->GetPosition());
  return tempPathNavigator.CanPathTo(goal, outTargetPos);
}

void CAiNavigatorLand::Func1()
{
  if (!mPathNavigator) {
    return;
  }

  PATH_BeforeNavigatorUse(*mPathNavigator); // Added in our engine implementation (sim_PathWorkLater)
  if (mPathNavigator->mLeaderBusy == 0u) {
    NAV_AheadBeforeChange(*mPathNavigator); // Added in our engine implementation (sim_NavigatorsAhead)
    mPathNavigator->mRepathRequested = 1u;
  }
}

SNavPath* CAiNavigatorLand::GetNavPath() const
{
  if (mPathNavigator == nullptr) {
    return nullptr;
  }
  PATH_BeforeNavigatorUse(*mPathNavigator); // Added in our engine implementation (sim_PathWorkLater)
  return mPathNavigator->GetPath();
}

bool CAiNavigatorLand::NavigatorMakeIdle()
{
  // Sim-log trace of the owning unit's id.
  if (mUnit && mUnit->SimulationRef) {
    mUnit->SimulationRef->Logf(
      "  0x%08x->CAiNavigatorLand::NavigatorMakeIdle()\n", static_cast<std::uint32_t>(mUnit->GetEntityId())
    );
  }

  if (mStatus != AINAVSTATUS_Idle) {
    mStatus = AINAVSTATUS_Idle;
    NoteNavigatorInput();
  }

  if (mPathNavigator) {
    mPathNavigator->ResetPathState();
  }

  mDestinationEntity.ResetFromObject(nullptr);

  if (mUnit && mUnit->AiSteering) {
    mUnit->AiSteering->SetWaypoints(nullptr, 0);
  }

  return true;
}

int CAiNavigatorLand::Execute()
{
  if (mUnit && mUnit->SimulationRef) {
    mUnit->SimulationRef->Logf("0x%08x's nav tick.\n", static_cast<std::uint32_t>(mUnit->GetEntityId()));
  }

  if (!mUnit || !mPathNavigator) {
    return 1;
  }

#if SCFA_ARCH_64BIT
  // Added in our engine implementation (sim_TaskSleepCheck): a navigator that asked to sleep runs
  // again only after a wake (ApplyGoalAndStartPathing); one found moving without it means a wake is
  // missing.
  if (
    mOwnerThread != nullptr && mOwnerThread->mCheckAsleep && mStatus >= AINAVSTATUS_Thinking &&
    mStatus <= AINAVSTATUS_Steering
  ) {
    static int sReported = 0;
    if (++sReported <= 20) {
      scfa::Warnf(
        "TASKSLEEP-CHECK: land navigator of unit 0x%08x is %d without a wake",
        static_cast<unsigned>(mUnit->GetEntityId()),
        static_cast<int>(mStatus)
      );
    }
    mOwnerThread->mCheckAsleep = false;
  }
#endif

  if (mStatus < AINAVSTATUS_Thinking || mStatus > AINAVSTATUS_Steering) {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_TaskSleep): idle, every run until a goal (ApplyGoalAndStartPathing)
    // returns here and changes nothing, so the thread leaves the walk. Not while the sync log is on: each run
    // writes its line there.
    if (mUnit->SimulationRef != nullptr && !mUnit->SimulationRef->IsSyncLogOn()) {
      TaskSleepRequest(mOwnerThread);
    }
#endif
    return 1;
  }

  IAiSteering* const steering = mUnit->AiSteering;
  if (!steering) {
    return 1;
  }

  // Added in our engine implementation, flow-field pathing (NavRangeStop.h): a builder held by the crowd stops
  // once it can work, and a unit held by the crowd near a goal others reached counts as arrived.
  const bool crowdRules = SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing);
  if (
    crowdRules &&
    (NAV_InBuildRangeStop(*mUnit) || ((NAV_AssistSpread() & kCrowdArrival) != 0 && NAV_CrowdArrived(*mUnit, mGoal)))
  ) {
    NAV_ClearBuildRangeStop(*mUnit);
    NAV_ForgetWalk(*mUnit);
    NAV_NoteArrival(*mUnit, mGoal);
    steering->Stop();
    (void)NavigatorMakeIdle();
    BroadcastEvent(AINAVEVENT_Succeeded);
    return 1;
  }

  mPathNavigator->UpdateCurrentPosition(mUnit->GetPosition());
  const moho::math::Vector3f targetPos = mPathNavigator->GetTargetPos();

  // Sim-log traces of the two XZ positions.
  {
    const moho::math::Vector3f& unitPos = mUnit->GetPosition();
    mUnit->SimulationRef->Logf(
      "  currentpos=<%f,%f>\n", static_cast<double>(unitPos.x), static_cast<double>(unitPos.z)
    );
    mUnit->SimulationRef->Logf(
      "  targetPos=<%f,%f>\n", static_cast<double>(targetPos.x), static_cast<double>(targetPos.z)
    );
  }

  if (mPathNavigator->mState != AIPATHNAVSTATE_Thinking) {
    const moho::math::Vector3f currentWaypoint = steering->GetWaypoint();
    if (targetPos != currentWaypoint) {
      const SOCellPos targetCell = TargetWorldToCell(targetPos, mUnit->GetFootprint());
      steering->UseTopSpeed(mPathNavigator->IsCellInGoal(targetCell));

      if (mStatus == AINAVSTATUS_Thinking) {
        steering->CalcAtTopSpeed2(false);
      } else {
        steering->CalcAtTopSpeed2(mPathNavigator->mLastPathNodeIndex < 0);
      }

      steering->SetWaypoints(&targetPos, 1);
      mStatus = AINAVSTATUS_Steering;
      NoteNavigatorInput();
    }
  }

  if (mPathNavigator->mState <= AIPATHNAVSTATE_Failed) {
    steering->Stop();
    // The outcome is read before NavigatorMakeIdle, whose ResetPathState forces
    // the path state back to Idle.
    const EAiNavigatorEvent eventCode =
      (mPathNavigator->mState == AIPATHNAVSTATE_Idle) ? AINAVEVENT_Succeeded : AINAVEVENT_Failed;
    if (crowdRules) {
      NAV_ForgetWalk(*mUnit);
      if (eventCode == AINAVEVENT_Succeeded) {
        NAV_NoteArrival(*mUnit, mGoal);
      }
    }
    (void)NavigatorMakeIdle();
    BroadcastEvent(eventCode);
  }

  return 1;
}

void CAiNavigatorLand::ApplyGoalAndStartPathing(
  const SAiNavigatorGoal& goal
)
{
  mGoal = goal;
#if SCFA_ARCH_64BIT
  TaskSleepWake(mOwnerThread); // Added in our engine implementation (sim_TaskSleep): the status leaves idle below
#endif

  if (mPathNavigator) {
    mPathNavigator->ResetPathState();
    mPathNavigator->ConfigureGoal(goal, mIgnoreFormation != 0);
  }

  mStatus = AINAVSTATUS_Thinking;
  NoteNavigatorInput();

  if (mUnit && mPathNavigator) {
    mPathNavigator->SetCurrentPosition(mUnit->GetPosition());
    mPathNavigator->BeginThinking();
  }
}

namespace moho
{
  void CAiNavigatorLand::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAiNavigatorLand()), 0u);
  }

  struct CAiNavigatorLandConstruct : scfa::SerConstructHelper<CAiNavigatorLand>
  {};
} // namespace moho

namespace
{
  moho::CAiNavigatorLandConstruct gCAiNavigatorLandConstruct;
} // namespace

namespace moho
{
  struct CAiNavigatorLandSerializer : scfa::SerSaveLoadHelper<CAiNavigatorLand>
  {};
} // namespace moho

namespace
{
  moho::CAiNavigatorLandSerializer gCAiNavigatorLandSerializer;
} // namespace
