// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/UnitTickCapture.h"

#if SCFA_ARCH_64BIT // sim_UnitComputeCheck

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <new>
#include <vector>

#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiBuilderImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiNavigatorAir.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/entity/Prop.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/sim/SPhysBody.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/MotionPrepass.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/unit/UnitTickAhead.h"
#include "moho/unit/UnitTickCompute.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "scfa/core/utils/Logging.h"

extern bool sim_BusyAttachHint;
extern bool sim_EconomyEventHint;

namespace moho
{
  bool sim_UnitComputeCheck = false;
  TConVar<bool> gTConVar_sim_UnitComputeCheck(
    "sim_UnitComputeCheck",
    "64-bit: every ground unit's tick is computed first, then runs as before and is compared bit by bit "
    "(UNITCOMPUTE lines for differences, and counts of what ran whole).",
    &sim_UnitComputeCheck
  );

  namespace
  {
    using Hits = scfa::core::FastVectorN<CollisionResult, 10>;
    constexpr EUnitMotionState kUnitMotionStateAttached = static_cast<EUnitMotionState>(1);
    constexpr EUnitMotionState kUnitMotionStateBallistic = static_cast<EUnitMotionState>(2);
    constexpr EUnitMotionState kUnitMotionStateCrashed = static_cast<EUnitMotionState>(3);
    constexpr std::uint8_t kEconomyHint = 8u;
    constexpr std::size_t kReasons = static_cast<std::size_t>(EUnitTickSerial::Count);

    /**
     * Counts of one class of units: [0] combat units, [1] engineers, [2] aircraft, [3] hovering units, [4] ships.
     */
    struct SCoverage
    {
      std::uint64_t mTicks[kReasons]{};
    };
    SCoverage sCoverage[5];
    std::uint64_t sCompared = 0u;
    std::uint64_t sDifferent = 0u;
    std::uint64_t sGathers = 0u;
    std::uint64_t sPushes = 0u;
    std::uint64_t sSlaved = 0u;
    std::uint64_t sScriptedPoses = 0u;
    bool sInCheckedTick = false;

    SUnitTickInput sInput;
    SUnitTickReads sReads;
    SUnitTickRecord sRecord;

    template <class T>
    [[nodiscard]] T* As(
      const SOpaqueHandle handle
    ) noexcept
    {
      return static_cast<T*>(const_cast<void*>(handle.mObject));
    }

    [[nodiscard]] bool SameBits(
      const float a,
      const float b
    ) noexcept
    {
      return std::memcmp(&a, &b, sizeof(float)) == 0;
    }

    [[nodiscard]] EUnitTickSerial CaptureFormation(
      const Unit& unit,
      const bool flies,
      SUnitFormationFacts& facts,
      SUnitTickReads& reads
    )
    {
      facts = {};
      if (const Unit* const guarded = unit.GuardedUnitRef.GetObjectPtr(); guarded != nullptr) {
        reads.AddSeen(*guarded); // its guard formation may be this unit's
      }
      if (unit.CommandQueue != nullptr && unit.QueueMayHaveCommands()) {
        reads.AddObject(unit.CommandQueue->GetCurrentCommand()); // or its order's
      }
      auto* const formation = static_cast<CAiFormationInstance*>(unit.GetFormation());
      Unit* const self = const_cast<Unit*>(&unit);
      reads.AddObject(static_cast<const CFormationInstance*>(formation));
      if (formation == nullptr || !formation->CommandIsForm() || !formation->Contains(self, false)) {
        return EUnitTickSerial::None;
      }
      SOffsetInfo* const group = formation->GetOffsetInfo(self);
      if (group == nullptr) {
        return EUnitTickSerial::FormationIndex;
      }

      Unit* leader = nullptr;
      if (formation->mCommandType == EUnitCommandType::UNITCOMMAND_Guard) {
        leader = unit.GuardedUnitRef.GetObjectPtr();
      } else {
        // An air group over a ground group follows that one's leader, and has one of its own all the same.
        SOffsetInfo& followed = formation->GetFollowedGroup(formation->GetLayer(self), *group);
        if (!group->mLeader.HasValue() || !followed.mLeader.HasValue()) {
          return EUnitTickSerial::FormationLeader; // the group elects one, and keeps it
        }
        if (const Unit* const own = group->GetLeader(); own != nullptr) {
          reads.AddSeen(*own); // once it is gone, the ordinary tick elects another
        }
        leader = followed.GetLeader();
      }

      if (leader != nullptr) {
        reads.AddSeen(*leader);
      }

      facts.mFormation = {static_cast<const CFormationInstance*>(formation)};
      facts.mNumber = SimBlockLane::NumberOf(static_cast<const CFormationInstance*>(formation));
      facts.mLeader = {leader};
      facts.mTargetPosition = unit.GetPosition();
      facts.mForwardVector = formation->mForwardVector;
      if (const SUnitOffsetInfo* const slot = formation->FindUnitInfo(group, unit.GetEntityId()); slot != nullptr) {
        if (!(slot->mTargetPos == moho::math::Vector3f::ZERO)) {
          facts.mTargetPosition = slot->mTargetPos;
        }
        facts.mWeight = slot->mWeight;
        facts.mDistFromLeader = slot->mDistFromLeader;
        facts.mDistToTarget = slot->mDistToTarget;
        facts.mAvgDistToTarget = group->mAvgDistToTarget;
      }
      facts.mSpeed = group->mSpeed;
      facts.mGuarding = unit.GuardedUnitRef.HasValue();
      facts.mAllInFormation = formation->IsInFormation(nullptr);
      facts.mLeaderCounts = leader == nullptr || formation->Contains(leader, false) || leader->IsMobile();
      facts.mIgnoresFormation = unit.AiNavigator->IsIgnoringFormation();
      // An aircraft's navigator answers from the unit's own record of its leader, which the tick writes before it asks.
      facts.mFollowsLeader = flies ? CAiNavigatorAir::FollowsLeader(unit, leader) : unit.AiNavigator->FollowingLeader();
      facts.mIsLeader = leader == &unit;
      return EUnitTickSerial::None;
    }

    void CaptureContact(
      SUnitContact& contact,
      Entity* const entity,
      SUnitTickReads& reads
    )
    {
      if (entity != nullptr) {
        reads.AddSeen(*entity);
      }
      contact.mEntity = {entity};
      contact.mUnit = {};
      contact.mBlueprint = nullptr;
      contact.mPenetration = 0.0f;
      contact.mIsProp = false;
      contact.mIgnored = true;
      contact.mSameCommand = false;
      contact.mMobile = false;
      contact.mDead = false;
      Unit* const other = entity != nullptr ? entity->IsUnit() : nullptr;
      if (other == nullptr) {
        contact.mIsProp = entity != nullptr && entity->IsProp() != nullptr;
        return;
      }
      contact.mUnit = {other};
      contact.mBlueprint = other->GetBlueprint();
      contact.mPosition = other->GetPosition();
      contact.mMobile = other->IsMobile();
      contact.mDead = other->IsDead();
    }

    /**
     * What the push of two units on each other reads, as `Sim::DoCollisionsFor` does.
     */
    void CaptureCollision(
      SUnitContact& contact,
      const Unit& unit,
      const CUnitCommand* const headCommand,
      const float penetration
    )
    {
      contact.mPenetration = penetration;
      Unit* const other = As<Unit>(contact.mUnit);
      if (other == nullptr || func_IsSourceUnit(2, unit, other) || other->mIsAir) {
        return;
      }
      contact.mIgnored = false;
      contact.mSameCommand = headCommand != nullptr && other->CommandQueue->GetCurrentCommand() == headCommand;
      contact.mAttacking = other->IsUnitState(UNITSTATE_Attacking);
      contact.mFormationNumber = other->mInfoCache.FormationKey();
      contact.mPushesOwner = CollisionImpulseAllowed(unit, *other) && !unit.IsUnitState(UNITSTATE_Immobile);
      contact.mPushedByOwner = CollisionImpulseAllowed(*other, unit) && !other->IsUnitState(UNITSTATE_Immobile);
    }

