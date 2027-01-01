// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/tasks/CUnitPatrolTask.h"
#include "scfa/core/profiling/Profiler.h"
#include "moho/unit/tasks/CUnitPatrolTaskTypeInfo.h"
#include "moho/unit/tasks/PatrolSearch.h"

#include <utility>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <typeinfo>

#include "moho/math/Box3.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/math/X87Math.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/CAiTransportImpl.h"
#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/ai/IFormationInstance.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/Prop.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RPropBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/task/CCommandTask.h"
#include "moho/task/ETaskStatus.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CUnitAttackTargetTask.h"
#include "moho/unit/tasks/CUnitRepairTask.h"
#include "moho/unit/tasks/CUnitReclaimTask.h"
#include "moho/sim/SimSharedField.h"

namespace
{

  [[nodiscard]] scfa::RType* CachedBox3fType()
  {
    // Box3f has no class-static `sType`.
    static scfa::RType* cached = nullptr;
    if (!cached) {
      cached = scfa::LookupRType(typeid(moho::math::Box3<float>));
    }
    return cached;
  }

  /**
   * Shared 90-degree yaw quaternion used by the patrol search-box builder.
   *
   * Modeled here as the equivalent named constant so the behavior uses a typed
   * quaternion instead of a raw data-address dereference.
   */
  const moho::math::Quaternionf kSearchBoxYawQuat{0.70710677f, 0.0f, 0.70710677f, 0.0f};

  /**
   * Length threshold below which the patrol leg direction is treated as
   * degenerate and replaced with the `+Z` fallback.
   */
  constexpr float kPatrolLegMinLength = 0.001f;

  /**
   * Resolves the queue-head (`front == true`) or queue-tail command from the owner unit's command queue, returning null
   * when the queue is empty or the weak slot is expired.
   */
  [[nodiscard]] moho::CUnitCommand* ResolvePatrolQueueCommand(
    moho::CUnitCommandQueue* const commandQueue,
    const bool front
  ) noexcept
  {
    if (commandQueue == nullptr || commandQueue->mCommandVec.empty()) {
      return nullptr;
    }

    const moho::WeakPtr<moho::CUnitCommand>& slot =
      front ? commandQueue->mCommandVec.front() : commandQueue->mCommandVec.back();
    return slot.GetObjectPtr();
  }

  /**
   * Added in our engine implementation: a patrol follows its order; there is none once a script that ran while the
   * order was taken up (the formation's, for example) has ended it.
   */
  [[nodiscard]] bool HasOrderToPatrolFor(
    const moho::CCommandTask* const dispatchTask
  ) noexcept
  {
    return ResolvePatrolQueueCommand(dispatchTask->mUnit->CommandQueue, /*front=*/true) != nullptr;
  }
} // namespace

namespace moho
{
  scfa::RType* CUnitPatrolTask::sType = nullptr;

  /**
   * Default-constructs one patrol-task lane. The embedded `Listener<...>` and `EntitySetTemplate<Entity>` members
   * self-link their intrusive nodes.
   */
  CUnitPatrolTask::CUnitPatrolTask() noexcept
    : CCommandTask()
    , Listener<ECommandEvent>()
    , Listener<EFormationdStatus>()
    , mDispatch(nullptr)
    , mBoundCommand(nullptr)
    , mFormationInstance(nullptr)
    , mGoal{}
    , mMoving(false)
    , mNavStalled(false)
    , mInFormation(false)
    , mSearchBox{}
    , mTickCounter(0)
    , mMembership()
  {}

  /**
   * Constructs one active patrol task. Runs the `CCommandTask` base ctor, publishes the task/listener identity,
   * self-links the two embedded listener nodes and the per-army `EntitySetTemplate<Entity>` membership node.
   */
  CUnitPatrolTask::CUnitPatrolTask(
    CCommandTask* const dispatchTask,
    const void* const goalPayload,
    IFormationInstance* const formationInstance,
    const bool inFormation
  )
    : CCommandTask(dispatchTask)
    , Listener<ECommandEvent>()
    , Listener<EFormationdStatus>()
    , mDispatch(static_cast<IAiCommandDispatchImpl*>(dispatchTask))
    , mBoundCommand(nullptr)
    , mFormationInstance(formationInstance)
    , mGoal{}
    , mMoving(false)
    , mNavStalled(false)
    , mInFormation(inFormation)
    , mSearchBox{}
    , mTickCounter(0)
    , mMembership()
  {
    // Copy the navigator goal payload (const void* -> SNavGoal).
    if (goalPayload != nullptr) {
      mGoal = *static_cast<const SNavGoal*>(goalPayload);
    }

    // Publish the task identity + set the owner-unit patrol state bit and enter
    // the linking sequence. The base ctor already resolved `mUnit` from dispatch.
    Unit* const unit = mUnit;

    // Owner unit gains the patrol move-state bit (0x1000).
    SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | static_cast<std::uint64_t>(0x1000u));

