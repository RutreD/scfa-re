// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitCallTeleport.h"

#include <cmath>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "legacy/math/X87Math.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/path/SNavGoal.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  namespace
  {
    /**
     * Round a skirt-rect (Rect2f) outward by 1 into an ogrid cell rect:
     * floor(low-1) / ceil(high+1).
     */
    [[nodiscard]] scfa::Rect2i SkirtRectToCellRect(
      const scfa::Rect2f& skirt
    ) noexcept
    {
      scfa::Rect2i out{};
      out.x0 = fa::FloorToIntX87(skirt.x0 - 1.0f);
      out.x1 = fa::CeilToIntX87(skirt.x1 + 1.0f);
      out.z0 = fa::FloorToIntX87(skirt.z0 - 1.0f);
      out.z1 = fa::CeilToIntX87(skirt.z1 + 1.0f);
      return out;
    }

    /**
     * Footprint cell rect centered on `posXZ`.
     */
    [[nodiscard]] scfa::Rect2i FootprintCellRect(
      const RUnitBlueprint& blueprint,
      const SCoordsVec2& posXZ
    ) noexcept
    {
      const int fx0 = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(posXZ.x - static_cast<float>(blueprint.mFootprint.mSizeX) * 0.5f))
      );
      const int fz0 = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(posXZ.z - static_cast<float>(blueprint.mFootprint.mSizeZ) * 0.5f))
      );
      scfa::Rect2i out{};
      out.x0 = static_cast<std::int16_t>(fx0);
      out.z0 = static_cast<std::int16_t>(fz0);
      out.x1 = static_cast<std::int16_t>(fx0) + static_cast<int>(blueprint.mFootprint.mSizeX);
      out.z1 = static_cast<std::int16_t>(fz0) + static_cast<int>(blueprint.mFootprint.mSizeZ);
      return out;
    }
  } // namespace

  /**
   * Validates one structure footprint placement around `tryPos` against map bounds (STIMap::IsWithin) and occupancy
   * (func_LocationIsFree; and, when `doCoerce`, the coerced footprint/skirt cell rect via Sim::LocationIsFree).
   */
  [[nodiscard]] bool TryBuildStructureAt(
    SCoordsVec2* const tryPos,
    const RUnitBlueprint* const blueprint,
    Sim* const sim,
    const int border,
    const bool wholeMap,
    const bool doCoerce,
    const bool useSkirt
  )
  {
    const float borderf = static_cast<float>(border);
    COGrid* const grid = sim->mOGrid;
    SOccupationResult occupation{};

    moho::math::Vector3f initialProbe{};
    initialProbe.x = tryPos->x;
    initialProbe.y = 0.0f;
    initialProbe.z = tryPos->z;

    bool needSpiral = false;
    if (
      !sim->mMapData->IsWithin(initialProbe, borderf, wholeMap) ||
      !func_LocationIsFree(*blueprint, *grid, *tryPos, occupation)
    ) {
      needSpiral = true;
    } else if (doCoerce) {
      scfa::Rect2i loc{};
      if (useSkirt) {
        loc = SkirtRectToCellRect(blueprint->GetSkirtRect(*tryPos));
      } else {
        COORDS_ToGridRect(&loc, *tryPos, blueprint->mFootprint);
      }
      if (!Sim::LocationIsFree(sim, nullptr, &loc, 0)) {
        needSpiral = true;
      }
    }

    if (needSpiral) {
      // Expanding square-ring spiral. Edge rows probe every column (dj=1); interior
      // rows probe only the two ring endpoints (dj=2*upper). The in-bounds test uses
      // the ORIGINAL tryPos (a binary quirk), so it is constant across the search.
      int attempts = 0;
      int lower = -1;
      int upper = 1;
      int curAdj1 = -border;
      const int nBorder = -border;
      bool found = false;

      while (!found) {
        int curAdj2 = curAdj1;
        for (int i = lower; i <= upper && !found; ++i) {
          const int dj = (i == lower || i == upper) ? 1 : (2 * upper);
          const float curX = static_cast<float>(curAdj2);
          for (int j = lower; j <= upper; j += dj) {
            ++attempts;

            SCoordsVec2 candidate{};
            candidate.x = curX + tryPos->x;
            candidate.z = static_cast<float>(border * j) + tryPos->z;

            moho::math::Vector3f probe{};
            probe.x = tryPos->x;
            probe.y = 0.0f;
            probe.z = tryPos->z;

            if (
              sim->mMapData->IsWithin(probe, borderf, wholeMap) &&
              func_LocationIsFree(*blueprint, *grid, candidate, occupation)
            ) {
              if (!doCoerce) {
                found = true;
                break;
              }
              scfa::Rect2i cellRect = useSkirt ? SkirtRectToCellRect(blueprint->GetSkirtRect(candidate))
                                               : FootprintCellRect(*blueprint, candidate);
              if (Sim::LocationIsFree(sim, nullptr, &cellRect, 0)) {
                found = true;
                break;
              }
            }
          }
          curAdj2 += border;
        }
        if (found) {
          break;
        }

        curAdj1 += nBorder;
        ++upper;
        --lower;
        if (attempts >= 900) {
          return false;
        }
      }
    }

    tryPos->x = occupation.pos.x;
    tryPos->z = occupation.pos.z;
    return true;
  }

  [[nodiscard]]
  bool
  PrepareMove(int moveFlags, Unit* unit, moho::math::Vector3f* inOutPos, scfa::Rect2f* outSkirtRect, bool useWholeMap);
} // namespace moho

