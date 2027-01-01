// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitPodAssist.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IAiTransport.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/EntityFastVectorReflection.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitReclaimTask.h"
#include "moho/unit/tasks/CUnitRepairTask.h"
#include "moho/sim/SimSharedField.h"

namespace
{

  [[nodiscard]] moho::IAiCommandDispatchImpl* AsDispatchImpl(
    moho::CCommandTask* const dispatchTask
  ) noexcept
  {
    return static_cast<moho::IAiCommandDispatchImpl*>(dispatchTask);
  }

  /**
   * The attach approach aims ten ticks of host motion ahead of the bone, so a
   * pod chasing a moving host converges instead of trailing it.
   */
  constexpr float kAttachApproachLeadTicks = 10.0f;
  /**
   * Distance at which the pod counts as having reached the bone.
   */
  constexpr float kAttachContactDistance = 0.5f;

  [[nodiscard]] moho::ETaskState NextTaskState(
    const moho::ETaskState state
  ) noexcept
  {
    return static_cast<moho::ETaskState>(static_cast<std::int32_t>(state) + 1);
  }

  [[nodiscard]] float DistanceSquared(
    const moho::math::Vector3f& a,
    const moho::math::Vector3f& b
  ) noexcept
  {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return (dx * dx) + (dy * dy) + (dz * dz);
  }

  void DispatchRepairTask(
    moho::CUnitPodAssist* const task,
    moho::Unit* const targetUnit,
    const bool isSiloBuild
  )
  {
    moho::CUnitRepairTask::Allocate(AsDispatchImpl(task->mDispatchTask), targetUnit, isSiloBuild);
  }

  void DispatchReclaimTask(
    moho::CUnitPodAssist* const task,
    moho::Entity* const targetEntity
  )
  {
    moho::CAiTarget target{};
    (void)target.UpdateTarget(targetEntity);
    IssueReclaimTask(task->mDispatchTask, target);
  }

  [[nodiscard]] moho::Unit* ResolveFocusUnit(
    moho::Unit* const unit
  ) noexcept
  {
    if (unit == nullptr) {
      return nullptr;
    }

    moho::Entity* const focusEntity = unit->GetFocusEntity();
    return (focusEntity != nullptr) ? focusEntity->IsUnit() : nullptr;
  }

  [[nodiscard]] bool IsEligibleNearbyAssistCandidate(
    moho::Unit* const ownerUnit,
    moho::Unit* const candidateUnit
  )
  {
    if (ownerUnit == nullptr || candidateUnit == nullptr) {
      return false;
    }

    if (candidateUnit == ownerUnit || candidateUnit->IsDead()) {
      return false;
    }

    // Such a unit can still become the chosen target indirectly, by being some
    // other candidate's focus entity.
    if (candidateUnit->IsUnitState(moho::UNITSTATE_BeingReclaimed)) {
      return false;
    }

    if (
      ownerUnit->ArmyRef == nullptr || candidateUnit->SimulationRef == nullptr ||
      candidateUnit->SimulationRef->mMapData == nullptr
    ) {
      return false;
    }

    if (!candidateUnit->SimulationRef->mMapData->IsWithin(
          candidateUnit->mVarDat.mCurTransform.pos_, 1.0f, ownerUnit->ArmyRef->UseWholeMap()
        )) {
      return false;
    }

    if (candidateUnit->mVarDat.mCurTransform.pos_ != candidateUnit->mVarDat.mLastTransform.pos_) {
      return false;
    }

    const moho::CArmyImpl* const ownerArmy = ownerUnit->ArmyRef;
    const moho::CArmyImpl* const candidateArmy = candidateUnit->ArmyRef;
    return candidateArmy == ownerArmy || ownerArmy->GetAllianceWith(candidateArmy) == moho::ALLIANCE_Ally;
  }