    [[nodiscard]] EUnitTickSerial CaptureContacts(
      const Unit& unit,
      SUnitTickInput& in,
      SUnitTickReads& reads
    )
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      in.mGathers = false;
      in.mClearsContacts = false;
      in.mContactCount = 0u;
      if (!(moho::math::Vector3f::LengthSq(motion.mVelocity) > 0.000001f || motion.mProcessSurfaceCollision)) {
        for (const WeakPtr<Entity>& known : motion.mRaisedPlatformCandidates) {
          if (in.mContactCount == SUnitTickInput::kMaxContacts) {
            return EUnitTickSerial::Crowded;
          }
          CaptureContact(in.mContacts[in.mContactCount++], known.GetObjectPtr(), reads);
        }
        return EUnitTickSerial::None;
      }

      moho::math::Box3f box{};
      EEntityType flags = ENTITYTYPE_Unit;
      if (!motion.SurfaceCollisionQuery(box, flags)) {
        in.mClearsContacts = true;
        return EUnitTickSerial::None;
      }
      in.mGathers = true;
      const auto halfAlong = [&box](const float x, const float y, const float z) {
        return std::abs(x) * box.Extent[0] + std::abs(y) * box.Extent[1] + std::abs(z) * box.Extent[2] + 0.01f;
      };
      const float halfX = halfAlong(box.Axis[0].x, box.Axis[1].x, box.Axis[2].x);
      const float halfZ = halfAlong(box.Axis[0].z, box.Axis[1].z, box.Axis[2].z);
      reads.mGathered.Add(box.Center.x - halfX, box.Center.z - halfZ);
      reads.mGathered.Add(box.Center.x + halfX, box.Center.z + halfZ);
      Hits hits{};
      unit.SimulationRef->mOGrid->CollectEntitiesInBox(hits, flags, box);
      const CUnitCommand* const headCommand =
        unit.CommandQueue != nullptr ? unit.CommandQueue->GetCurrentCommand() : nullptr;
      for (const CollisionResult& hit : hits) {
        if (in.mContactCount == SUnitTickInput::kMaxContacts) {
          return EUnitTickSerial::Crowded;
        }
        SUnitContact& contact = in.mContacts[in.mContactCount++];
        CaptureContact(contact, hit.sourceEntity, reads);
        CaptureCollision(contact, unit, headCommand, hit.penetrationDepth);
      }
      return EUnitTickSerial::None;
    }

    /**
     * `ahead`: the unit's turn has not come. False: only then is it known whether the target still lives, and where.
     */
    [[nodiscard]] bool CaptureSlavedWeapon(
      const Unit& unit,
      const bool ahead,
      SUnitTickInput& in
    )
    {
      in.mHasSlavedTarget = false;
      in.mSlavedWeaponKnown = false;
      in.mSlavedArcRange = 0.0f;
      in.mSlavedTargetPosition = {};
      if (unit.AiAttacker == nullptr || unit.UnitMotion->mSlavedWeaponHint == 1u) {
        return true;
      }
      UnitWeapon* weapon = nullptr;
      CAiTarget* const target = unit.AiAttacker->HasSlavedTarget(&weapon);
      if (target == nullptr || !target->HasTarget() || weapon == nullptr) {
        return true; // no target or a dead one, and none comes to life: `UnitWeapon::SetTarget` notes a new one
      }
      if (ahead && target->targetType == EAiTargetType::AITARGET_Entity) {
        return false; // it may die or move before this unit's turn, and its animation moves the bone aimed at
      }
      in.mHasSlavedTarget = true;
      if (weapon->mWeaponBlueprint != nullptr) {
        in.mSlavedWeaponKnown = true;
        in.mSlavedArcRange = weapon->mWeaponBlueprint->SlavedToBodyArcRange;
      }
      if (in.mBlueprint->AI.AttackAngle > 0.0f || (in.mSlavedWeaponKnown && in.mSlavedArcRange < 180.0f)) {
        in.mSlavedTargetPosition = target->GetTargetPosGun(false);
      }
      return true;
    }

    [[nodiscard]] EUnitTickSerial CaptureEconomy(
      const Unit& unit,
      SUnitTickInput& in
    )
    {
      const SSTIUnitVariableData& data = unit.mUnitVarDat;
      const RUnitBlueprintEconomy& economy = in.mBlueprint->Economy;
      const bool wantsStorage =
        unit.ProductionActive && !(economy.StorageEnergy == 0.0f && economy.StorageMass == 0.0f);
      if (
        (unit.mExtraStorage != nullptr) != wantsStorage ||
        (wantsStorage &&
         !(SameBits(unit.mExtraStorage->mAmt.energy, economy.StorageEnergy) &&
           SameBits(unit.mExtraStorage->mAmt.mass, economy.StorageMass)))
      ) {
        return EUnitTickSerial::Storage; // to make, change or drop
      }
      in.mHasStorage = wantsStorage;
      const CEconRequest* const request = unit.mConsumptionData;
      in.mHasRequest = request != nullptr;
      in.mConsumes = unit.ConsumptionActive && request != nullptr;
      in.mRequested = {};
      in.mGranted = {};
      if (request != nullptr) {
        in.mRequested = {request->mRequested.energy, request->mRequested.mass};
        in.mGranted = {request->mGranted.energy, request->mGranted.mass};
      }
      in.mProduces = unit.ProductionActive;
      in.mNaturalProducer = economy.NaturalProducer != 0;
      in.mProductionPerSecond = {data.mAttributes.productionPerSecondEnergy, data.mAttributes.productionPerSecondMass};
      in.mBankedScale = 1.0f;
      if (
        unit.ProductionActive && unit.ArmyRef->ProductionScale != 1.0f &&
        !(unit.IsInCategory("EXPERIMENTAL") && unit.IsInCategory("ECONOMIC"))
      ) {
        in.mBankedScale = unit.ArmyRef->ProductionScale;
      }
      in.mSpent = {data.mResourcesSpent.ENERGY, data.mResourcesSpent.MASS};
      in.mProduced = {data.mProduced.ENERGY, data.mProduced.MASS};
      return EUnitTickSerial::None;
    }

