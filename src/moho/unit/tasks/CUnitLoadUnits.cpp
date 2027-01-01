// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitLoadUnits.h"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/algorithms/Sort.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/command/CmdDefs.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/misc/DiagnosticBudget.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/sim/SimSharedField.h"

namespace moho
{
  [[nodiscard]]
  bool
  PrepareMove(int moveFlags, Unit* unit, moho::math::Vector3f* inOutPos, scfa::Rect2f* outSkirtRect, bool useWholeMap);
} // namespace moho

namespace
{
  constexpr std::uint64_t kUnitStateMaskTransportLoading =
    (1ull << static_cast<std::uint32_t>(moho::UNITSTATE_TransportLoading));
  constexpr std::uint64_t kUnitStateMaskHoldingPattern =
    (1ull << static_cast<std::uint32_t>(moho::UNITSTATE_HoldingPattern));
  constexpr int kPickupTimeoutTicks = 300;
  constexpr std::uintptr_t kInvalidEntitySlot = 0x8u;

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] bool IsUsableUnitSlot(
    const moho::Unit* const unit
  ) noexcept
  {
    const std::uintptr_t raw = reinterpret_cast<std::uintptr_t>(unit);
    return raw != 0u && raw != kInvalidEntitySlot;
  }

  /**
   * Computes the transport-load metric for one pickup candidate as `mSizeX * mSizeY * mSizeZ * mAverageDensity` read
   * from the candidate unit's blueprint.
   */
  [[nodiscard]] float ComputePickUpInfoLoadMetric(
    const moho::SPickUpInfo& entry
  ) noexcept
  {
    const moho::Unit* const unit = entry.GetUnit();
    SCFA_ASSERT(unit != nullptr);
    const moho::RUnitBlueprint* const blueprint = unit != nullptr ? unit->GetBlueprint() : nullptr;
    SCFA_ASSERT(blueprint != nullptr);
    if (blueprint == nullptr) {
      return 0.0f;
    }

    return ((blueprint->mAverageDensity * blueprint->mSizeZ) * blueprint->mSizeY) * blueprint->mSizeX;
  }

  /**
   * Strict-weak-ordering predicate for the pickup-queue `fa::sort` in `CUnitLoadUnits::DoTask`. Orders pickup
   * candidates by descending transport-load metric (`sizeX*sizeY*sizeZ*averageDensity`).
   */
  [[nodiscard]] bool ComparePickUpInfoLoadMetricThenDistance(
    const moho::SPickUpInfo& lhs,
    const moho::SPickUpInfo& rhs
  ) noexcept
  {
    const float lhsMetric = ComputePickUpInfoLoadMetric(lhs);
    const float rhsMetric = ComputePickUpInfoLoadMetric(rhs);

    if (lhsMetric == rhsMetric) {
      return rhs.mDistanceSq > lhs.mDistanceSq;
    }
    return lhsMetric > rhsMetric;
  }

  void RunUnitScript(
    moho::Unit* const unit,
    const char* const scriptName
  )
  {
    if (unit == nullptr || scriptName == nullptr) {
      return;
    }

    (void)unit->RunScript(scriptName);
  }

  /**
   * `CUnitLoadUnits::DoTask`.
   */
  [[nodiscard]] bool IsEligiblePickupCandidate(
    const moho::Unit* const unit
  ) noexcept
  {
    if (!IsUsableUnitSlot(unit)) {
      return false;
    }

    if (unit->IsDead() || unit->DestroyQueued()) {
      return false;
    }

    if (unit->IsUnitState(moho::UNITSTATE_Attached) || unit->IsUnitState(moho::UNITSTATE_WaitingForTransport)) {
      return false;
    }

    return unit->GetFerryUnit() == nullptr;
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitLoadUnits::sType = nullptr;

  /**
   * Initializes one detached load-units task lane with empty pickup queue,
   * empty requested-unit set, and cleared runtime flags.
   */
  CUnitLoadUnits::CUnitLoadUnits()
    : CCommandTask()
    , mPickupQueue()
    , mRequestedUnits()
    , mPickupCenter{0.0f, 0.0f, 0.0f}
    , mReadyUnitCount(0)
    , mLoadedUnitCount(0)
    , mProcessingTicks(0)
    , mIsStagingPlatform(false)
    , mIsTeleporter(false)
    , mCompletedSuccessfully(false)
  {}

  /**
   * Initializes one parent-linked load-units task, copies requested units, binds transport mode flags, links unit-set
   * ownership in EntityDB, and starts transport-loading script/state.
   */
  CUnitLoadUnits::CUnitLoadUnits(
    CCommandTask* const parentTask,
    const EntitySetTemplate<Unit>& requestedUnits
  )
    : CCommandTask(parentTask)
    , mPickupQueue()
    , mRequestedUnits(requestedUnits)
    , mPickupCenter{0.0f, 0.0f, 0.0f}
    , mReadyUnitCount(0)
    , mLoadedUnitCount(0)
    , mProcessingTicks(0)
    , mIsStagingPlatform(false)
    , mIsTeleporter(false)
    , mCompletedSuccessfully(false)
  {
    if (mUnit == nullptr) {
      return;
    }

    if (mUnit->SimulationRef != nullptr && mUnit->SimulationRef->mEntityDB != nullptr) {
      mUnit->SimulationRef->mEntityDB->RegisterEntitySet(mRequestedUnits);
    }

    if (IAiTransport* const transport = mUnit->AiTransport; transport != nullptr) {
      mIsStagingPlatform = transport->TransportIsAirStagingPlatform();
      mIsTeleporter = transport->TransportIsTeleporter();
    }

    SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskTransportLoading);
    RunUnitScript(mUnit, "OnStartTransportLoading");
  }

  /**
   * Stops transport-loading task state, clears waiting-formation lanes, aborts pending pickup units on failure paths,
   * and finalizes dispatch result/status.
   */
  CUnitLoadUnits::~CUnitLoadUnits()
  {
    // Added in our engine implementation: reported first, as a script below can end the order, which deletes the task
    // that asked for this one.
    *mDispatchResult = static_cast<EAiResult>(2 - static_cast<int>(mCompletedSuccessfully));

    if (mUnit != nullptr) {
      RunUnitScript(mUnit, "OnStopTransportLoading");
      mUnit->FreeOgridRect();
      SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskTransportLoading);

      if (IAiTransport* const transport = mUnit->AiTransport; transport != nullptr) {
        transport->TransportClearWaitingFormation();

        if (!mCompletedSuccessfully) {
          RunUnitScript(mUnit, "OnTransportAborted");
          for (SPickUpInfo& pickupInfo : mPickupQueue) {
            Unit* const pickupUnit = pickupInfo.GetUnit();
            if (!IsUsableUnitSlot(pickupUnit)) {
              continue;
            }

            if (mProcessingTicks > kPickupTimeoutTicks) {
              transport->TransportRemovePickupUnit(pickupUnit, true);
            }

            Unit* const transportedBy = pickupUnit->GetTransportedBy();
            if (transportedBy != mUnit) {
              if (mProcessingTicks <= kPickupTimeoutTicks) {
                transport->TransportRemovePickupUnit(pickupUnit, true);
              }

              if (IAiNavigator* const navigator = pickupUnit->AiNavigator; navigator != nullptr) {
                navigator->AbortMove();
              }
            }
          }
        }
      }
    }
  }

  /**
   * Allocates one load-units task and forwards constructor arguments into
   * in-place construction.
   */
  void CUnitLoadUnits::Create(
    CCommandTask* const parentTask,
    const EntitySetTemplate<Unit>* const requestedUnits
  )
  {
    if (requestedUnits == nullptr) {
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitLoadUnits));
    if (!storage) {
      return;
    }

    try {
      ::new (storage) CUnitLoadUnits(parentTask, *requestedUnits);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Rebuilds pickup candidates, selects loadable units by transport slot availability, computes pickup center, and
   * submits pickup orders into transport AI.
   */
  void CUnitLoadUnits::DoTask()
  {
    if (mUnit == nullptr || mUnit->AiTransport == nullptr) {
      return;
    }

    IAiTransport* const transport = mUnit->AiTransport;

    mReadyUnitCount = 0;
    mProcessingTicks = 0;
    mPickupCenter = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mPickupQueue.clear();

    const EntitySetTemplate<Unit> loadedUnits = transport->TransportGetLoadedUnits(true);
    mLoadedUnitCount = static_cast<std::int32_t>(loadedUnits.Size());

    for (Entity* const unitSlot : mRequestedUnits.mVec) {
      Unit* const candidate = static_cast<Unit*>(unitSlot);
      if (!IsEligiblePickupCandidate(candidate)) {
        continue;
      }

      const moho::math::Vector3f& ownerPos = mUnit->GetPosition();
      const moho::math::Vector3f& candidatePos = candidate->GetPosition();
      const float dx = ownerPos.x - candidatePos.x;
      const float dy = ownerPos.y - candidatePos.y;
      const float dz = ownerPos.z - candidatePos.z;
      const float distanceSq = (dx * dx) + (dy * dy) + (dz * dz);
      mPickupQueue.push_back(SPickUpInfo(candidate, distanceSq));
    }

    // One `sort` over the pickup queue. DoTask inlines the `std::sort` entry and
    // calls the MSVC8 introsort driver directly, seeding the recursion budget
    // with the element count -- `fa::sort`'s own
    // `sort_impl(first, last, last - first, comp)`. That driver's insertion-sort
    // cutoff, ninther pivot and heap fallback decide where candidates with equal
    // keys land, so the modern `std::sort` would not reproduce the order.
    fa::sort(mPickupQueue.begin(), mPickupQueue.end(), ComparePickUpInfoLoadMetricThenDistance);

    EntitySetTemplate<Unit> unitsToPickup{};
    bool rejectedByCapacity = false;

    for (std::size_t index = 0; index < mPickupQueue.size();) {
      Unit* const candidate = mPickupQueue[index].GetUnit();
      if (!IsUsableUnitSlot(candidate) || candidate->IsDead()) {
        SPickUpInfo* const rejected = mPickupQueue.begin() + index;
        mPickupQueue.erase(rejected, rejected + 1);
        continue;
      }

      if (transport->TransportAssignSlot(candidate, -1)) {
        const moho::math::Vector3f& pos = candidate->GetPosition();
        mPickupCenter.x += pos.x;
        mPickupCenter.y += pos.y;
        mPickupCenter.z += pos.z;

        (void)unitsToPickup.Add(candidate);
        (void)mRequestedUnits.Remove(candidate);
        ++mReadyUnitCount;

        if (transport->TransportGetWaitingFormation() != nullptr) {
          transport->TransportRemoveFromWaitingList(candidate);
        }

        ++index;
      } else {
        SPickUpInfo* const rejected = mPickupQueue.begin() + index;
        mPickupQueue.erase(rejected, rejected + 1);
        rejectedByCapacity = true;
      }
    }

    if (
      rejectedByCapacity && !mIsTeleporter && !mIsStagingPlatform && !mUnit->IsUnitState(UNITSTATE_AssistMoving) &&
      !mUnit->IsUnitState(UNITSTATE_Ferrying) && !mUnit->IsUnitState(UNITSTATE_Guarding)
    ) {
      // GetArmyBrain, then CScriptObject::RunScript on the brain, not on the
      // unit.
      const bool* const destroyed = mDestroyFlag;
      (void)mUnit->ArmyRef->GetArmyBrain()->RunScript("OnTransportFull");
      // Added in our engine implementation: the script ended the order and deleted this task.
      if (IsTaskDestroyed(destroyed)) {
        return;
      }
    }

    if (mReadyUnitCount > 0) {
      if (mIsStagingPlatform) {
        mPickupCenter = mUnit->GetPosition();
      } else {
        const float invCount = 1.0f / static_cast<float>(mReadyUnitCount);
        mPickupCenter.x *= invCount;
        mPickupCenter.y *= invCount;
        mPickupCenter.z *= invCount;

        scfa::Rect2f moveSkirt{0.0f, 0.0f, 0.0f, 0.0f};
        const bool useWholeMap = (mUnit->ArmyRef != nullptr) && mUnit->ArmyRef->UseWholeMap();
        (void)PrepareMove(0, mUnit, &mPickupCenter, &moveSkirt, useWholeMap);

        scfa::Rect2i reservationRect{};
        const SCoordsVec2 pickupCenterXZ{mPickupCenter.x, mPickupCenter.z};
        (void)COORDS_ToGridRect(&reservationRect, pickupCenterXZ, mUnit->GetFootprint());
        mUnit->ReserveOgridRect(reservationRect);
      }

      transport->TransportAddPickupUnits(unitsToPickup, SCoordsVec2{mPickupCenter.x, mPickupCenter.z});

      if (mUnit->IsUnitState(UNITSTATE_Ferrying) || mUnit->IsUnitState(UNITSTATE_AssistMoving)) {
        for (Unit* const pickupUnit : unitsToPickup) {
          if (!IsUsableUnitSlot(pickupUnit)) {
            continue;
          }

          pickupUnit->AssignedTransportRef.ResetFromObject(mUnit);

          IAiNavigator* const navigator = pickupUnit->AiNavigator;
          if (navigator == nullptr) {
            continue;
          }

          if (
            mUnit->IsUnitState(UNITSTATE_Ferrying) && pickupUnit->IsUnitState(UNITSTATE_WaitForFerry) &&
            !pickupUnit->IsUnitState(UNITSTATE_TransportLoading)
          ) {
            navigator->AbortMove();
          } else {
            navigator->BroadcastResumeTaskEvent();
          }
        }

        mRequestedUnits.Clear();
        mPickupQueue.clear();
      }
    }

    if (
      !mRequestedUnits.Empty() && transport->TransportGetWaitingFormation() == nullptr &&
      (mIsStagingPlatform || mIsTeleporter)
    ) {
      transport->TransportGenerateWaitingFormationForUnits(mRequestedUnits);
    }
  }

  /**
   * Executes the transport-loading task state machine across prepare/wait/ start/process/complete phases, including
   * teleporter checks and retry transitions.
   */
  int CUnitLoadUnits::Execute()
  {
    if (mUnit == nullptr || mUnit->AiTransport == nullptr) {
      return -1;
    }

    IAiTransport* const transport = mUnit->AiTransport;

    if (mIsTeleporter) {
      const moho::math::Vector3f teleportDestination = transport->TransportGetTeleportDest();
      if (teleportDestination.x == 0.0f && teleportDestination.y == 0.0f && teleportDestination.z == 0.0f) {
        scfa::Logf("This teleporter has no teleport destination set. Cancelling teleportation task.");
        return -1;
      }
    }

    if (mUnit->mVarDat.mLayerMask == LAYER_Seabed) {
      return -1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing: {
      if (!mUnit->IsUnitState(UNITSTATE_AssistMoving) && !mUnit->IsUnitState(UNITSTATE_Ferrying)) {
        SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | kUnitStateMaskHoldingPattern);

        CUnitCommand* const ownerHeadCommand =
          mUnit->CommandQueue != nullptr ? mUnit->CommandQueue->GetCurrentCommand() : nullptr;
        for (Entity* const unitSlot : mRequestedUnits.mVec) {
          Unit* const candidate = static_cast<Unit*>(unitSlot);
          if (!IsUsableUnitSlot(candidate)) {
            continue;
          }

          if (
            candidate->IsDead() || candidate->IsBeingBuilt() || candidate->IsUnitState(UNITSTATE_Attached) ||
            candidate->DestroyQueued()
          ) {
            continue;
          }

          CUnitCommand* const candidateHeadCommand =
            candidate->CommandQueue != nullptr ? candidate->CommandQueue->GetCurrentCommand() : nullptr;
          if (candidateHeadCommand != ownerHeadCommand) {
            return 1;
          }
        }

        SIM_SharedWrite(mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~kUnitStateMaskHoldingPattern);
      }

      const bool* const destroyed = mDestroyFlag;
      DoTask();
      if (IsTaskDestroyed(destroyed)) {
        return 0;
      }
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Waiting: {
      if (!mUnit->IsMobile()) {
        mTaskState = NextTaskState(mTaskState);
        return 1;
      }

      // A non-zero count jumps straight past the probe; only a transport that
      // assigned nothing has to justify itself by having internal storage.
      //
      // `mLoadedUnitCount` is the wrong lane: it counts units already
      // physically attached, so it is zero on every fresh load. That made the
      // guard always reach `TransportHasAvailableStorage`, which is
      // `(stored + reserved) < Transport.StorageSlots` -- and every stock air
      // transport blueprint omits `StorageSlots`, leaving the ctor default of
      // 0. `(0 + 0) < 0` is false, so the task returned -1 on its first Waiting
      // tick, every time. Its destructor then cleared
      // `kUnitStateMaskTransportLoading`, and the cargo's `CUnitCallTransport`
      // sat in TASKSTATE_Preparing forever waiting for a flag that was already
      // gone -- the order stayed queued and nothing moved.
      if (mReadyUnitCount == 0 && !transport->TransportHasAvailableStorage()) {
        return -1;
      }

      if (mIsStagingPlatform || mIsTeleporter || !mUnit->mIsAir) {
        // `moho::math::Vector3::Compare(mCurTransform.pos, mLastTransform.pos)`,
        // which reports a *difference* -- so the move is only aborted while
        // the unit is still travelling. A stationary transport advances
        // straight to the next state with its navigator untouched.
        IAiNavigator* const navigator = mUnit->AiNavigator;
        if (navigator != nullptr && mUnit->mVarDat.mCurTransform.pos_ != mUnit->mVarDat.mLastTransform.pos_) {
          navigator->AbortMove();
        }

        mTaskState = NextTaskState(mTaskState);
        return 1;
      }

      const bool* const destroyed = mDestroyFlag;
      RunUnitScript(mUnit, "OnTransportOrdered");
      if (IsTaskDestroyed(destroyed)) {
        return 1;
      }

      if (mUnit->mVarDat.mLayerMask != LAYER_Air && !mUnit->IsUnitState(UNITSTATE_AssistMoving)) {
        const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
        if (blueprint != nullptr) {
          const moho::math::Vector3f& ownerPos = mUnit->GetPosition();
          const float dx = ownerPos.x - mPickupCenter.x;
          const float dz = ownerPos.z - mPickupCenter.z;
          const float distance = std::sqrt((dx * dx) + (dz * dz));
          // `fcompi` + `jbe`: a NaN distance counts as in range.
          if (!(distance > blueprint->AI.GuardScanRadius)) {
            mTaskState = NextTaskState(mTaskState);
            return 1;
          }
        }
      }

      const SOCellPos pickupCell = mUnit->GetFootprint().ToCellPos(mPickupCenter);
      SNavGoal pickupGoal(pickupCell);
      pickupGoal.mLayer = LAYER_Land;
      if (!NewMoveTask(pickupGoal, this, 0, nullptr, 1)) {
        return 1;
      }

      if (CUnitMotion* const motion = mUnit->UnitMotion; motion != nullptr) {
        motion->SetFacing(transport->TransportGetPickupFacing());
      }

      mTaskState = NextTaskState(mTaskState);
      return 1;
    }

    case TASKSTATE_Starting:
      transport->TransportAtPickupPosition();
      mTaskState = NextTaskState(mTaskState);
      return 1;

    case TASKSTATE_Processing: {
      if (mIsStagingPlatform) {
        if (transport->TransportGetPickupUnitCount() != 0u) {
          return 10;
        }

        mTaskState = NextTaskState(mTaskState);
        return 1;
      }

      ++mProcessingTicks;
      if (transport->TransportGetPickupUnitCount() != 0u && mProcessingTicks <= kPickupTimeoutTicks) {
        return 1;
      }

      mRequestedUnits = transport->TransportGetUnitsWaitingForPickup();

      if (!mRequestedUnits.Empty() && mIsTeleporter) {
        mTaskState = TASKSTATE_Preparing;
        return 1;
      }

      mCompletedSuccessfully = (mProcessingTicks <= kPickupTimeoutTicks);
      return -1;
    }

    case TASKSTATE_Complete: {
      bool loadedUnitsEmpty = false;
      if (transport != nullptr) {
        const EntitySetTemplate<Unit> loaded = transport->TransportGetLoadedUnits(true);
        loadedUnitsEmpty = loaded.Empty();
      }

      if (!loadedUnitsEmpty) {
        return 10;
      }

      // assignment, as in TASKSTATE_Processing.
      mRequestedUnits = transport->TransportGetUnitsWaitingForPickup();

      if (!mRequestedUnits.Empty()) {
        mTaskState = TASKSTATE_Preparing;
        return 1;
      }

      mCompletedSuccessfully = true;
      return -1;
    }

    default:
      return 1;
    }
  }

  /**
   * Loads base task state, pickup queue lanes, requested-unit set, pickup
   * center, counters, and transport mode flags from archive storage.
   */
  void CUnitLoadUnits::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);
    archive->Read(scfa::RTypeOf<fa::vector<moho::SPickUpInfo>>(), &mPickupQueue, ownerRef);
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mRequestedUnits, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mPickupCenter, ownerRef);
    archive->ReadInt(&mReadyUnitCount);
    archive->ReadInt(&mLoadedUnitCount);
    archive->ReadInt(&mProcessingTicks);
    archive->ReadBool(&mIsStagingPlatform);
    archive->ReadBool(&mIsTeleporter);
    archive->ReadBool(&mCompletedSuccessfully);
  }

  /**
   * Saves base task state, pickup queue lanes, requested-unit set, pickup
   * center, counters, and transport mode flags into archive storage.
   */
  void CUnitLoadUnits::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);
    archive->Write(scfa::RTypeOf<fa::vector<moho::SPickUpInfo>>(), &mPickupQueue, ownerRef);
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mRequestedUnits, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mPickupCenter, ownerRef);
    archive->WriteInt(mReadyUnitCount);
    archive->WriteInt(mLoadedUnitCount);
    archive->WriteInt(mProcessingTicks);
    archive->WriteBool(mIsStagingPlatform);
    archive->WriteBool(mIsTeleporter);
    archive->WriteBool(mCompletedSuccessfully);
  }
} // namespace moho

namespace moho
{
  struct CUnitLoadUnitsSerializer : scfa::SerSaveLoadHelper<CUnitLoadUnits>
  {};
} // namespace moho

namespace
{
  moho::CUnitLoadUnitsSerializer gCUnitLoadUnitsSerializer;
} // namespace