    // Resolve the queue-head command and store it as the bound patrol command
    // (the command the search-box builder later reads as the leg-start).
    CUnitCommandQueue* const commandQueue = unit->CommandQueue;
    CUnitCommand* const frontCommand = ResolvePatrolQueueCommand(commandQueue, /*front=*/true);
    mBoundCommand = frontCommand;

    // Subscribe to the front command's events.
    frontCommand->AddListener(this);

    // Link the per-army membership node into the sim entity DB's registered-set
    // list.
    EntityDB* const entityDb = unit->SimulationRef->mEntityDB;
    entityDb->RegisterIdleEntitySet(mMembership);

    // When a formation instance is bound, splice the formation-status listener
    // into that instance's broadcaster ring. The ring is `IFormationInstance`'s
    // `Broadcaster` base; the tree used to link, over the
    // instance's `CountedObject` reference count.
    if (mFormationInstance != nullptr) {
      mFormationInstance->AddListener(this);
    }

    // Refresh navigator speed-through state when the unit still has a navigator.
    if (unit->AiNavigator != nullptr) {
      unit->UpdateSpeedThroughStatus();
    }

    // Immobile need-unpack attackers get their desired target cleared so the
    // pack/unpack transition is not held by a stale attack target.
    if (unit->IsUnitState(UNITSTATE_Immobile)) {
      if (
        const RUnitBlueprint* const blueprint = unit->GetBlueprint(); blueprint != nullptr && blueprint->AI.NeedUnpack
      ) {
        if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
          CAiTarget clearTarget{};
          clearTarget.targetType = EAiTargetType::AITARGET_None;
          clearTarget.position = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
          clearTarget.targetPoint = -1;
          clearTarget.targetIsMobile = false;
          // Added in our engine implementation: a script of the weapons can end the order, which deletes this task
          // while it is made.
          const CTaskDestroyWatch watch(*this);
          attacker->SetDesiredTarget(&clearTarget);
          if (IsTaskDestroyed(watch.Flag())) {
            return;
          }
        }
      }
    }

    // Build the oriented search box, then enter the Preparing state.
    RecomputePatrolSearchBox();
    mTaskState = TASKSTATE_Preparing;
  }

  /**
   * Complete-object destructor. Detaches this patrol task from the owner unit's listener/navigator state and clears the
   * transient patrol move state before base `CCommandTask` teardown.
   */
  CUnitPatrolTask::~CUnitPatrolTask()
  {
    // (1) Unconditionally unlink the command-event listener lane (then
    // self-relink the node).
    Listener<ECommandEvent>::ListUnlink();

    // (2) Navigator branch: stop honoring the formation, and abort the active
    // move when the unit's current and previous positions differ (an exact
    // memcmp; a non-zero result falls through to `AbortMove`).
    if (IAiNavigator* const navigator = mUnit->AiNavigator; navigator != nullptr) {
      navigator->IgnoreFormation(false);
      if (mUnit->mVarDat.mCurTransform.pos_ != mUnit->mVarDat.mLastTransform.pos_) {
        navigator->AbortMove();
      }
    }

    // (3) Formation-status listener lane: unlink only when a formation instance
    // is bound.
    if (mFormationInstance != nullptr) {
      Listener<EFormationdStatus>::ListUnlink();
    }

    // (4) Clear the two patrol move-state bits on the owner unit (so the 64-bit
    // masks stay intact).
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~static_cast<std::uint64_t>(0x2000000u)
    );
    SIM_SharedWrite(
      mUnit->mUnitVarDat.mUnitStates, mUnit->mUnitVarDat.mUnitStates & ~static_cast<std::uint64_t>(0x1000u)
    );

    // (5) Reset the owner unit's guarded position to the zero vector.
    mUnit->GuardedPos = moho::math::Vector3f::Zero();
  }

  /**
   * See the header declaration for the full behavior summary.
   */
  void CUnitPatrolTask::OnEvent(
    const ECommandEvent /*event*/
  )
  {
    SOCellPos cell{};
    (void)CUnitCommand::GetPosition(mBoundCommand, mUnit, &cell);

    mGoal.minX = cell.x;
    mGoal.minZ = cell.z;
    mGoal.maxX = cell.x + 1;
    mGoal.maxZ = cell.z + 1;
    mGoal.aux0 = 0;
    mGoal.aux1 = 0;
    mGoal.aux2 = 0;
    mGoal.aux3 = 0;
    mGoal.aux4 = 0;

    if (mUnit->AiNavigator != nullptr && mMoving) {
      mUnit->AiNavigator->SetGoal(mGoal);
    }

    RecomputePatrolSearchBox();
  }

  /**
   * See the header declaration for the full behavior summary.
   */
  void CUnitPatrolTask::OnEvent(
    const EFormationdStatus event
  )
  {
    if (event == FORMATIONSTATUS_FormationAtGoal) {
      mNavStalled = true;
    }
  }

  namespace
  {
    /**
     * Patrol-arrival test: returns true when the (optionally speed-expanded) goal rectangle still covers the owner
     * unit's footprint-aligned grid origin.
     */
    [[nodiscard]] bool PatrolGoalCoversUnitOrigin(
      const CUnitPatrolTask& task
    )
    {
      Unit* const unit = task.mUnit;

      std::int32_t minX = task.mGoal.minX;
      std::int32_t minZ = task.mGoal.minZ;
      std::int32_t maxX = task.mGoal.maxX;
      std::int32_t maxZ = task.mGoal.maxZ;

      if (task.mMoving) {
        const float topSpeed = unit->mInfoCache.mFormationTopSpeed;
        const auto expand = fa::CeilToIntX87(topSpeed);
        minX -= expand;
        minZ -= expand;
        maxX += expand;
        maxZ += expand;
      }

      const SFootprint& footprint = unit->GetFootprint();
      const moho::math::Vector3f& position = unit->GetPosition();
      const auto originX = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(position.x - static_cast<float>(footprint.mSizeX) * 0.5f))
      );
      const auto originZ = static_cast<std::int16_t>(
        static_cast<int>(std::lrintf(position.z - static_cast<float>(footprint.mSizeZ) * 0.5f))
      );

      return minX <= originX && maxX >= originX && minZ <= originZ && maxZ >= originZ;
    }
  } // namespace

  /**
   * Builds a scratch weak-ref collector from the owner unit's in-range blips whose collision shape overlaps the patrol
   * search box, asks the owner attacker for the best enemy (primary weapon, guard-scan radius).
   */
  Entity* CUnitPatrolTask::FindTarget()
  {
    Unit* const unit = mUnit;
    if (unit->AiAttacker == nullptr) {
      return nullptr;
    }

    // Scratch collector of blips overlapping the patrol search box.
    scfa::core::FastVectorN<WeakPtr<Entity>, 20> overlappingBlips;

    const scfa::core::FastVectorN<WeakPtr<Entity>, 20>& blips = unit->mBlipsInRange;
    const std::ptrdiff_t blipCount = blips.end() - blips.begin();
    for (std::ptrdiff_t i = 0; i < blipCount; ++i) {
      Entity* const blip = unit->mBlipsInRange.begin()[i].GetObjectPtr();
      if (blip == nullptr || blip->mVarDat.mIsDead || blip->DestroyQueuedFlag) {
        continue;
      }

      CColPrimitiveBase* const collisionShape = blip->CollisionExtents;
      if (collisionShape == nullptr) {
        continue;
      }

      CollisionResult collision{};
      if (collisionShape->CollideBox(&mSearchBox, &collision)) {
        collision.sourceEntity = blip;
        // A temporary weak pointer to the blip, copied into the collector and
        // unlinked again as it dies.
        overlappingBlips.push_back(WeakPtr<Entity>(blip));
      }
    }

    CAiAttackerImpl* const attacker = unit->AiAttacker;
    UnitWeapon* const primaryWeapon = attacker->GetPrimaryWeapon();
    const float guardScanRadius = unit->GetBlueprint()->AI.GuardScanRadius;
    Entity* const bestEnemy = attacker->FindBestEnemy(primaryWeapon, &overlappingBlips, guardScanRadius, 0);
    if (bestEnemy != nullptr) {
      const moho::math::Vector3f& selfPos = unit->GetPosition();
      const float dz = bestEnemy->mVarDat.mCurTransform.pos_.z - selfPos.z;
      const float dx = bestEnemy->mVarDat.mCurTransform.pos_.x - selfPos.x;
      const float distance = std::sqrt(dz * dz + dx * dx);
      if (distance > unit->GetBlueprint()->AI.GuardScanRadius) {
        return nullptr;
      }
    }

    return bestEnemy;
  }

  namespace
  {
    /**
     * One reclaim/attack sweep of a patrolling unit: which candidates count, and with what weight. Reads the sim and
     * changes nothing, so candidates may be asked about in any order.
     */
    struct SPatrolSweep
    {
      Unit* unit;
      CArmyImpl* army;
      const EntitySetTemplate<Entity>& claimed;
      bool energyStorageNearFull;
      bool massStorageNearFull;
      float noRushCenterX;
      float noRushCenterZ;
      moho::math::Vector3f selfPos;
      std::int8_t reclaims = -1; // UnitReclaims' answer, once asked

      [[nodiscard]] bool UnitReclaims()
      {
        if (reclaims < 0) {
          reclaims = unit->IsInCategory("RECLAIM") ? 1 : 0;
        }
        return reclaims != 0;
      }

      /**
       * Whether `Accepts` takes any prop: none for a unit that can't reclaim, or while both stores are near full.
       */
      [[nodiscard]] bool CountsProps()
      {
        return (!energyStorageNearFull || !massStorageNearFull) && UnitReclaims();
      }

      /**
       * Every test of a candidate but its distance and the search box.
       */
      [[nodiscard]] bool Accepts(
        Entity* const candidate,
        float& weight
      )
      {
        // Both type tests run for every candidate, in this order: `IsUnit`, then
        // `IsProp`.
        Unit* const candidateUnit = candidate->IsUnit();
        Prop* const candidateProp = candidate->IsProp();
        weight = 1.0f;

        // Reading it as `IsBeingBuilt` sent every unit under construction down
        // the prop-reclaim branch, where the only gates are "I can reclaim" and
        // "it is RECLAIMABLE". An allied unit on the factory pad passes both, and
        // `Execute` then turns an allied candidate into a `CUnitRepairTask` -- so
        // an engineer rolling off a factory with an attack-move rally point
        // immediately turned around and assisted the factory instead of going out
        // to reclaim. With the real test the same unit falls through to the unit
        // branch below and is dropped by the stationary check, which is what
        // leaves the engineer free to reclaim.
        if (candidateUnit == nullptr || candidateUnit->IsDead()) {
          // Prop reclaim branch. A candidate that is neither a live unit nor a
          // prop is skipped outright.
          if (candidateProp == nullptr) {
            return false;
          }
          if (!UnitReclaims()) {
            return false;
          }
          if (!candidateProp->IsInCategory("RECLAIMABLE")) {
            return false;
          }
          if (energyStorageNearFull || massStorageNearFull) {
            const auto* const propBlueprint = static_cast<const RPropBlueprint*>(candidateProp->BluePrint);
            bool hasReclaimValue = false;
            if (!energyStorageNearFull) {
              hasReclaimValue = propBlueprint->Economy.ReclaimEnergyMax > 0.0f;
            }
            if ((massStorageNearFull || propBlueprint->Economy.ReclaimMassMax <= 0.0f) && !hasReclaimValue) {
              return false;
            }
          }
          weight = 1.0f;

          // The already-claimed set is consulted on the prop lane only: the two
          // unit lanes below jump straight past it to the map-bounds test.
          if (claimed.Contains(candidateProp)) {
            return false;
          }
        } else {
          // Unit attack/reclaim branch.
          if (candidateUnit == unit) {
            return false;
          }
          if (candidate->mVarDat.mLastTransform.pos_ != candidate->mVarDat.mCurTransform.pos_) {
            return false; // stationary — already at rest, ignore
          }
          if (candidate->mVarDat.mLayerMask == LAYER_Air) {
            return false;
          }

          const EAlliance alliance = unit->ArmyRef->GetAllianceWith(candidate->ArmyRef);
          if (alliance == ALLIANCE_Neutral) {
            return false;
          }
          if (alliance == ALLIANCE_Enemy) {
            if (!candidate->IsInCategory("RECLAIMABLE")) {
              return false;
            }
            weight = 0.5f;
          } else {
            // Allied damaged unit, but only while both stores are near full.
            if (
              !energyStorageNearFull || !massStorageNearFull ||
              candidate->mVarDat.mHealth >= (candidate->mVarDat.mMaxHealth * 0.9f) ||
              candidateUnit->IsUnitState(UNITSTATE_BeingReclaimed)
            ) {
              return false;
            }
            weight = 2.0f;
          }
        }

        const bool wholeMap = army->UseWholeMap();
        if (!candidate->SimulationRef->mMapData->IsWithin(candidate->mVarDat.mCurTransform.pos_, 1.0f, wholeMap)) {
          return false;
        }

        // Guard-return radius gate around the no-rush center.
        if (army->mVarDat.mNoRushTimer > 0) {
          const float ddz = noRushCenterZ - candidate->mVarDat.mCurTransform.pos_.z;
          const float ddx = noRushCenterX - candidate->mVarDat.mCurTransform.pos_.x;
          const float noRushDistance = std::sqrt(ddz * ddz + ddx * ddx);
          if (noRushDistance > army->mVarDat.mNoRushRadius) {
            return false;
          }
        }
        return true;
      }

      [[nodiscard]] float WeightedDistanceSq(
        const moho::math::Vector3f& position,
        const float weight
      ) const
      {
        const float dx = selfPos.x - position.x;
        const float dy = selfPos.y - position.y;
        const float dz = selfPos.z - position.z;
        return (dx * dx + dy * dy + dz * dz) * weight;
      }

#if SCFA_ARCH_64BIT // sim_PatrolCandidates
      /**
       * The armies whose units `Accepts` always refuses, for a gather that leaves out cells holding nothing else.
       */
      [[nodiscard]] std::uint64_t RefusedArmies() const noexcept
      {
        return PATROL_RefusedArmies(*army, energyStorageNearFull && massStorageNearFull);
      }

      /**
       * `Accepts`' test that a unit stands, which holds until `gUnitPlacesVersion` moves.
       */
      [[nodiscard]] static bool UnitMayCount(
        const Entity& entity
      ) noexcept
      {
        return !(entity.mVarDat.mLastTransform.pos_ != entity.mVarDat.mCurTransform.pos_);
      }

      [[nodiscard]] const moho::math::Vector3f& From() const noexcept
      {
        return selfPos;
      }

      /**
       * The EPropKind bits of which `Accepts` asks a prop for at least one; none when it takes no prop.
       */
      [[nodiscard]] std::uint32_t WantedProps()
      {
        if (!CountsProps()) {
          return 0u;
        }
        return energyStorageNearFull ? PROPKIND_Mass : (massStorageNearFull ? PROPKIND_Energy : PROPKIND_Reclaimable);
      }

      /**
       * The EPropKind bits of a prop, from its blueprint as `Accepts` reads it.
       */
      [[nodiscard]] static std::uint32_t PropKinds(
        Entity& prop
      )
      {
        if (prop.IsProp() == nullptr || !prop.IsInCategory("RECLAIMABLE")) {
          return 0u;
        }
        const auto& economy = static_cast<const RPropBlueprint*>(prop.BluePrint)->Economy;
        return PROPKIND_Reclaimable | (economy.ReclaimEnergyMax > 0.0f ? PROPKIND_Energy : 0u) |
          (economy.ReclaimMassMax <= 0.0f ? 0u : PROPKIND_Mass);
      }
#endif
    };
  } // namespace

  /**
   * Scores COGrid entities inside the patrol search box for reclaim (props) or opportunistic attack (units), honoring
   * the PATROLHELPER precondition, the COMMAND/SACU_BEHAVIOR formation opt-out, the army no-rush zone, alliance.
   */
  Entity* CUnitPatrolTask::EvaluatePatrolReclaimAttack()
  {
    Unit* const unit = mUnit;

    // Only patrol-helper-capable units run the reclaim/attack sweep.
    if (!unit->IsInCategory("PATROLHELPER")) {
      return nullptr;
    }

    // Formation members that are commander/SACU units opt out of the sweep.
    if (mInFormation) {
      if (unit->IsInCategory("COMMAND") || unit->IsInCategory("SACU_BEHAVIOR")) {
        return nullptr;
      }
    }

    CArmyImpl* const army = unit->ArmyRef;

    // Storage-pressure gates, read out of the army economy (`IArmy` vtable slot
    // = `GetEconomy`).
    //
    // So: "am I already sitting on more than three quarters of a full store of
    // this resource". A prop is worth reclaiming only for a resource that is
    // *not* near-capped, and an ally is worth assisting only when both stores
    // are, i.e. when there is surplus to spend.
    const CEconomy* const economy = army->GetEconomy();
    const SEconTotals& totals = economy->mTotals;
    const bool energyStorageNearFull = totals.mStored.ENERGY > static_cast<float>(totals.mMaxStorage.ENERGY) * 0.75f;
    const bool massStorageNearFull = totals.mStored.MASS > static_cast<float>(totals.mMaxStorage.MASS) * 0.75f;

    // No-rush zone centre: start position offset by the per-army no-rush offset.
    // X pairs with the candidate's X and Z with its Z.
    const float noRushCenterX = army->mVarDat.mArmyStart.X() + army->mVarDat.mNoRushOffset.x;
    const float noRushCenterZ = army->mVarDat.mArmyStart.Y() + army->mVarDat.mNoRushOffset.y;

    SPatrolSweep sweep{
      unit,
      army,
      mMembership,
      energyStorageNearFull,
      massStorageNearFull,
      noRushCenterX,
      noRushCenterZ,
      unit->GetPosition()
    };
    Sim* const sim = unit->SimulationRef;
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PatrolCandidates): the same answer without testing every candidate.
    SPatrolArea area;
    Entity* nearAnswer = nullptr;
    const bool answered = sim_PatrolCandidates && !IsSimWorkerThread() &&
      PATROL_FindNearest(sweep, sim->mOGrid->mEntityOccupationManager, mSearchBox, area, nearAnswer);
    if (answered && !sim_PatrolCandidatesCheck) {
      return nearAnswer;
    }