namespace
{
  constexpr std::uint64_t kUnitStateMaskTeleportPending = 0x0000000000000100ull;
  constexpr std::uint64_t kUnitStateMaskWaitingForTransport = 0x0000000000000080ull;
  constexpr std::uint64_t kUnitStateMaskTeleporting = 0x0000000000080000ull;
  constexpr std::int16_t kInvalidCellPosComponent = static_cast<std::int16_t>(0x8000);

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] bool IsZeroVector(
    const moho::math::Vector3f& value
  ) noexcept
  {
    return value.x == 0.0f && value.y == 0.0f && value.z == 0.0f;
  }

  [[nodiscard]] bool IsValidCellPos(
    const moho::SOCellPos& cellPos
  ) noexcept
  {
    return cellPos.x != kInvalidCellPosComponent && cellPos.z != kInvalidCellPosComponent;
  }

  [[nodiscard]] scfa::Rect2f ZeroRect2f() noexcept
  {
    return scfa::Rect2f{0.0f, 0.0f, 0.0f, 0.0f};
  }

  [[nodiscard]] scfa::Rect2i BuildOgridRectFromWorldPos(
    const moho::Unit* const unit,
    const moho::math::Vector3f& worldPos
  ) noexcept
  {
    const moho::SFootprint& footprint = unit->GetFootprint();
    const moho::SOCellPos cellPos = footprint.ToCellPos(worldPos);

    return scfa::Rect2i{
      static_cast<std::int32_t>(cellPos.x),
      static_cast<std::int32_t>(cellPos.z),
      static_cast<std::int32_t>(cellPos.x) + static_cast<std::int32_t>(footprint.mSizeX),
      static_cast<std::int32_t>(cellPos.z) + static_cast<std::int32_t>(footprint.mSizeZ),
    };
  }

  [[nodiscard]] int FailTeleportCallTaskTick(
    moho::CUnitCallTeleport* const task
  ) noexcept
  {
    if (task != nullptr && task->mTaskState == moho::TASKSTATE_Complete) {
      task->mCompletedSuccessfully = true;
    }
    return -1;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitCallTeleport::sType = nullptr;
  scfa::RType* CUnitTeleportTask::sType = nullptr;

  /**
   * Builds one ground-target payload from world position, clears entity-link
   * lanes, and resets target-point/mobile flags.
   */
  CAiTarget CUnitCallTeleport::BuildGroundTeleportTarget(
    const moho::math::Vector3f& worldPos
  ) noexcept
  {
    CAiTarget target{};
    target.targetType = EAiTargetType::AITARGET_Ground;
    target.targetEntity.ClearLinkState();
    target.position = worldPos;
    target.targetPoint = -1;
    target.targetIsMobile = false;
    return target;
  }

  /**
   * Runs teleport-call state transitions between pickup staging, attach move,
   * and teleport-task spawn while keeping O-grid occupancy state.
   */
  int CUnitCallTeleport::Execute()
  {
    if (mUnit->IsDead()) {
      return FailTeleportCallTaskTick(this);
    }

    Unit* const transportUnit = mTargetTransportUnit.GetObjectPtr();
    if (transportUnit == nullptr || transportUnit->IsDead()) {
      return FailTeleportCallTaskTick(this);
    }

    if (mTaskState != TASKSTATE_Preparing && !transportUnit->IsUnitState(UNITSTATE_TransportLoading)) {
      return FailTeleportCallTaskTick(this);
    }

    IAiTransport* const transport = transportUnit->AiTransport;
    moho::math::Vector3f teleportDestination = transport->TransportGetTeleportDest();
    if (IsZeroVector(teleportDestination)) {
      return FailTeleportCallTaskTick(this);
    }

    const bool isAssignedForPickup = transport->TransportIsUnitAssignedForPickup(mUnit);
    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (!transportUnit->IsUnitState(UNITSTATE_TransportLoading)) {
        return 10;
      }

      if (transportUnit->CommandQueue->GetCurrentCommand() != mUnit->CommandQueue->GetCurrentCommand()) {
        return 10;
      }

      mTaskState = NextTaskState(mTaskState);
      return 3;
    }

    case TASKSTATE_Waiting: {
      if (!isAssignedForPickup) {
        moho::math::Vector3f pickupPos = transportUnit->GetPosition();
        scfa::Rect2f moveSkirt = ZeroRect2f();
        const bool useWholeMap = mUnit->ArmyRef->UseWholeMap();
        if (!PrepareMove(0, mUnit, &pickupPos, &moveSkirt, useWholeMap)) {
          return -1;
        }

        mUnit->ReserveOgridRect(BuildOgridRectFromWorldPos(mUnit, pickupPos));
        mIsOccupying = true;
        if (!NewMoveTask(SNavGoal(mUnit->GetFootprint().ToCellPos(pickupPos)), this, 0, nullptr, 0)) {
          return 1;
        }
      }

      mTaskState = NextTaskState(mTaskState);
      return 1;
    }

    case TASKSTATE_Starting: {
      if (mIsOccupying) {
        mUnit->FreeOgridRect();
        mIsOccupying = false;
      }

      if (!isAssignedForPickup) {
        return 1;
      }

      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskWaitingForTransport
      );
      const SOCellPos attachCell = transport->TransportGetAttachPosition(mUnit);
      if (!IsValidCellPos(attachCell)) {
        return -1;
      }

      if (!NewMoveTask(SNavGoal(attachCell), this, 0, nullptr, 0)) {
        return 0;
      }
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Processing: {
      if (!transport->TransportIsTeleportBeaconReady()) {
        return 10;
      }

      const bool* const destroyed = mDestroyFlag;
      transport->TransportAttachUnit(mUnit);
      // Added in our engine implementation: a script of the attaching ended the order and deleted this task.
      if (IsTaskDestroyed(destroyed)) {
        return 1;
      }
      teleportDestination = transport->TransportGetTeleportDest();

      scfa::Rect2f moveSkirt = ZeroRect2f();
      const bool useWholeMap = mUnit->ArmyRef->UseWholeMap();
      (void)PrepareMove(0, mUnit, &teleportDestination, &moveSkirt, useWholeMap);

      mUnit->ReserveOgridRect(BuildOgridRectFromWorldPos(mUnit, teleportDestination));
      mIsOccupying = true;

      CAiTarget teleportTarget = BuildGroundTeleportTarget(teleportDestination);
      const VTransform& sourceTransform = mUnit->GetTransform();
      (void)CUnitTeleportTask::Create(&teleportTarget, this, transportUnit, &sourceTransform);

      mTaskState = NextTaskState(mTaskState);
      return 1;
    }

    default:
      return 1;
    }
  }

  CUnitCallTeleport::CUnitCallTeleport(
    CCommandTask* const parentTask,
    Unit* const targetUnit
  )
    : CCommandTask(parentTask)
    , mTargetTransportUnit(targetUnit)
  {
    mCompletedSuccessfully = false;
    mIsOccupying = false;

    if (mUnit) {
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskTeleportPending);
    }
  }

  /**
   * Clears call-teleport state flags on the owner unit, removes transport waiting/pickup links when needed, publishes
   * dispatch result, and unlinks the weak transport-unit lane.
   */
  CUnitCallTeleport::~CUnitCallTeleport()
  {
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTeleportPending);
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskWaitingForTransport
    );

    if (mIsOccupying) {
      mUnit->FreeOgridRect();
      mIsOccupying = false;
    }

    Unit* const transportUnit = mTargetTransportUnit.GetObjectPtr();
    if (transportUnit != nullptr && transportUnit->AiTransport != nullptr && !transportUnit->IsDead()) {
      transportUnit->AiTransport->TransportRemoveFromWaitingList(mUnit);
    }

    if (
      !mCompletedSuccessfully && transportUnit != nullptr && transportUnit->AiTransport != nullptr &&
      !transportUnit->IsDead()
    ) {
      transportUnit->AiTransport->TransportRemovePickupUnit(mUnit, true);
    }

    *mDispatchResult = static_cast<EAiResult>(2 - static_cast<int>(mCompletedSuccessfully));
    mTargetTransportUnit.UnlinkFromOwnerChain();
  }

  /**
   * Allocates one teleport execution task and forwards constructor arguments
   * into in-place construction.
   */
  CUnitTeleportTask* CUnitTeleportTask::Create(
    CAiTarget* const target,
    CCommandTask* const parentTask,
    Unit* const teleportBeaconUnit,
    const VTransform* const sourceTransform
  )
  {
    void* const storage = ::operator new(sizeof(CUnitTeleportTask));
    if (!storage) {
      return nullptr;
    }

    try {
      return ::new (storage) CUnitTeleportTask(parentTask, *target, teleportBeaconUnit, *sourceTransform);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Default-constructs one teleport task for the reflection factory.
   */
  CUnitTeleportTask::CUnitTeleportTask()
  {
    mTarget.targetType = static_cast<EAiTargetType>(0);
    mTarget.targetEntity = WeakPtr<Entity>{};
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;
    mTeleportBeaconUnit = WeakPtr<Unit>{};
  }

  /**
   * Initializes one teleport execution task with copied target payload,
   * weak-linked beacon lane, and source orientation snapshot.
   */
  CUnitTeleportTask::CUnitTeleportTask(
    CCommandTask* const parentTask,
    const CAiTarget& target,
    Unit* const teleportBeaconUnit,
    const VTransform& sourceTransform
  )
    : CCommandTask(parentTask)
    , mTarget(target)
    , mTeleportBeaconUnit(teleportBeaconUnit)
    , mOrientation(sourceTransform.orient_)
  {
    if (mUnit && mUnit->AiNavigator) {
      mUnit->AiNavigator->AbortMove();
    }
  }

  /**
   * Clears unit teleport state, publishes dispatch result, restores motion
   * collision processing, and unlinks beacon weak references.
   */
  CUnitTeleportTask::~CUnitTeleportTask()
  {
    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTeleporting);

    if (mTaskState == TASKSTATE_Starting) {
      *mDispatchResult = static_cast<EAiResult>(1);
    } else {
      *mDispatchResult = static_cast<EAiResult>(2);
      (void)mUnit->RunScript("OnFailedTeleport");
    }

    if (CUnitMotion* const unitMotion = mUnit->UnitMotion; unitMotion != nullptr) {
      unitMotion->mProcessSurfaceCollision = true;
    }

    mTeleportBeaconUnit.UnlinkFromOwnerChain();
  }

  /**
   * Runs teleport execution state transitions, validating beacon readiness, reserving teleport placement viability, and
   * dispatching script callback payloads for teleport application.
   */
  int CUnitTeleportTask::Execute()
  {
    if (mTaskState != TASKSTATE_Preparing) {
      if (mTaskState == TASKSTATE_Waiting) {
        Unit* const beaconUnit = mTeleportBeaconUnit.GetObjectPtr();
        // The second test is IUnit slot 11 (`DestroyQueued`).
        if (beaconUnit != nullptr && !beaconUnit->IsDead() && !beaconUnit->DestroyQueued()) {
          const bool readyForFinalize = (mUnit == beaconUnit) || (beaconUnit->AiTransport == nullptr) ||
            beaconUnit->AiTransport->TransportIsTeleportBeaconReady();
          if (readyForFinalize) {
            if (mUnit != nullptr && mUnit->IsUnitState(UNITSTATE_Immobile)) {
              return 1;
            }

            mTaskState = NextTaskState(mTaskState);
          }
        }
      }

      return -1;
    }

    const moho::math::Vector3f teleportTargetPos = mTarget.GetTargetPosGun(false);
    SCoordsVec2 tryPos{};
    tryPos.x = teleportTargetPos.x;
    tryPos.z = teleportTargetPos.z;

    const SFootprint& footprint = mUnit->GetFootprint();
    int border = static_cast<int>(footprint.mSizeZ);
    if (static_cast<int>(footprint.mSizeX) > border) {
      border = static_cast<int>(footprint.mSizeX);
    }

    if (!TryBuildStructureAt(&tryPos, mUnit->GetBlueprint(), mUnit->SimulationRef, border, true, false, false)) {
      return -1;
    }

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskTeleporting);

    Unit* const beaconUnit = mTeleportBeaconUnit.GetObjectPtr();
    if (beaconUnit == nullptr || beaconUnit->IsDead()) {
      return -1;
    }

    const LuaPlus::LuaObject orientationObject =
      SCR_ToLua<moho::math::Quaternion<float>>(mUnit->SimulationRef->mLuaState, mOrientation);

    moho::math::Vector3f teleportScriptPos{};
    teleportScriptPos.x = tryPos.x;
    teleportScriptPos.y = 0.0f;
    teleportScriptPos.z = tryPos.z;
    const LuaPlus::LuaObject positionObject =
      SCR_ToLua<moho::math::Vector3<float>>(mUnit->SimulationRef->mLuaState, teleportScriptPos);
    const LuaPlus::LuaObject beaconObject = beaconUnit->GetLuaObject();

    const bool* const destroyed = mDestroyFlag;
    mUnit->RunScriptOnTeleportUnit(beaconObject, positionObject, orientationObject);
    // Added in our engine implementation: the script ended the order and deleted this task.
    if (IsTaskDestroyed(destroyed)) {
      return 1;
    }
    mTaskState = NextTaskState(mTaskState);
    return 1;
  }

  /**
   * Loads teleport-execution task state from an archive in binary lane order: 1. base `CCommandTask` subobject (by
   * reflected type). 2. `CAiTarget mTarget` slot (by reflected type). 3.
   */
  void CUnitTeleportTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->Read(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTeleportBeaconUnit, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Quaternion<float>>(), &mOrientation, ownerRef);
  }

  /**
   * Writes teleport-execution task state to an archive in binary lane order: 1. base `CCommandTask` subobject (by
   * reflected type). 2. `CAiTarget mTarget` slot (by reflected type). 3.
   */
  void CUnitTeleportTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);
    archive->Write(scfa::RTypeOf<moho::CAiTarget>(), &mTarget, ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mTeleportBeaconUnit, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Quaternion<float>>(), &mOrientation, ownerRef);
  }

  /**
   * Loads base command-task state plus teleport-task weak-unit and status
   * flags from archive data.
   */
  void CUnitCallTeleport::MemberDeserialize(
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
    archive->ReadBool(&mCompletedSuccessfully);
    archive->ReadBool(&mIsOccupying);
  }

  /**
   * Saves base command-task state plus teleport-task weak-unit and status
   * flags into archive data.
   */
  void CUnitCallTeleport::MemberSerialize(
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
    archive->WriteBool(mCompletedSuccessfully);
    archive->WriteBool(mIsOccupying);
  }

  namespace
  {
    // -- MSVC's own compiler-generated dynamic initializer for this global
    CUnitTeleportTaskSerializer gCUnitTeleportTaskSerializer;

    struct CUnitTeleportTaskSerializerBootstrap
    {
      CUnitTeleportTaskSerializerBootstrap()
      {
        register_CUnitTeleportTaskSerializer();
      }
    };

    CUnitTeleportTaskSerializerBootstrap gCUnitTeleportTaskSerializerBootstrap;
  } // namespace

  /**
   * Forces this translation unit's global `CUnitTeleportTaskSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_CUnitTeleportTaskSerializer()
  {
    (void)gCUnitTeleportTaskSerializer;
  }
} // namespace moho

namespace scfa
{

} // namespace scfa

namespace moho
{
  struct CUnitCallTeleportSerializer : scfa::SerSaveLoadHelper<CUnitCallTeleport>
  {};
} // namespace moho

namespace
{
  moho::CUnitCallTeleportSerializer gCUnitCallTeleportSerializer;
} // namespace