  [[nodiscard]] moho::Unit* ResolveAssistDistanceTarget(
    moho::Unit* const candidateUnit
  ) noexcept
  {
    if (candidateUnit == nullptr) {
      return nullptr;
    }

    if (!candidateUnit->IsUnitState(moho::UNITSTATE_BeingReclaimed)) {
      if (!candidateUnit->IsBeingBuilt() && candidateUnit->mVarDat.mHealth >= candidateUnit->mVarDat.mMaxHealth) {
        if (moho::Unit* const focusUnit = ResolveFocusUnit(candidateUnit); focusUnit != nullptr) {
          return focusUnit;
        }

        if (
          !candidateUnit->IsUnitState(moho::UNITSTATE_Enhancing) &&
          !candidateUnit->IsUnitState(moho::UNITSTATE_SiloBuildingAmmo)
        ) {
          return nullptr;
        }
      }
    }

    return candidateUnit;
  }

  /**
   * Sphere query over the owner's guard-scan radius.
   */
  void GatherNearbyAssistUnits(
    moho::Unit* const ownerUnit,
    scfa::core::FastVectorN<moho::CollisionResult, 10>& outHits
  )
  {
    if (ownerUnit == nullptr || ownerUnit->SimulationRef == nullptr || ownerUnit->SimulationRef->mOGrid == nullptr) {
      return;
    }

    const moho::RUnitBlueprint* const blueprint = ownerUnit->GetBlueprint();
    if (blueprint == nullptr) {
      return;
    }

    moho::math::Sphere3f scanSphere{};
    scanSphere.Center = ownerUnit->GetPosition();
    scanSphere.Radius = blueprint->AI.GuardScanRadius;

    ownerUnit->SimulationRef->mOGrid->ForAllEntitiesIterator(outHits, moho::ENTITYTYPE_Unit, scanSphere);
  }

} // namespace

namespace moho
{
  scfa::RType* CUnitPodAssist::sType = nullptr;

  /**
   * `CUnitPodAssistTypeInfo::NewRef` and its `CtrRef` sibling: only the dispatch lane and the assist link are
   * written. Default-constructs one task for the reflection factory.
   */
  CUnitPodAssist::CUnitPodAssist()
  {
    mDispatchTask = nullptr;
    mAssistTarget = WeakPtr<Unit>{};
  }

  CUnitPodAssist::CUnitPodAssist(
    CCommandTask* const dispatchTask
  )
    : CCommandTask(dispatchTask)
    , mDispatchTask(dispatchTask)
    , mAssistTarget{}
  {
    if (mUnit != nullptr) {
      SIM_SharedWrite(
        mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_AssistingCommander)
      );
    }

    Unit* const creatorUnit = (mUnit != nullptr) ? mUnit->CreatorRef.GetObjectPtr() : nullptr;
    mAssistTarget.ResetFromObject(creatorUnit);

    bool detachAssistTarget = true;
    Unit* const assistTarget = mAssistTarget.GetObjectPtr();
    if (assistTarget != nullptr) {
      detachAssistTarget = !assistTarget->IsInCategory("PODSTAGINGPLATFORM");
    }

    if (detachAssistTarget) {
      mAssistTarget.ResetFromObject(nullptr);
    }