#endif

    scfa::core::FastVectorN<CollisionResult, 10> collisions;
    sim->mOGrid->CollectEntitiesInBox(
      collisions, static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Prop), mSearchBox
    );

    Entity* bestCandidate = nullptr;
    float bestWeightedDistanceSq = scfa::pInf;

    const std::ptrdiff_t count = collisions.end() - collisions.begin();
    for (std::ptrdiff_t i = 0; i < count; ++i) {
      Entity* const candidate = collisions.begin()[i].sourceEntity;
      float weight = 1.0f;
      if (!sweep.Accepts(candidate, weight)) {
        continue;
      }

      // Weighted squared distance from this unit to the candidate; keep nearest.
      const float weightedDistanceSq = sweep.WeightedDistanceSq(candidate->mVarDat.mCurTransform.pos_, weight);
      if (bestWeightedDistanceSq > weightedDistanceSq) {
        bestWeightedDistanceSq = weightedDistanceSq;
        bestCandidate = candidate;
      }
    }

#if SCFA_ARCH_64BIT // sim_PatrolCandidates
    if (answered) {
      sim->mOGrid->CheckPatrolSearch(
        area, collisions, &SPatrolSweep::PropKinds, sweep.WantedProps() != 0u, nearAnswer == bestCandidate
      );
    }