    /**
     * What an aircraft's step reads of it. The rarer ways to fly stay with the ordinary tick.
     */
    [[nodiscard]] EUnitTickSerial CaptureFlight(
      const Unit& unit,
      SUnitTickInput& in
    )
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      const SSTIUnitVariableData& data = unit.mUnitVarDat;
      if (unit.mPhysBody == nullptr || motion.mHasDoneCallback) {
        return EUnitTickSerial::MotionState; // to make, or it has just been refuelled
      }
      if (motion.mVertEvent != UMVE_Top && motion.mVertEvent != UMVE_Down) {
        return EUnitTickSerial::VertEvent; // it has landed, or its step tells its script that it is up
      }
      if (motion.mLayer != LAYER_None && motion.mLayer != LAYER_Air) {
        return EUnitTickSerial::Landing;
      }
      if (static_cast<std::int32_t>(motion.mCarrierEvent) != 0) {
        return EUnitTickSerial::Carrier;
      }
      if (UNIT_FliesAtTarget(unit)) {
        return EUnitTickSerial::AirTarget;
      }
      if (in.mFormation.mFormation) {
        const Unit* const leader = As<Unit>(in.mFormation.mLeader);
        if (leader != nullptr && !leader->mIsAir) {
          return EUnitTickSerial::FormationLeader; // it faces where a ground unit does
        }
      }
      SUnitFlightInput& flight = in.mFlight;
      flight.mBody = *unit.mPhysBody;
      flight.mPreviousVelocity = motion.mPreviousVelocity;
      flight.mVelocity = unit.GetVelocity();
      flight.mStates = data.mUnitStates;
      flight.mTargetElevation = motion.mTargetElevation;
      flight.mOwnElevation = data.mAttributes.spawnElevationOffset + motion.mRandomElevation;
      flight.mFuelRatio = data.mFuelRatio;
      flight.mFuelUseTime = motion.mFuelUseTime;
      flight.mLookAheadMult = ReadSimConVar(unit.SimulationRef, gSimConVar_AirLookAheadMult);
      flight.mCombatState = motion.mCombatState;
      flight.mCombatStateTimeoutTick = motion.mCombatStateTimeoutTick;
      flight.mSustainedTurnTicks = motion.mSustainedTurnTicks;
      flight.mCurElevation = motion.mCurElevation;
      flight.mNewElevation = motion.mNewElevation;
      flight.mForce = motion.mForce;
      flight.mTorque = motion.mTorque;
      flight.mVertEvent = motion.mVertEvent;
      flight.mAlwaysUseTopSpeed = motion.mAlwaysUseTopSpeed;
      flight.mTargetChaser = unit.IsInCategory("TARGETCHASER");
      const Entity* const focus = unit.GetFocusEntity();
      flight.mHasFocus = focus != nullptr;
      flight.mFocusX = focus != nullptr ? focus->mVarDat.mCurTransform.pos_.x : 0.0f;
      flight.mFocusZ = focus != nullptr ? focus->mVarDat.mCurTransform.pos_.z : 0.0f;
      flight.mCircling = {motion.mCirclingElevationOffset, motion.mCirclingRadiusRatio, motion.mCirclingDirFlipped};
      return EUnitTickSerial::None;
    }

    /**
     * What the unit has around it that only the ordinary tick handles.
     */
    [[nodiscard]] EUnitTickSerial CaptureHints(
      const Unit& unit,
      SUnitTickInput& in,
      SUnitTickReads& reads
    )
    {
      const std::uint8_t hints =
        std::atomic_ref<std::uint8_t>(const_cast<Unit&>(unit).mShootersHint).load(std::memory_order_relaxed);
      in.mEmptyTaskHints = 0u;
      in.mHasScroller = false;
      if ((hints & Entity::kHintScroller) != 0u) {
        if (const CTextureScroller* const scroller = unit.mScroller; scroller != nullptr) {
          if (scroller->mEntity != nullptr) {
            in.mHasScroller = true;
            in.mScroller = scroller->mScroller;
            in.mScroll = {
              {scroller->mDir[0], scroller->mDir[1]},
              {scroller->mSpeed[0], scroller->mSpeed[1]},
              unit.mVarDat.mScrollBeatStart,
              unit.mVarDat.mScrollBeatEnd
            };
          }
        } else {
          in.mEmptyTaskHints |= Entity::kHintScroller;
        }
      }
      if ((hints & Entity::kHintAttached) != 0u) {
        if (unit.mAttachInfo.HasAttachTarget()) {
          return EUnitTickSerial::Attached;
        }
        in.mEmptyTaskHints |= Entity::kHintAttached;
      }
      if ((hints & Entity::kHintShooters) != 0u) {
        for (const Entity* const shooter : unit.mShooters.mVec) {
          if (shooter == nullptr || shooter->DestroyQueuedFlag != 0u || shooter->mVarDat.mIsDead != 0u) {
            return EUnitTickSerial::Shooters;
          }
          reads.AddAlive(*shooter);
        }
        if (unit.mShooters.Empty()) {
          in.mEmptyTaskHints |= Entity::kHintShooters;
        }
      }

      if (unit.AiSiloBuild != nullptr) {
        return EUnitTickSerial::Silo;
      }
      in.mGuardedByEmpty = false;
      if (unit.GuardFormation == nullptr && unit.mGuardedByHint != 0u) {
        if (!unit.GuardedByList.Empty()) {
          return EUnitTickSerial::GuardFormation;
        }
        in.mGuardedByEmpty = true;
      }
      in.mEconomyEventsEmpty = false;
      const std::uint8_t queueHint =
        std::atomic_ref<std::uint8_t>(const_cast<Unit&>(unit).mQueueHint).load(std::memory_order_relaxed);
      if ((queueHint & kEconomyHint) != 0u) {
        if (!unit.mEconomyEventListHead.empty()) {
          return EUnitTickSerial::EconomyEvent;
        }
        in.mEconomyEventsEmpty = true;
      }
      return EUnitTickSerial::None;
    }

    /**
     * The motion state a record leaves, through `put(field, value)`.
     */
    template <class Put>
    void WriteMotion(
      CUnitMotion& motion,
      const SUnitTickRecord& out,
      const Put& put
    )
    {
      put(motion.mPreparationTick, out.mMotion.mPreparationTick);
      put(motion.mTurningToSlavedTarget, out.mMotion.mTurningToSlavedTarget);
      put(motion.mAcceleration, out.mMotion.mAcceleration);
      put(motion.mPos, out.mMotion.mPos);
      put(motion.mVelocity, out.mMotion.mVelocity);
      put(motion.mInStateTransition, out.mMotion.mInStateTransition);
      put(motion.mProcessSurfaceCollision, out.mMotion.mProcessSurfaceCollision);
      put(motion.mIsBeingPushed, out.mMotion.mIsBeingPushed);
      if (out.mDropsWaypoints) {
        put(motion.mFollowingWaypoint, static_cast<CPathPoint*>(nullptr));
        put(motion.mNextWaypoint, static_cast<CPathPoint*>(nullptr));
      }
    }

    /**
     * The state an aircraft's record leaves, through `put(field, value)`.
     */
    template <class Put>
    void WriteFlight(
      Unit& unit,
      const SUnitFlightRecord& flight,
      const Put& put
    )
    {
      CUnitMotion& motion = *unit.UnitMotion;
      put(*unit.mPhysBody, flight.mBody);
      put(motion.mPreviousVelocity, flight.mPreviousVelocity);
      put(motion.mForce, flight.mForce);
      put(motion.mTorque, flight.mTorque);
      put(motion.mFormationVec, flight.mFormationVec);
      put(motion.mCurElevation, flight.mCurElevation);
      put(motion.mTargetElevation, flight.mTargetElevation);
      put(motion.mNewElevation, flight.mNewElevation);
      put(motion.mCombatState, flight.mCombatState);
      put(motion.mCombatStateTimeoutTick, flight.mCombatStateTimeoutTick);
      put(motion.mSustainedTurnTicks, flight.mSustainedTurnTicks);
      put(unit.mUnitVarDat.mUnitStates, flight.mStates);
      put(unit.mUnitVarDat.mFuelRatio, flight.mFuelRatio);
    }

    /**
     * The sway a hovering unit's record leaves, through `put(field, value)`.
     */
    template <class Put>
    void WriteSway(
      CUnitMotion& motion,
      const surface_motion::SHoverSway& sway,
      const Put& put
    )
    {
      put(motion.mBodyTiltOffset, sway.mTilt);
      put(motion.mWobbleOffset, sway.mWobbleOffset);
      put(motion.mWobbleVelocity, sway.mWobbleVelocity);
    }

    /**
     * What the record of a unit that floats leaves, through `put(field, value)`.
     */
    template <class Put>
    void WriteWater(
      CUnitMotion& motion,
      const SUnitWaterState& water,
      const Put& put
    )
    {
      put(motion.mBodyTiltOffset, water.mRoll.mTilt);
      put(motion.mRecoilImpulse, water.mRoll.mRecoil);
      put(motion.mDiveRoll, water.mRoll.mDive);
      put(motion.mSubElevation, water.mDepth);
      put(motion.mDivingSpeed, water.mDivingSpeed);
    }

    /**
     * The unit's own state up to its animation, without links and hint bits.
     */
    template <class Put>
    void WriteBeforePose(
      Unit& unit,
      const SUnitTickRecord& out,
      const Put& put
    )
    {
      if (out.mScrolls) {
        CTextureScroller& scroller = *unit.mScroller;
        put(scroller.mDir[0], out.mScroll.mDir[0]);
        put(scroller.mDir[1], out.mScroll.mDir[1]);
        put(scroller.mSpeed[0], out.mScroll.mSpeed[0]);
        put(scroller.mSpeed[1], out.mScroll.mSpeed[1]);
        put(unit.mVarDat.mScrollBeatStart, out.mScroll.mBeatStart);
        put(unit.mVarDat.mScrollBeatEnd, out.mScroll.mBeatEnd);
      }
      put(unit.mLastTickProcessed, static_cast<std::uint32_t>(unit.SimulationRef->mCurTick));
      if (out.mClearsGuardedByHint) {
        put(unit.mGuardedByHint, std::uint8_t{0u});
      }
      SInfoCache& cache = unit.mInfoCache;
      put(cache.mFormationLayer, As<CFormationInstance>(out.mFormationLayer));
      put(cache.mFormationNumber, out.mFormationNumber);
      put(cache.mFormationPriorityOrder, out.mFormationPriorityOrder);
      put(cache.mFormationHeadingHint, out.mFormationHeadingHint);
      put(cache.mFormationDistanceMetric, out.mFormationDistanceMetric);
      put(cache.mHasFormationSpeedData, out.mHasFormationSpeedData);
      put(cache.mFormationTopSpeed, out.mFormationTopSpeed);
      put(unit.mUnitVarDat.mStunTicks, out.mStunTicks);
      WriteMotion(*unit.UnitMotion, out, put);
    }

    /**
     * The unit's own state after its animation.
     */
    template <class Put>
    void WriteAfterPose(
      Unit& unit,
      const SUnitTickRecord& out,
      const Put& put
    )
    {
      if (unit.mUnitVarDat.mIsBusy) {
        put(unit.mUnitVarDat.mIsBusy, false);
      }
      if (out.mHealthChanges) {
        put(unit.mVarDat.mHealth, out.mHealth);
      }
      put(unit.ResourceConsumed, out.mResourceConsumed);
      if (CEconRequest* const request = unit.mConsumptionData; request != nullptr) {
        put(request->mGranted.energy, out.mGranted.energy);
        put(request->mGranted.mass, out.mGranted.mass);
      }
      put(unit.mUnitVarDat.mResourcesSpent.ENERGY, out.mSpent.energy);
      put(unit.mUnitVarDat.mResourcesSpent.MASS, out.mSpent.mass);
      put(unit.mUnitVarDat.mProduced.ENERGY, out.mProduced.energy);
      put(unit.mUnitVarDat.mProduced.MASS, out.mProduced.mass);
    }

    /**
     * The bytes of one live object before the ordinary tick, with a record's writes made in the copy.
     */
    struct SImage
    {
      const unsigned char* mLive = nullptr;
      std::vector<unsigned char> mBytes;
      std::vector<bool> mSkipped;

      template <class T>
      void Take(
        const T& object
      )
      {
        mLive = reinterpret_cast<const unsigned char*>(&object);
        mBytes.assign(mLive, mLive + sizeof(T));
        mSkipped.assign(sizeof(T), false);
      }
      [[nodiscard]] std::size_t OffsetOf(
        const void* const field
      ) const noexcept
      {
        return static_cast<std::size_t>(static_cast<const unsigned char*>(field) - mLive);
      }
      [[nodiscard]] bool Holds(
        const void* const field
      ) const noexcept
      {
        const auto* const at = static_cast<const unsigned char*>(field);
        return at >= mLive && at < mLive + mBytes.size();
      }
      template <class T>
      void Skip(
        const T& field
      )
      {
        const std::size_t offset = OffsetOf(&field);
        std::fill_n(mSkipped.begin() + static_cast<std::ptrdiff_t>(offset), sizeof(T), true);
      }
      /**
       * The forward link of a weak pointer changes when its neighbour in the owner's chain leaves.
       */
      void SkipLink(
        const WeakPtrNode& node
      )
      {
        Skip(node.nextInOwner);
      }
      /**
       * The first byte that is not as the record left it, or the size.
       */
      [[nodiscard]] std::size_t FirstDifference() const noexcept
      {
        for (std::size_t i = 0u; i < mBytes.size(); ++i) {
          if (mBytes[i] != mLive[i] && !mSkipped[i]) {
            return i;
          }
        }
        return mBytes.size();
      }
    };

    struct SFieldName
    {
      const void* mField;
      std::size_t mSize;
      const char* mName;
    };

    [[nodiscard]] const char* NameOf(
      const Unit& unit,
      const CUnitMotion& motion,
      const void* const at
    ) noexcept
    {
      const SFieldName fields[] = {
        {&unit.mVarDat.mHealth, sizeof(float), "health"},
        {&unit.mVarDat, sizeof(unit.mVarDat), "entity data"},
        {&unit.mPendingTransform, sizeof(VTransform), "pending transform"},
        {&unit.mPendingVelocityScale, sizeof(float), "pending velocity scale"},
        {&unit.mShootersHint, 1u, "task hints"},
        {&unit.mQueueHint, 1u, "queue hints"},
        {&unit.mAttachedEntities, sizeof(unit.mAttachedEntities), "attached entities"},
        {&unit.mInfoCache.mFormationLayer, sizeof(void*), "formation layer"},
        {&unit.mInfoCache.mFormationNumber, sizeof(std::uint64_t), "formation number"},
        {&unit.mInfoCache.mFormationLeadRef, sizeof(WeakPtrNode), "formation leader"},
        {&unit.mInfoCache.mFormationTopSpeed, sizeof(float), "top speed"},
        {&unit.mInfoCache.mFormationHeadingHint, sizeof(moho::math::Vector3f), "formation heading"},
        {&unit.mInfoCache, sizeof(SInfoCache), "formation cache"},
        {&unit.ResourceConsumed, sizeof(float), "resource consumed"},
        {&unit.mUnitVarDat.mProduced, sizeof(SSTIUnitEconomyPair), "produced"},
        {&unit.mUnitVarDat.mResourcesSpent, sizeof(SSTIUnitEconomyPair), "resources spent"},
        {&unit.mUnitVarDat.mUnitStates, sizeof(std::uint64_t), "unit states"},
        {&unit.mUnitVarDat.mStunTicks, sizeof(std::int32_t), "stun ticks"},
        {&unit.mUnitVarDat.mIsBusy, 1u, "busy flag"},
        {&unit.mUnitVarDat.mFuelRatio, sizeof(float), "fuel"},
        {&unit.mUnitVarDat, sizeof(unit.mUnitVarDat), "unit data"},
        {&motion.mVelocity, sizeof(moho::math::Vector3f), "velocity"},
        {&motion.mAcceleration, sizeof(moho::math::Vector3f), "acceleration"},
        {&motion.mPos, sizeof(moho::math::Vector3f), "last position"},
        {&motion.mPreparationTick, sizeof(std::int32_t), "preparation tick"},
        {&motion.mNextWaypoint, sizeof(void*), "waypoint"},
        {&motion.mHorzEvent, sizeof(EUnitMotionHorzEvent), "motion event"},
        {&motion.mIsBeingPushed, 1u, "being pushed"},
        {&motion.mInStateTransition, 1u, "state transition"},
        {&motion.mProcessSurfaceCollision, 1u, "surface collision flag"},
        {&motion.mTurningToSlavedTarget, 1u, "turning to target"},
        {&motion.mRaisedPlatformUnit, sizeof(WeakPtrNode), "raised platform"},
        {&motion.mForce, sizeof(moho::math::Vector3f), "force"},
        {&motion.mTorque, sizeof(moho::math::Vector3f), "torque"},
        {&motion.mCurElevation, 3u * sizeof(float), "elevation"},
        {&motion.mCombatState, sizeof(EAirCombatState), "combat state"},
        {&motion.mBodyTiltOffset, sizeof(moho::math::Vector3f), "tilt"},
        {&motion.mWobbleOffset, 2u * sizeof(moho::math::Vector3f), "wobble"},
        {&motion.mWobbleTarget, sizeof(moho::math::Vector3f), "wobble target"},
        {&motion.mRecoilImpulse, sizeof(moho::math::Vector3f), "recoil"},
        {&motion.mDiveRoll, sizeof(moho::math::Vector3f), "dive roll"},
        {&motion.mSubElevation, sizeof(float), "depth"},
        {&motion.mDivingSpeed, sizeof(float), "diving speed"},
      };
      const auto* const byte = static_cast<const unsigned char*>(at);
      for (const SFieldName& field : fields) {
        const auto* const begin = static_cast<const unsigned char*>(field.mField);
        if (byte >= begin && byte < begin + field.mSize) {
          return field.mName;
        }
      }
      return "other bytes";
    }

    /**
     * The fields a tick may change that no record holds, each with its reason. Everything else is compared, so a field
     * added to the unit later is as well.
     */
    void SkipUnitLinks(
      SImage& image,
      const Unit& unit
    )
    {
      // Heads of the lists of weak pointers to the unit: whoever is linked or unlinked beside it writes them.
      image.Skip(static_cast<const WeakObject&>(static_cast<const IUnit&>(unit)));
      image.Skip(static_cast<const WeakObject&>(static_cast<const Entity&>(unit)));
      // Its place in the list of moved entities, which UNIT_CheckTick compares by its neighbours.
      image.Skip(static_cast<const TDatListItem<Entity, EntityDirtyList>&>(unit));
      image.Skip(unit.mDirtyPlace);
      // The second half of each weak pointer, see SkipLink; whom it points to is compared.
      image.SkipLink(unit.FocusEntityRef);
      image.SkipLink(unit.GuardedUnitRef);
      image.SkipLink(unit.CreatorRef);
      image.SkipLink(unit.TransportedByRef);
      image.SkipLink(unit.AssignedTransportRef);
      image.SkipLink(unit.TargetBlipEntityRef);
      image.SkipLink(unit.mInfoCache.mFormationLeadRef);
      image.SkipLink(unit.mAttachInfo.TargetWeakLink());
      for (const WeakPtr<Entity>& blip : unit.mBlipsInRange) {
        if (image.Holds(&blip)) {
          image.SkipLink(blip);
        }
      }
    }

    void SkipMotionLinks(
      SImage& image,
      const CUnitMotion& motion
    )
    {
      image.SkipLink(motion.mRaisedPlatformUnit);
      image.Skip(motion.mRaisedPlatformCandidates); // links, compared one by one in UNIT_CheckTick
      image.Skip(motion.mSlavedWeaponHint);         // which weapon to look at first, changes no result
    }

    /**
     * The motion states of the units a unit touches, with the record's pushes made in the copies.
     */
    struct SNeighbours
    {
      Unit* mUnits[SUnitTickInput::kMaxContacts]{};
      SImage mImages[SUnitTickInput::kMaxContacts];
      std::size_t mCount = 0u;
    };

    void PushImage(
      SImage& image,
      const Unit& unit,
      const moho::math::Vector3f& impulse
    )
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      if (unit.IsDead() || unit.IsBeingBuilt()) {
        return;
      }
      const auto put = [&](const auto& field, const auto& value) {
        std::memcpy(image.mBytes.data() + image.OffsetOf(&field), &value, sizeof(field));
      };
      moho::math::Vector3f velocity{};
      moho::math::Vector3f acceleration{};
      std::memcpy(&velocity, image.mBytes.data() + image.OffsetOf(&motion.mVelocity), sizeof(velocity));
      std::memcpy(&acceleration, image.mBytes.data() + image.OffsetOf(&motion.mAcceleration), sizeof(acceleration));
      surface_motion::BlendImpulse(velocity, acceleration, impulse);
      surface_motion::LimitPushedSpeed(velocity, acceleration, unit.mInfoCache.mFormationTopSpeed);
      put(motion.mVelocity, velocity);
      put(motion.mAcceleration, acceleration);
      put(motion.mProcessSurfaceCollision, true);
      put(motion.mIsBeingPushed, true);
      if (motion.IsMoving()) {
        put(motion.mInStateTransition, true);
      }
    }

    void TakeNeighbours(
      SNeighbours& neighbours,
      const SUnitTickInput& in,
      const SUnitTickRecord& out,
      const Unit& unit
    )
    {
      neighbours.mCount = 0u;
      for (std::uint32_t i = 0u; i < in.mContactCount; ++i) {
        Unit* const other = As<Unit>(in.mContacts[i].mUnit);
        Unit** const end = neighbours.mUnits + neighbours.mCount;
        if (
          other == nullptr || other == &unit || other->UnitMotion == nullptr ||
          std::find(neighbours.mUnits, end, other) != end
        ) {
          continue;
        }
        SImage& image = neighbours.mImages[neighbours.mCount];
        neighbours.mUnits[neighbours.mCount++] = other;
        image.Take(*other->UnitMotion);
        SkipMotionLinks(image, *other->UnitMotion);
      }
      for (std::uint32_t i = 0u; i < out.mPushCount; ++i) {
        const Unit* const pushed = As<Unit>(out.mPushes[i].mUnit);
        for (std::size_t j = 0u; j < neighbours.mCount; ++j) {
          if (neighbours.mUnits[j] == pushed) {
            PushImage(neighbours.mImages[j], *pushed, out.mPushes[i].mImpulse);
          }
        }
      }
    }

  } // namespace

  void SUnitTickReads::AddSeen(
    const Entity& entity
  ) noexcept
  {
    const Unit* const unit = const_cast<Entity&>(entity).IsUnit();
    Add(UNIT_InputKey(
      unit != nullptr ? static_cast<const void*>(&unit->mUnitVarDat.mUnitStates) : &entity, EUnitInputPart::Seen
    ));
  }

  void SUnitTickReads::AddAlive(
    const Entity& entity
  ) noexcept
  {
    Add(UNIT_InputKey(&entity, EUnitInputPart::Alive));
  }

  namespace
  {
    /**
     * The layers on which the tick of a unit that doesn't fly can be split.
     */
    [[nodiscard]] int SplitLayersOf(
      const ERuleBPUnitMovementType type
    ) noexcept
    {
      const int water = sim_UnitTicksAheadNaval ? LAYER_Water : 0;
      switch (type) {
      case RULEUMT_Hover:
        return LAYER_Land | LAYER_Water;
      case RULEUMT_Water:
        return water;
      case RULEUMT_SurfacingSub:
        return sim_UnitTicksAheadNaval ? LAYER_Water | LAYER_Sub : 0;
      case RULEUMT_AmphibiousFloating:
        return LAYER_Land | LAYER_Seabed | water;
      default:
        return LAYER_Land | LAYER_Seabed;
      }
    }
  } // namespace

  bool UNIT_MayTickSplit(
    const Unit& unit
  ) noexcept
  {
    if (unit.UnitMotion == nullptr) {
      return false;
    }
    const ERuleBPUnitMovementType type = unit.GetBlueprint()->Physics.MotionType;
    return type == RULEUMT_Land || type == RULEUMT_Biped || type == RULEUMT_Amphibious ||
      type == RULEUMT_AmphibiousFloating || (type == RULEUMT_Air && sim_UnitTicksAheadAir) ||
      (type == RULEUMT_Hover && sim_UnitTicksAheadHover) ||
      ((type == RULEUMT_Water || type == RULEUMT_SurfacingSub) && sim_UnitTicksAheadNaval);
  }

  bool UNIT_FliesAtTarget(
    const Unit& unit
  )
  {
    CAiAttackerImpl* const attacker = unit.AiAttacker;
    return attacker != nullptr && attacker->mDesiredTarget.targetType != EAiTargetType::AITARGET_None &&
      attacker->mDesiredTarget.HasTarget();
  }

  EUnitTickSerial UNIT_CaptureTick(
    const Unit& unit,
    const bool ahead,
    SUnitTickInput& in,
    SUnitTickReads& reads
  )
  {
    reads.mCount = 0u;
    reads.mGathered = {};
    const Sim& sim = *unit.SimulationRef;
    const STIMap& map = *sim.mMapData;
    const RUnitBlueprint& blueprint = *unit.GetBlueprint();
    const SFootprint& footprint = unit.GetFootprint();
    const CUnitMotion& motion = *unit.UnitMotion;
    const SSTIEntityVariableData& entityData = unit.mVarDat;
    const SSTIUnitVariableData& unitData = unit.mUnitVarDat;
    if (!sim_TaskTickHint || !sim_HotHints || !sim_EconomyEventHint || !sim_BusyAttachHint) {
      return EUnitTickSerial::Switches;
    }
    if (sim.IsSyncLogOn()) {
      return EUnitTickSerial::SyncLog;
    }
    if (map.HasWaterBodies()) {
      return EUnitTickSerial::WaterBodies;
    }
    const bool flies = blueprint.Physics.MotionType == RULEUMT_Air;
    if (flies != (blueprint.Air.CanFly != 0u) || (!flies && footprint.mOccupancyCaps == EOccupancyCaps::OC_ANY)) {
      return EUnitTickSerial::MotionType;
    }
    if (unit.IsDead()) {
      return EUnitTickSerial::Dead;
    }
    if (unit.IsBeingBuilt()) {
      return EUnitTickSerial::BeingBuilt;
    }
    const ERuleBPUnitMovementType type = blueprint.Physics.MotionType;
    const bool hovers = type == RULEUMT_Hover;
    const int layer = entityData.mLayerMask;
    if ((layer & (flies ? LAYER_Air : SplitLayersOf(type))) == 0) {
      return EUnitTickSerial::Layer;
    }
    const bool floats = !hovers && (layer & (LAYER_Water | LAYER_Sub)) != 0;
    if (floats && (unit.IsUnitState(UNITSTATE_MovingUp) || unit.IsUnitState(UNITSTATE_MovingDown))) {
      return EUnitTickSerial::Diving;
    }
    if (
      motion.mMotionState == kUnitMotionStateAttached || motion.mMotionState == kUnitMotionStateBallistic ||
      motion.mMotionState == kUnitMotionStateCrashed
    ) {
      return EUnitTickSerial::MotionState;
    }
    const bool drawsWobble = hovers && sim.mCurTick % surface_motion::kHoverWobbleReRollPeriodTicks == 0u;
    if (drawsWobble && !sim_UnitTicksAheadWobble) {
      return EUnitTickSerial::Wobble;
    }
    if ((hovers || floats) && motion.mRaisedPlatformUnit.HasValue()) {
      return EUnitTickSerial::MotionState; // one that stands stays on the deck it once found
    }
    if (motion.mLayerTransitionTicks != 0.0f) {
      return EUnitTickSerial::LayerTransition;
    }
    if (!flies && motion.mFuelUseTime > 0.0f) {
      return EUnitTickSerial::Fuel;
    }
    if (const EUnitTickSerial reason = CaptureHints(unit, in, reads); reason != EUnitTickSerial::None) {
      return reason;
    }
    const CUnitCommandQueue* const queue = unit.CommandQueue;
    const bool mayHaveCommands = queue != nullptr && unit.QueueMayHaveCommands() && !queue->mCommandVec.empty();
    if (unit.mIsNotPod && !mayHaveCommands) {
      return EUnitTickSerial::Assist;
    }
    if (unit.AiBuilder != nullptr && static_cast<const CAiBuilderImpl*>(unit.AiBuilder)->mIsFactory != 0) {
      return EUnitTickSerial::Factory;
    }

    in.mBlueprint = &blueprint;
    if (const EUnitTickSerial reason = CaptureEconomy(unit, in); reason != EUnitTickSerial::None) {
      return reason;
    }
    if (
      const EUnitTickSerial reason = CaptureFormation(unit, flies, in.mFormation, reads);
      reason != EUnitTickSerial::None
    ) {
      return reason;
    }

    const COGrid& grid = *sim.mOGrid;
    in.mGround = SGroundView{
      map.mHeightField.get(),
      map.mTerrainType.data,
      map.mTerrainType.width,
      map.mBlocking,
      &grid.terrainOccupation,
      &grid.waterOccupation,
      map.mPlayableRect,
      map.mWaterEnabled != 0u ? map.mWaterElevation : kWaterBodyNoWater
    };
    in.mFootprint = &footprint;
    in.mCurTick = sim.mCurTick;
    in.mCurTransform = entityData.mCurTransform;
    in.mLastTransform = entityData.mLastTransform;
    in.mLayer = entityData.mLayerMask;
    in.mHealth = entityData.mHealth;
    in.mMaxHealth = entityData.mMaxHealth;
    in.mStunTicks = unitData.mStunTicks;
    in.mTerrainType = unit.CurrentTerrainType;
    in.mWholeMap = unit.ArmyRef != nullptr && unit.ArmyRef->UseWholeMap();
    in.mImmobile = unit.IsUnitState(UNITSTATE_Immobile);
    in.mTeleporting = unit.IsUnitState(UNITSTATE_Teleporting);
    in.mAttacking = unit.IsUnitState(UNITSTATE_Attacking);
    in.mNaval = unit.mIsNaval;
    in.mUsesFormationVector = !unit.IsUnitState(UNITSTATE_TransportLoading) && !unit.IsUnitState(UNITSTATE_Refueling);
    in.mHasHeadCommand = mayHaveCommands && queue->mCommandVec.front().HasValue();
    in.mCollisionsOff = unit.DestroyQueued() || ReadSimConVar(unit.SimulationRef, gSimConVar_AI_DebugCollision);

    in.mMoveSpeedMult = unitData.mAttributes.moveSpeedMult;
    in.mAccelerationMult = unitData.mAttributes.accelerationMult;
    in.mTurnMult = unitData.mAttributes.turnMult;
    in.mRegenRate = unitData.mAttributes.regenRate;

    in.mMotion = SUnitMotionValues{
      motion.mVelocity,
      motion.mAcceleration,
      motion.mPos,
      motion.mHorzEvent,
      motion.mPreparationTick,
      motion.mIsBeingPushed,
      motion.mInStateTransition,
      motion.mProcessSurfaceCollision,
      motion.mTurningToSlavedTarget
    };
    in.mTargetPosition = motion.mTargetPosition;
    in.mFormationVec = motion.mFormationVec;
    in.mFlies = flies;
    in.mHovers = hovers;
    in.mFloats = floats;
    in.mDives = floats && unitData.mAttributes.spawnElevationOffset != 0.0f;
    if (floats) {
      in.mWater = {
        {motion.mBodyTiltOffset, motion.mRecoilImpulse, motion.mDiveRoll}, motion.mSubElevation, motion.mDivingSpeed
      };
    }
    if (hovers) {
      in.mHover = {
        {motion.mBodyTiltOffset, motion.mWobbleOffset, motion.mWobbleVelocity},
        motion.mWobbleTarget,
        unitData.mAttributes.spawnElevationOffset,
        drawsWobble
      };
    }
    if (flies) {
      in.mHasWaypoint = false;
      in.mNavigatorIdle = false;
      in.mHasSlavedTarget = false;
      in.mSlavedWeaponKnown = false;
      in.mSlavedArcRange = 0.0f;
      in.mSlavedTargetPosition = {};
      in.mGathers = false; // an aircraft touches nothing
      in.mClearsContacts =
        moho::math::Vector3f::LengthSq(motion.mVelocity) > 0.000001f || motion.mProcessSurfaceCollision;
      in.mContactCount = 0u;
      const EUnitTickSerial reason = CaptureFlight(unit, in);
      return reason == EUnitTickSerial::None && reads.mCount > SUnitTickReads::kMax ? EUnitTickSerial::Crowded : reason;
    }
    in.mHasWaypoint = motion.mNextWaypoint != nullptr;
    if (in.mHasWaypoint) {
      in.mWaypoint = *motion.mNextWaypoint;
    }
    const bool mayTurnToFormation =
      static_cast<bool>(in.mFormation.mFormation) || !surface_motion::IsBinaryZero(motion.mFormationVec);
    in.mNavigatorIdle =
      mayTurnToFormation && unit.AiNavigator != nullptr && unit.AiNavigator->GetStatus() == AINAVSTATUS_Idle;

    if (!CaptureSlavedWeapon(unit, ahead, in)) {
      return EUnitTickSerial::MovingTarget;
    }
    if (ahead && (unit.IsUnitState(UNITSTATE_WaitingForTransport) || unit.IsUnitState(UNITSTATE_Upgrading))) {
      return EUnitTickSerial::MotionState; // whom it collides with depends on what others focus on or make
    }
    const EUnitTickSerial reason = CaptureContacts(unit, in, reads);
    return reason == EUnitTickSerial::None && reads.mCount > SUnitTickReads::kMax ? EUnitTickSerial::Crowded : reason;
  }

  const char* UNIT_CheckTick(
    Unit& unit,
    const SUnitTickInput& in,
    const SUnitTickRecord& record,
    int& result,
    const SCheckedTickRun* const run
  )
  {
    static SImage sUnitImage;
    static SImage sMotionImage;
    static SImage sScrollerImage;
    static SImage sRequestImage;
    static SImage sSteeringImage;
    static SImage sBodyImage;
    static SNeighbours sNeighbours;
    static SUnitTickRecord sFinished;
    Sim& sim = *unit.SimulationRef;
    CUnitMotion& motion = *unit.UnitMotion;

    // The random stream as the tick leaves it, and the record with what the tick draws from it.
    alignas(CRandomStream) unsigned char random[sizeof(CRandomStream)];
    std::memcpy(random, static_cast<const void*>(sim.mRngState), sizeof(random));
    moho::math::Vector3f wobbleTarget = motion.mWobbleTarget;
    const bool draws = in.mHovers && record.mWobble.mDraws;
    if (draws) {
      const RUnitBlueprintPhysics& physics = unit.GetBlueprint()->Physics;
      CUnitMotion::DrawWobbleTarget(
        std::launder(reinterpret_cast<CRandomStream*>(random))->twister, physics, wobbleTarget
      );
      sFinished = record;
      (void)UNIT_FinishWobble(physics, wobbleTarget, record.mWobble, sFinished.mSway, sFinished.mPending);
    }
    const SUnitTickRecord& out = draws ? sFinished : record;

    sUnitImage.Take(unit);
    SkipUnitLinks(sUnitImage, unit);
    sMotionImage.Take(motion);
    SkipMotionLinks(sMotionImage, motion);
    SImage* images[] = {&sUnitImage, &sMotionImage, nullptr, nullptr, nullptr, nullptr};
    std::size_t imageCount = 2u;
    if (out.mScrolls) {
      sScrollerImage.Take(*unit.mScroller);
      images[imageCount++] = &sScrollerImage;
    }
    if (unit.mConsumptionData != nullptr) {
      sRequestImage.Take(*unit.mConsumptionData);
      images[imageCount++] = &sRequestImage;
    }
    if (unit.AiSteering != nullptr && !out.mWakesSteering) { // waking it is compared below
      const auto& steering = *static_cast<const CAiSteeringImpl*>(unit.AiSteering);
      sSteeringImage.Take(steering);
      sSteeringImage.SkipLink(steering.mCollisionInfo.mUnit);
      images[imageCount++] = &sSteeringImage;
    }
    if (in.mFlies) {
      sBodyImage.Take(*unit.mPhysBody);
      images[imageCount++] = &sBodyImage;
    }
    const auto put = [&](const auto& field, const auto& value) {
      static_assert(sizeof(field) == sizeof(value));
      for (std::size_t i = 0u; i < imageCount; ++i) {
        if (images[i]->Holds(&field)) {
          std::memcpy(images[i]->mBytes.data() + images[i]->OffsetOf(&field), &value, sizeof(field));
        }
      }
    };
    WriteBeforePose(unit, out, put);
    if (in.mFlies) {
      WriteFlight(unit, out.mFlight, put);
    }
    if (in.mHovers) {
      WriteSway(motion, out.mSway, put);
      put(motion.mWobbleTarget, wobbleTarget);
    }
    if (in.mFloats) {
      WriteWater(motion, out.mWater, put);
    }
    WriteAfterPose(unit, out, put);
    put(unit.mShootersHint, static_cast<std::uint8_t>(unit.mShootersHint & ~out.mClearedTaskHints));
    if (out.mClearsEconomyHint) {
      put(unit.mQueueHint, static_cast<std::uint8_t>(unit.mQueueHint & ~kEconomyHint));
    }
    put(
      unit.mInfoCache.mFormationLeadRef.ownerLinkSlot,
      WeakPtr<Unit>::EncodeOwnerLinkSlot(As<Unit>(out.mFormationLeader))
    );
    if (out.mRelinksPlatform) {
      put(motion.mRaisedPlatformUnit.ownerLinkSlot, WeakPtr<Unit>::EncodeOwnerLinkSlot(As<Unit>(out.mPlatform)));
    }
    if (out.mMoves) {
      put(unit.mPendingTransform, out.mPending);
      put(unit.mPendingVelocityScale, 1.0f);
    }
    if (out.mNotesBeatResources) {
      put(unit.mInBeatAccumulated, true);
    }
    if (out.mWakesSteering && unit.mPhysBody == nullptr) {
      sUnitImage.Skip(unit.mPhysBody);
    }
    const bool poseReachesOutside = POSE_ReachesOutside(unit);
    const auto hintsLeft = static_cast<std::uint8_t>(unit.mShootersHint & ~out.mClearedTaskHints);
    if (poseReachesOutside) {
      // A script its animation runs, such as a footfall's, may attach an effect and draw random numbers.
      sUnitImage.Skip(unit.mAttachedEntities);
      sUnitImage.Skip(unit.mShootersHint);
    }
    TakeNeighbours(sNeighbours, in, out, unit);

    CEconomy* const economy = unit.ArmyRef != nullptr ? unit.ArmyRef->GetEconomy() : nullptr;
    SEconValue resources = economy != nullptr ? economy->mResources : SEconValue{};
    SEconValue pending = economy != nullptr ? economy->mPendingResources : SEconValue{};
    if (out.mBanks) {
      resources.energy += out.mBanked.energy;
      resources.mass += out.mBanked.mass;
      pending.energy += out.mBanked.energy;
      pending.mass += out.mBanked.mass;
    }
    std::vector<Entity*> contacts;
    if (!out.mRelinksContacts) {
      for (const WeakPtr<Entity>& known : motion.mRaisedPlatformCandidates) {
        contacts.push_back(known.GetObjectPtr());
      }
    } else if (out.mLinksContacts) {
      for (std::uint32_t i = 0u; i < in.mContactCount; ++i) {
        contacts.push_back(As<Entity>(in.mContacts[i].mEntity));
      }
    }
    const std::size_t beatListed = sim.mBeatAccumulated.size() + (out.mNotesBeatResources && !unit.mInBeatAccumulated);
    const std::size_t notedBefore = MOTION_NotedQueries();
    const bool linksLast = out.mHealthChanges || (out.mMoves && unit.ListIsSingleton());
    const SEconTotals totals = economy != nullptr ? economy->mTotals : SEconTotals{};

    sInCheckedTick = true;
    result = run != nullptr ? run->mRun(unit, run->mContext) : unit.TaskTick();
    sInCheckedTick = false;

    for (std::size_t i = 0u; i < imageCount; ++i) {
      const std::size_t at = images[i]->FirstDifference();
      if (at != images[i]->mBytes.size()) {
        return images[i] == &sSteeringImage ? "steering"
          : images[i] == &sBodyImage        ? "physics body"
                                            : NameOf(unit, motion, images[i]->mLive + at);
      }
    }
    for (std::size_t i = 0u; i < sNeighbours.mCount; ++i) {
      const SImage& image = sNeighbours.mImages[i];
      const std::size_t at = image.FirstDifference();
      if (at != image.mBytes.size()) {
        return "motion of a unit it touches";
      }
    }
    if (economy != nullptr && std::memcmp(&economy->mResources, &resources, sizeof(resources)) != 0) {
      return "stored resources";
    }
    if (economy != nullptr && std::memcmp(&economy->mPendingResources, &pending, sizeof(pending)) != 0) {
      return "pending resources";
    }
    if (!std::equal(
          contacts.begin(),
          contacts.end(),
          motion.mRaisedPlatformCandidates.begin(),
          motion.mRaisedPlatformCandidates.end(),
          [](const Entity* const expected, const WeakPtr<Entity>& link) {
      return link.GetObjectPtr() == expected;
    }
        )) {
      return "contact links";
    }
    if (sim.mBeatAccumulated.size() != beatListed) {
      return "list of units with resources";
    }
    // The write-back needs no gather prepared for the next step: its ticks are computed from gathers of their own.
    if (MOTION_NotedQueries() != notedBefore + (run == nullptr && out.mNotesGather && sim_MotionPrepass)) {
      return "noted gather";
    }
    if (
      linksLast && sim.mCoordEntities.mPrev != static_cast<TDatListItem<Entity, EntityDirtyList>*>(&unit) &&
      sim.mCoordEntities.mNext != static_cast<TDatListItem<Entity, EntityDirtyList>*>(&unit)
    ) {
      return "list of moved entities";
    }
    if (economy != nullptr && std::memcmp(&economy->mTotals, &totals, sizeof(totals)) != 0) {
      return "economy totals";
    }
    if (!poseReachesOutside && std::memcmp(random, static_cast<const void*>(sim.mRngState), sizeof(random)) != 0) {
      return "random stream";
    }
    sScriptedPoses += poseReachesOutside ? 1u : 0u;
    if ((unit.mShootersHint | Entity::kHintChildren) != (hintsLeft | Entity::kHintChildren)) {
      return "task hints";
    }
    if (result != static_cast<int>(TASKSTATUS_Wait)) {
      return "task status";
    }
    if (out.mWakesSteering && unit.mPhysBody == nullptr) {
      return "physics body";
    }
    return nullptr;
  }

  bool UNIT_TickSplit(
    Entity& entity,
    int& result
  )
  {
    if (sInCheckedTick) {
      return false;
    }
    Unit* const unit = entity.IsUnit();
    if (unit == nullptr || unit->SimulationRef == nullptr || !UNIT_MayTickSplit(*unit)) {
      return false;
    }
    static std::uint32_t sReportTick = 0u;
    if (const std::uint32_t tick = unit->SimulationRef->mCurTick; tick % 500u == 0u && tick != sReportTick) {
      sReportTick = tick;
      UNIT_ReportSplitTicks();
    }

    const ERuleBPUnitMovementType type = unit->GetBlueprint()->Physics.MotionType;
    SCoverage& coverage = sCoverage
      [type == RULEUMT_Water || type == RULEUMT_SurfacingSub ? 4
         : type == RULEUMT_Hover                             ? 3
         : type == RULEUMT_Air                               ? 2
         : unit->mIsEngineer                                 ? 1
                                                             : 0];
    EUnitTickSerial reason = UNIT_CaptureTick(*unit, false, sInput, sReads);
    if (reason == EUnitTickSerial::None) {
      reason = UNIT_ComputeTick(sInput, sRecord);
    }
    if (reason == EUnitTickSerial::None) {
      ++sCompared;
      sGathers += sInput.mGathers ? 1u : 0u;
      sPushes += sRecord.mPushCount;
      sSlaved += sInput.mHasSlavedTarget ? 1u : 0u;
      const char* const difference = UNIT_CheckTick(*unit, sInput, sRecord, result);
      if (difference != nullptr && ++sDifferent <= 60u) {
        scfa::Warnf(
          "UNITCOMPUTE difference: unit 0x%08x %s beat %u: %s",
          static_cast<unsigned>(unit->GetEntityId()),
          unit->GetBlueprintId(),
          static_cast<unsigned>(unit->SimulationRef->mCurTick),
          difference
        );
      }
    } else {
      sInCheckedTick = true;
      result = unit->TaskTick();
      sInCheckedTick = false;
    }
    ++coverage.mTicks[static_cast<std::size_t>(reason)];
    return true;
  }

  void UNIT_ReportSplitTicks()
  {
    static constexpr const char* kKinds[] = {"ground units", "ground engineers", "aircraft", "hovering units", "ships"};
    for (std::size_t kind = 0u; kind < std::size(sCoverage); ++kind) {
      const SCoverage& coverage = sCoverage[kind];
      std::uint64_t ticks = 0u;
      for (std::size_t i = 0u; i < kReasons; ++i) {
        ticks += coverage.mTicks[i];
      }
      if (ticks == 0u) {
        continue;
      }
      for (std::size_t i = 0u; i < kReasons; ++i) {
        if (coverage.mTicks[i] == 0u) {
          continue;
        }
        scfa::Logf(
          "UNITCOMPUTE %s: %s: %llu of %llu ticks (%.2f %%)",
          kKinds[kind],
          i == 0u ? "split" : UNIT_TickSerialName(static_cast<EUnitTickSerial>(i)),
          static_cast<unsigned long long>(coverage.mTicks[i]),
          static_cast<unsigned long long>(ticks),
          100.0 * static_cast<double>(coverage.mTicks[i]) / static_cast<double>(ticks)
        );
      }
    }
    if (sCompared != 0u) {
      scfa::Logf(
        "UNITCOMPUTE %llu compared, %llu different; %llu gathers, %llu pushes, %llu with a body target, %llu with a "
        "pose that may run scripts",
        static_cast<unsigned long long>(sCompared),
        static_cast<unsigned long long>(sDifferent),
        static_cast<unsigned long long>(sGathers),
        static_cast<unsigned long long>(sPushes),
        static_cast<unsigned long long>(sSlaved),
        static_cast<unsigned long long>(sScriptedPoses)
      );
    }
  }
} // namespace moho

#endif