    mTaskState = TASKSTATE_Waiting;
  }

  CUnitPodAssist* CUnitPodAssist::Create(
    CCommandTask* const dispatchTask
  )
  {
    return new CUnitPodAssist(dispatchTask);
  }

  CUnitPodAssist::~CUnitPodAssist()
  {
    Kill();
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_AssistingCommander)
    );
    mAssistTarget.UnlinkFromOwnerChain();
  }

  /**
   * Each tick, first tries to hand the pod some assist work; failing that, runs the four-step docking sequence that
   * returns the pod to its host — claim a pickup slot, fly to the attach bone (leading the host's motion), and attach.
   */
  int CUnitPodAssist::Execute()
  {
    Unit* const unit = mUnit;
    if (unit->IsDead() || unit->DestroyQueued()) {
      return -1;
    }

    // A mobile pod needs a live host with transport AI to dock into; a static
    // one (a build pod welded to its factory) has no host to check.
    Unit* host = nullptr;
    if (unit->IsMobile()) {
      host = mAssistTarget.GetObjectPtr();
      if (host == nullptr || host->IsDead() || host->AiTransport == nullptr) {
        return -1;
      }
    }

    // Another command is already queued behind this one: let it through.
    if (HasNextCommand()) {
      return -1;
    }

    if (unit->IsInCategory("STATIONASSISTPOD")) {
      if (!unit->IsMobile()) {
        // Welded pods never dock; they only ever look for work.
        (void)TryIssueNearbyAssistTask();
        return 1;
      }

      if (mTaskState != TASKSTATE_Preparing && TryIssueNearbyAssistTask()) {
        return 1;
      }
    } else if (mTaskState != TASKSTATE_Preparing && TryIssueFocusedAssistTask()) {
      return 1;
    }

    switch (mTaskState) {
    case TASKSTATE_Preparing:
      mTaskState = NextTaskState(mTaskState);
      return 3;

    case TASKSTATE_Waiting: {
      // Ask the host for a pickup slot for this one pod.
      EntitySetTemplate<Unit> pickupSet{};
      (void)pickupSet.Add(unit);

      if (!host->AiTransport->TransportAssignSlot(unit, -1)) {
        mAssistTarget.UnlinkFromOwnerChain();
        return -1;
      }

      const moho::math::Vector3f& hostPos = host->GetPosition();
      host->AiTransport->TransportAddPickupUnits(pickupSet, SCoordsVec2{hostPos.x, hostPos.z});
      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Starting: {
      IAiTransport* const transport = host->AiTransport;

      // Steer at where the attach bone will be, not where it is: the host may
      // be moving, so the bone position is led by ten ticks of its velocity.
      const moho::math::Vector3f attachPos = transport->TransportGetAttachBonePosition(unit);
      const moho::math::Vector3f hostVelocity = host->GetVelocity();
      const moho::math::Vector3f leadPos{
        attachPos.x + (hostVelocity.x * kAttachApproachLeadTicks),
        attachPos.y + (hostVelocity.y * kAttachApproachLeadTicks),
        attachPos.z + (hostVelocity.z * kAttachApproachLeadTicks)
      };
      const moho::math::Vector3f attachFacing = transport->TransportGetAttachFacing(unit);

      unit->UnitMotion->SetTarget(leadPos, attachFacing, LAYER_Land);
      unit->UnitMotion->mHeight = attachPos.y;

      // Keep flying until the pod is on the bone (or has settled onto land).
      const moho::math::Vector3f& unitPos = unit->GetPosition();
      // This inline sums `(dz*dz + dy*dy) + dx*dx`, and `fcompi 0.5, d` / `ja`
      // only finishes on a strictly closer pod -- an unordered distance keeps
      // flying.
      const float dx = attachPos.x - unitPos.x;
      const float dy = attachPos.y - unitPos.y;
      const float dz = attachPos.z - unitPos.z;
      const float distanceToBone = std::sqrt(((dz * dz) + (dy * dy)) + (dx * dx));
      if (!(kAttachContactDistance > distanceToBone) && unit->mVarDat.mLayerMask != LAYER_Land) {
        return 1;
      }

      mTaskState = NextTaskState(mTaskState);
      return 0;
    }

    case TASKSTATE_Processing: {
      // On the bone: hand the pod to the host and release the height hold.
      const bool* const destroyed = mDestroyFlag;
      host->AiTransport->TransportAttachUnit(unit);
      unit->UnitMotion->SetFacing(moho::math::Vector3f{0.0f, 0.0f, 0.0f});
      unit->UnitMotion->mHeight = scfa::pInf;
      if (!IsTaskDestroyed(destroyed)) {
        mTaskState = NextTaskState(mTaskState);
      }
      return 1;
    }

    case TASKSTATE_Complete:
      // Docked. Idle here until something gives the pod new work.
      return 10;

    default:
      return 1;
    }
  }

  /**
   * Stops active pod-assist motion/transport work, rebinds expired assist target weak-link to creator when needed, and
   * returns this task to preparing state.
   */
  void CUnitPodAssist::Kill()
  {
    // Added in our engine implementation: a pod that dies here loses its orders at once, and this task with them.
    Unit* const pod = mUnit;
    const bool* const destroyed = mDestroyFlag;
    if (mUnit->IsMobile()) {
      Unit* const creatorUnit = mUnit->GetCreator();
      if (creatorUnit == nullptr || creatorUnit->IsDead()) {
        mUnit->Kill(nullptr, "", 0.0f);
      } else {
        Unit* const assistTarget = mAssistTarget.GetObjectPtr();
        if (assistTarget == nullptr || assistTarget->IsDead()) {
          mAssistTarget.Set(creatorUnit);
        } else {
          if (mUnit->GetTransportedBy() == assistTarget) {
            IAiTransport* const targetTransport = assistTarget->AiTransport;
            if (targetTransport != nullptr) {
              (void)targetTransport->TransportDetachUnit(mUnit);
            }
          } else {
            IAiTransport* const targetTransport = assistTarget->AiTransport;
            if (targetTransport != nullptr) {
              targetTransport->TransportRemovePickupUnit(mUnit, true);
            }
          }
        }
      }

      if (pod->UnitMotion != nullptr) {
        pod->UnitMotion->Stop(nullptr);
        pod->UnitMotion->mHeight = scfa::pInf;
      }

      if (!IsTaskDestroyed(destroyed)) {
        mTaskState = TASKSTATE_Preparing;
      }
    }
  }

  /**
   * Returns true when owner command queue has at least two entries and the
   * next entry resolves to a live command object.
   */
  bool CUnitPodAssist::HasNextCommand() const
  {
    const fa::vector<WeakPtr<CUnitCommand>>& commands = mUnit->CommandQueue->mCommandVec;
    if (commands.size() < 2u) {
      return false;
    }

    return commands[1].GetObjectPtr() != nullptr;
  }

  /**
   * For station-assist pod auto mode, scans nearby allied units in guard radius, chooses the nearest eligible assist
   * target, then dispatches repair or reclaim follow-up work.
   */
  bool CUnitPodAssist::TryIssueNearbyAssistTask()
  {
    if (!mUnit->IsAutoMode()) {
      return false;
    }

    if (mUnit->IsInCategory("STATIONASSISTPOD") && ((mUnit->mUnitVarDat.mScriptbits & 0x10u) != 0u)) {
      return false;
    }

    scfa::core::FastVectorN<CollisionResult, 10> nearbyHits{};
    GatherNearbyAssistUnits(mUnit, nearbyHits);

    Unit* bestTargetUnit = nullptr;
    float bestDistanceSquared = scfa::pInf;
    for (const CollisionResult* hit = nearbyHits.start_; hit != nearbyHits.end_; ++hit) {
      Unit* const nearbyUnit = (hit->sourceEntity != nullptr) ? hit->sourceEntity->IsUnit() : nullptr;
      if (!IsEligibleNearbyAssistCandidate(mUnit, nearbyUnit)) {
        continue;
      }

      Unit* const distanceTarget = ResolveAssistDistanceTarget(nearbyUnit);
      if (distanceTarget == nullptr) {
        continue;
      }

      const float candidateDistanceSquared = DistanceSquared(mUnit->GetPosition(), distanceTarget->GetPosition());
      if (candidateDistanceSquared < bestDistanceSquared) {
        bestDistanceSquared = candidateDistanceSquared;
        bestTargetUnit = distanceTarget;
      }
    }

    if (bestTargetUnit == nullptr) {
      return false;
    }

    const bool* const destroyed = mDestroyFlag;
    Kill();
    if (IsTaskDestroyed(destroyed)) {
      return true;
    }
    if (bestTargetUnit->AiSiloBuild != nullptr && bestTargetUnit->IsUnitState(UNITSTATE_SiloBuildingAmmo)) {
      DispatchRepairTask(this, bestTargetUnit, true);
      return true;
    }

    if (bestTargetUnit->IsUnitState(UNITSTATE_BeingReclaimed)) {
      DispatchReclaimTask(this, static_cast<Entity*>(bestTargetUnit));
      return true;
    }

    DispatchRepairTask(this, bestTargetUnit, false);
    return true;
  }

  /**
   * For non-station pod assist lanes, evaluates current assist-target/focus
   * state and dispatches repair or reclaim follow-up work when possible.
   */
  bool CUnitPodAssist::TryIssueFocusedAssistTask()
  {
    if (!mUnit->IsAutoMode()) {
      return false;
    }

    const bool* const destroyed = mDestroyFlag;
    Unit* const assistTargetUnit = mAssistTarget.GetObjectPtr();
    if (assistTargetUnit == nullptr) {
      return false;
    }

    if (assistTargetUnit->IsUnitState(UNITSTATE_Enhancing)) {
      Kill();
      if (IsTaskDestroyed(destroyed)) {
        return true;
      }
      DispatchRepairTask(this, assistTargetUnit, false);
      return true;
    }

    Entity* const focusEntity = assistTargetUnit->GetFocusEntity();
    if (focusEntity == nullptr) {
      return false;
    }

    Unit* const focusUnit = focusEntity->IsUnit();
    if (
      focusUnit != nullptr && focusUnit->AiSiloBuild != nullptr && focusUnit->IsUnitState(UNITSTATE_SiloBuildingAmmo)
    ) {
      Kill();
      if (IsTaskDestroyed(destroyed)) {
        return true;
      }
      DispatchRepairTask(this, focusUnit, true);
      return true;
    }

    // A focus that is not a unit jumps straight to the Building test, past the
    // Repairing test, so a host reclaiming a wreck while its Repairing bit is
    // still set sends its pods to the reclaim below.
    if (
      (focusUnit != nullptr && assistTargetUnit->IsUnitState(UNITSTATE_Repairing)) ||
      assistTargetUnit->IsUnitState(UNITSTATE_Building)
    ) {
      Kill();
      if (IsTaskDestroyed(destroyed)) {
        return true;
      }
      DispatchRepairTask(this, focusUnit, false);
      return true;
    }

    if (assistTargetUnit->IsUnitState(UNITSTATE_Reclaiming)) {
      Kill();
      if (IsTaskDestroyed(destroyed)) {
        return true;
      }
      DispatchReclaimTask(this, focusEntity);
      return true;
    }

    return false;
  }

  /**
   * Reads CCommandTask base via cached `CCommandTask` RType, then reads `mDispatchTask` (raw owned ptr) and
   * `mAssistTarget` (WeakPtr<Unit>) from the archive.
   */
  void CUnitPodAssist::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef baseRef{};
    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), this, baseRef);

    const scfa::RRef ptrRef{};
    archive->ReadPointer(&mDispatchTask, &ptrRef);

    const scfa::RRef weakRef{};
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mAssistTarget, weakRef);
  }

  /**
   * Writes CCommandTask base via cached RType, then writes `mDispatchTask`
   * as an UNOWNED raw pointer ref, then writes `mAssistTarget` weak ref.
   */
  void CUnitPodAssist::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef baseRef{};
    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), const_cast<CUnitPodAssist*>(this), baseRef);

    scfa::RRef ptrRef{};
    (void)scfa::RRef_CCommandTask(&ptrRef, mDispatchTask);
    scfa::WriteRawPointer(archive, ptrRef, scfa::TrackedPointerState::Unowned, baseRef);

    const scfa::RRef weakRef{};
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), const_cast<WeakPtr<Unit>*>(&mAssistTarget), weakRef);
  }
} // namespace moho

namespace moho
{
} // namespace moho

namespace
{
} // namespace

namespace scfa
{
} // namespace scfa

namespace moho
{
  struct CUnitPodAssistSerializer : scfa::SerSaveLoadHelper<CUnitPodAssist>
  {};
} // namespace moho

namespace
{
  moho::CUnitPodAssistSerializer gCUnitPodAssistSerializer;
} // namespace