#endif
    return bestCandidate;
  }

  /**
   * Rebuilds the oriented world-space `mSearchBox` for the current patrol leg.
   * See the header block for the full lane-by-lane description.
   */
  void CUnitPatrolTask::RecomputePatrolSearchBox()
  {
    Unit* const unit = mUnit;
    CUnitCommandQueue* const commandQueue = unit->CommandQueue;

    // Cache the owner's guard-scan radius, used for the box's fixed lateral
    // extent and as the base of the along-leg extent (`RUnitBlueprintAI::GuardScanRadius`).
    const float guardScanRadius = unit->GetBlueprint()->AI.GuardScanRadius;

    // Queue head/tail commands: only used to gate the leg-end branch below; both
    // weak slots are resolved up front.
    CUnitCommand* const queueHeadCommand = ResolvePatrolQueueCommand(commandQueue, /*front=*/true);
    CUnitCommand* const queueTailCommand = ResolvePatrolQueueCommand(commandQueue, /*front=*/false);

    STIMap* const map = unit->SimulationRef->mMapData;

    // Leg-start world position: the patrol's bound command resolved to a cell
    // then converted via the owner footprint's layer/size.
    CUnitCommand* const legStartCommand = mBoundCommand;
    const SFootprint& startFootprint = unit->GetFootprint();
    SOCellPos startCell{};
    const SOCellPos* const startPosCell = CUnitCommand::GetPosition(legStartCommand, unit, &startCell);
    const moho::math::Vector3f startPos = COORDS_ToWorldPos(
      map,
      *startPosCell,
      static_cast<ELayer>(std::to_underlying(startFootprint.mOccupancyCaps)),
      startFootprint.mSizeX,
      startFootprint.mSizeZ
    );

    // Leg-end reference position: the queue-tail command's world position when it
    // is a distinct Patrol/FormPatrol command (binary type 16/18); otherwise the
    // owner unit's own current position. The type is read via the named
    // `mVarDat.mCmdType` field, consistent with every other task.
    moho::math::Vector3f endPos;
    if (
      queueTailCommand != nullptr && queueTailCommand != queueHeadCommand &&
      (queueTailCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Patrol ||
       queueTailCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_FormPatrol)
    ) {
      const SFootprint& tailFootprint = unit->GetFootprint();
      SOCellPos tailCell{};
      const SOCellPos* const tailPosCell = CUnitCommand::GetPosition(queueTailCommand, unit, &tailCell);
      endPos = COORDS_ToWorldPos(
        map,
        *tailPosCell,
        static_cast<ELayer>(std::to_underlying(tailFootprint.mOccupancyCaps)),
        tailFootprint.mSizeX,
        tailFootprint.mSizeZ
      );
    } else {
      endPos = unit->GetPosition();
    }

    // Leg direction (start minus end), flattened onto the XZ plane.
    moho::math::Vector3f direction{startPos.x - endPos.x, 0.0f, startPos.z - endPos.z};

    const float legLength = std::sqrt((direction.z * direction.z) + (0.0f * 0.0f) + (direction.x * direction.x));
    // `fcompi 0.001, len` / `jbe` normalizes, so an unordered length also takes
    // the normalize path.
    if (!(kPatrolLegMinLength > legLength)) {
      moho::math::Vector3f::Normalize(&direction);
    } else {
      direction.x = 0.0f;
      direction.y = 0.0f;
      direction.z = 1.0f;
    }

    // Lateral axis: the leg direction rotated 90 degrees about +Y.
    moho::math::Vector3f lateralAxis;
    MultQuadVec(&lateralAxis, &direction, &kSearchBoxYawQuat);

    // Fill the oriented box. Center is the leg midpoint (each lane * 0.5);
    // axis0 = lateral, axis1 = +Y, axis2 = direction; extents are
    // {guardScanRadius, 100.0, guardScanRadius + legHalfLength}.
    mSearchBox.Center.x = (startPos.x + endPos.x) * 0.5f;
    mSearchBox.Center.y = (endPos.y * 2.0f) * 0.5f;
    mSearchBox.Center.z = (startPos.z + endPos.z) * 0.5f;

    mSearchBox.Axis[0] = lateralAxis;
    mSearchBox.Axis[1] = moho::math::Vector3f{0.0f, 1.0f, 0.0f};
    mSearchBox.Axis[2] = direction;

    mSearchBox.Extent[0] = guardScanRadius;
    mSearchBox.Extent[1] = 100.0f;
    mSearchBox.Extent[2] = guardScanRadius + (legLength * 0.5f);
  }

  /**
   * One patrol tick. Terminates when the navigator is gone or a stalled move is in flight; otherwise, in priority
   * order: hand off to a refuel platform, hand off to a best-enemy attack task.
   */
  int CUnitPatrolTask::Execute()
  {
    // Added in our engine implementation: a script of a task started below can end the order, which deletes this one.
    const bool* const destroyed = mDestroyFlag;
    Unit* const unit = mUnit;
    (void)unit->GetBlueprint();

    IAiNavigator* const navigator = unit->AiNavigator;
    if (navigator == nullptr || (mMoving && mNavStalled)) {
      return TASKSTATUS_Done;
    }

    ++mTickCounter;
    if (mTaskState != TASKSTATE_Preparing) {
      return 7;
    }

    // Refuel/repair platform handoff (only when not formation-bound).
    if (mFormationInstance == nullptr) {
      SCFA_PROFILE_ZONE_NAMED("Patrol::FindPlatform");
      if (Unit* const platform = unit->FindPlatform(); platform != nullptr) {
        if (IAiTransport* const platformTransport = platform->AiTransport; platformTransport != nullptr) {
          platformTransport->TransportResetReservation();
        }
        mDispatch->IssueRefuelTask(platform);
        mMoving = false;
        return 7;
      }
    }

    // Best-enemy attack handoff.
    Entity* enemy = nullptr;
    {
      SCFA_PROFILE_ZONE_NAMED("Patrol::FindTarget");
      enemy = FindTarget();
    }
    if (enemy != nullptr) {
      unit->GuardedPos = unit->GetPosition();

      CAiTarget attackTarget{};
      attackTarget.UpdateTarget(enemy);
      // The respect-formation factory, no formation, overcharge off.
      CAttackTargetTask::CreateRespectFormation(mDispatch, &attackTarget, nullptr, false);
      if (IsTaskDestroyed(destroyed)) {
        return 7;
      }
      mMoving = false;
      return 7;
    }

    // Patrol reclaim/attack evaluation.
    Entity* reclaimCandidate = nullptr;
    {
      SCFA_PROFILE_ZONE_NAMED("Patrol::ReclaimEval");
      reclaimCandidate = EvaluatePatrolReclaimAttack();
    }
    if (reclaimCandidate == nullptr) {
      if (unit->IsUnitState(UNITSTATE_NeedToTerminateTask)) {
        return TASKSTATUS_Done;
      }
      if (mMoving && PatrolGoalCoversUnitOrigin(*this) && mTickCounter > 3) {
        if (mFormationInstance == nullptr || unit->mInfoCache.mHasFormationSpeedData) {
          return TASKSTATUS_Done;
        }
      } else if (navigator->GetStatus() == AINAVSTATUS_Idle || !mMoving) {
        navigator->SetGoal(mGoal);
        unit->UpdateSpeedThroughStatus();
        mMoving = true;
        mNavStalled = false;
      }
      return 7;
    }

    // Allied unit within range -> repair; otherwise reclaim.
    if (Unit* const candidateUnit = reclaimCandidate->IsUnit(); candidateUnit != nullptr) {
      CArmyImpl* const candidateArmy = reclaimCandidate->ArmyRef;
      if (unit->ArmyRef->GetAllianceWith(candidateArmy) == ALLIANCE_Ally) {
        CUnitRepairTask::Allocate(mDispatch, candidateUnit, false);
        if (IsTaskDestroyed(destroyed)) {
          return 7;
        }
        mMoving = false;
        return 7;
      }
    }

    if (mMembership.Empty()) {
      mUnit->SimulationRef->mEntityDB->RegisterEntitySet(mMembership); // sim_IdleEntitySets
    }
    (void)mMembership.Add(reclaimCandidate);
    CAiTarget reclaimTarget{};
    reclaimTarget.UpdateTarget(reclaimCandidate);
    IssueReclaimTask(mDispatch, reclaimTarget);
    mMoving = false;
    return 7;
  }

  /**
   * Loads patrol-task state from an archive in binary lane order: 1. base `CCommandTask` sub-object (by reflected
   * type). 2. `mDispatch` via `ReadPointer_CCommandTask` (IAiCommandDispatchImpl is a 3.
   */
  void CUnitPatrolTask::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<moho::CCommandTask>(), static_cast<CCommandTask*>(this), ownerRef);

    CCommandTask* dispatchTask = static_cast<CCommandTask*>(mDispatch);
    archive->ReadPointer(&dispatchTask, &ownerRef);
    mDispatch = static_cast<IAiCommandDispatchImpl*>(dispatchTask);

    archive->ReadPointer(&mBoundCommand, &ownerRef);

    archive->ReadPointer(&mFormationInstance, &ownerRef);

    archive->Read(scfa::RTypeOf<moho::SNavGoal>(), &mGoal, ownerRef);

    archive->ReadBool(&mMoving);
    archive->ReadBool(&mNavStalled);
    archive->ReadBool(&mInFormation);

    archive->Read(CachedBox3fType(), &mSearchBox, ownerRef);
    archive->ReadInt(&mTickCounter);
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Entity>>(), &mMembership, ownerRef);
  }

  /**
   * MemberDeserialize` over the identical field set and order: base sub-object via reflected `Write`, the three tracked
   * pointer lanes via `RRef_*` + `WriteRawPointer(...
   */
  void CUnitPatrolTask::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Write(scfa::RTypeOf<moho::CCommandTask>(), static_cast<const CCommandTask*>(this), ownerRef);

    scfa::RRef pointerRef{};
    (void)scfa::RRef_CCommandTask(&pointerRef, static_cast<CCommandTask*>(mDispatch));
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    pointerRef = scfa::MakeRRef<moho::CUnitCommand>(mBoundCommand);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    (void)scfa::RRef_IFormationInstance(&pointerRef, mFormationInstance);
    scfa::WriteRawPointer(archive, pointerRef, scfa::TrackedPointerState::Unowned, ownerRef);

    archive->Write(scfa::RTypeOf<moho::SNavGoal>(), &mGoal, ownerRef);

    archive->WriteBool(mMoving);
    archive->WriteBool(mNavStalled);
    archive->WriteBool(mInFormation);

    archive->Write(CachedBox3fType(), &mSearchBox, ownerRef);
    archive->WriteInt(mTickCounter);
    archive->Write(scfa::RTypeOf<moho::EntitySetTemplate<moho::Entity>>(), &mMembership, ownerRef);
  }

  /**
   * Allocates one patrol-task object and forwards constructor arguments into
   * in-place construction.
   */
  void CUnitPatrolTask::Create(
    CCommandTask* const dispatchTask,
    const void* const goalPayload,
    const bool inFormation
  )
  {
    if (!HasOrderToPatrolFor(dispatchTask)) {
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitPatrolTask));
    if (!storage) {
      return;
    }

    try {
      (void)::new (storage) CUnitPatrolTask(dispatchTask, goalPayload, nullptr, inFormation);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

  /**
   * Formation-instance allocation overload used by `IAiCommandDispatchImpl::DispatchTask` when an existing
   * `IFormationInstance` must be bound to the new patrol task.
   */
  void CUnitPatrolTask::CreateWithFormation(
    CCommandTask* const dispatchTask,
    const void* const goalPayload,
    IFormationInstance* const formationInstance
  )
  {
    if (!HasOrderToPatrolFor(dispatchTask)) {
      return;
    }

    void* const storage = ::operator new(sizeof(CUnitPatrolTask));
    if (!storage) {
      return;
    }

    try {
      (void)::new (storage) CUnitPatrolTask(dispatchTask, goalPayload, formationInstance, false);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }
  }

} // namespace moho

namespace
{

} // namespace

namespace moho
{
  void CUnitPatrolTask::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CUnitPatrolTask()), 0u);
  }

  struct CUnitPatrolTaskConstruct : scfa::SerConstructHelper<CUnitPatrolTask>
  {};

  struct CUnitPatrolTaskSerializer : scfa::SerSaveLoadHelper<CUnitPatrolTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitPatrolTaskConstruct gCUnitPatrolTaskConstruct;

  moho::CUnitPatrolTaskSerializer gCUnitPatrolTaskSerializer;
} // namespace
