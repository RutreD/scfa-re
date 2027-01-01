// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/NavigatorsAhead.h"
#include "moho/unit/UnitTickAhead.h"

#if SCFA_ARCH_64BIT // sim_UnitTicksAhead

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiNavigatorImpl.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/PoseJobs.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/Prop.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SPhysBody.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/UnitTickCapture.h"
#include "moho/unit/UnitTickCompute.h"
#include "moho/unit/UnitTickPlace.h"
#include "moho/unit/UnitTickStamps.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "scfa/core/utils/Logging.h"

extern bool sim_BusyAttachHint;
extern bool sim_EconomyEventHint;

namespace moho
{
  bool sim_UnitTicksAhead = true;
  TConVar<bool> gTConVar_sim_UnitTicksAhead(
    "sim_UnitTicksAhead",
    "64-bit: the ticks of units are computed on the sim workers before the units' turns (when sim_Workers > 1) "
    "and written back in turn; a tick that read something changed since runs as before (same results).",
    &sim_UnitTicksAhead
  );
  bool sim_UnitTicksAheadAir = true;
  TConVar<bool> gTConVar_sim_UnitTicksAheadAir(
    "sim_UnitTicksAheadAir",
    "With sim_UnitTicksAhead: also the ticks of aircraft in the air that have no target (same results).",
    &sim_UnitTicksAheadAir
  );
  bool sim_UnitTicksAheadHover = true;
  TConVar<bool> gTConVar_sim_UnitTicksAheadHover(
    "sim_UnitTicksAheadHover",
    "With sim_UnitTicksAhead: also the ticks of hovering units (same results).",
    &sim_UnitTicksAheadHover
  );
  bool sim_UnitTicksAheadWobble = true;
  TConVar<bool> gTConVar_sim_UnitTicksAheadWobble(
    "sim_UnitTicksAheadWobble",
    "With sim_UnitTicksAheadHover: also in every fifth step, in which they draw random numbers (same results).",
    &sim_UnitTicksAheadWobble
  );
  bool sim_UnitTicksAheadNaval = true;
  TConVar<bool> gTConVar_sim_UnitTicksAheadNaval(
    "sim_UnitTicksAheadNaval",
    "With sim_UnitTicksAhead: also the ticks of ships, submarines and floating ground units (same results).",
    &sim_UnitTicksAheadNaval
  );
  bool sim_UnitTicksAheadCheck = false;
  TConVar<bool> gTConVar_sim_UnitTicksAheadCheck(
    "sim_UnitTicksAheadCheck",
    "With sim_UnitTicksAhead: every tick computed ahead is computed again in the unit's turn, and its inputs and "
    "results are compared bit by bit (UNITAHEAD lines for differences).",
    &sim_UnitTicksAheadCheck
  );
  int sim_UnitTicksAheadMin = 384; // from this many on whole steps got shorter; with 192 to 256 they gained nothing
  TConVar<int> gTConVar_sim_UnitTicksAheadMin(
    "sim_UnitTicksAheadMin",
    "With sim_UnitTicksAhead: with fewer moving ground units and ships, hovering units and aircraft than this all "
    "tick as before, as handing them to the workers costs more than it saves.",
    &sim_UnitTicksAheadMin
  );

  namespace
  {
    constexpr std::uint8_t kEconomyHint = 8u;
    constexpr std::size_t kChunk = 32u;      // units a worker takes at a time
    constexpr std::size_t kLookAhead = 256u; // how many units may have gone from the order in one place

    using Bits3 = std::array<std::uint32_t, 3>;
    using Bits7 = std::array<std::uint32_t, 7>;

    template <class T>
    [[nodiscard]] T* As(
      const SOpaqueHandle handle
    ) noexcept
    {
      return static_cast<T*>(const_cast<void*>(handle.mObject));
    }

    template <class T>
    [[nodiscard]] bool Same(
      const T& a,
      const T& b
    ) noexcept
    {
      return std::memcmp(&a, &b, sizeof(T)) == 0;
    }

    [[nodiscard]] std::uint32_t Bits(
      const float value
    ) noexcept
    {
      return std::bit_cast<std::uint32_t>(value);
    }

    template <std::size_t N, class T>
    [[nodiscard]] std::array<std::uint32_t, N> Words(
      const T& value
    ) noexcept
    {
      static_assert(sizeof(T) == N * sizeof(std::uint32_t));
      std::array<std::uint32_t, N> words;
      std::memcpy(words.data(), &value, sizeof(T));
      return words;
    }

    /**
     * What the end of a unit's tick, after its animation, reads of the unit.
     */
    struct STailValues
    {
      const CEconStorage* mStorage;
      const CEconRequest* mRequest;
      std::uint32_t mHealth;
      std::uint32_t mMaxHealth;
      std::uint32_t mRegenRate;
      std::uint32_t mProductionEnergy;
      std::uint32_t mProductionMass;
      std::uint32_t mProductionScale;
      std::uint32_t mRequestedEnergy;
      std::uint32_t mRequestedMass;
      std::uint32_t mGrantedEnergy;
      std::uint32_t mGrantedMass;
      std::uint32_t mSpentEnergy;
      std::uint32_t mSpentMass;
      std::uint32_t mProducedEnergy;
      std::uint32_t mProducedMass;
      std::uint32_t mResourceConsumed;
      std::uint8_t mDead;
      std::uint8_t mBeingBuilt;
      std::uint8_t mConsumptionActive;
      std::uint8_t mProductionActive;
    };

    /**
     * Every plain value of a unit and its motion that a tick reads, or that its record was compared with. Read once
     * when the tick is computed and again in the unit's turn: floats as their bits, no padding, so memcmp decides.
     */
    struct SOwnValues
    {
      STailValues mTail;
      std::uint64_t mStates;
      const CUnitCommandQueue* mQueue;
      const CUnitMotion* mMotion;
      const CAniActor* mActor;
      const void* mGuardFormation;
      const void* mGuarded;
      const void* mFormationLeader;
      const void* mFormationLayer;
      std::uint64_t mFormationNumber;
      const CPathPoint* mNextWaypoint;
      const CPathPoint* mFollowingWaypoint;
      const void* mPlatform;
      Bits7 mCurTransform;
      Bits7 mLastTransform;
      Bits7 mPending;
      std::uint32_t mLayer;
      std::uint32_t mMoveSpeedMult;
      std::uint32_t mAccelerationMult;
      std::uint32_t mTurnMult;
      std::uint32_t mStunTicks;
      std::uint32_t mFormationTopSpeed;
      std::uint32_t mFormationDistance;
      std::uint32_t mFormationPriority;
      Bits3 mFormationHeading;
      Bits3 mTargetPosition;
      Bits3 mFormationVec;
      Bits3 mPos;
      Bits3 mVelocity;
      Bits3 mAcceleration;
      std::uint32_t mFuelUseTime;
      std::uint32_t mMotionState;
      std::uint32_t mHorzEvent;
      std::uint32_t mPreparationTick;
      std::uint32_t mLayerTransitionTicks;
      std::uint8_t mTaskHints;
      std::uint8_t mGuardedByHint;
      std::uint8_t mQueueHint;
      std::uint8_t mDestroyQueued;
      std::uint8_t mAltFootprint;
      std::uint8_t mTerrainType;
      std::uint8_t mWholeMap;
      std::uint8_t mBusy;
      std::uint8_t mHasFormationSpeedData;
      std::uint8_t mSlavedWeaponHint;
      std::uint8_t mIsBeingPushed;
      std::uint8_t mInStateTransition;
      std::uint8_t mProcessSurfaceCollision;
      std::uint8_t mTurningToSlavedTarget;
      std::uint8_t mUnused[2];
    };
    static_assert(std::has_unique_object_representations_v<SOwnValues>, "padding would be compared too");

    /**
     * The same of what only an aircraft's tick reads.
     */
    struct SFlightValues
    {
      std::uint64_t mHeights; // heights of the map changed since: an aircraft looks far ahead
      std::uint64_t mConstants;
      std::array<std::uint32_t, sizeof(SPhysBody) / sizeof(std::uint32_t)> mBody;
      Bits3 mGravity;
      Bits3 mPreviousVelocity;
      Bits3 mForce;
      Bits3 mTorque;
      std::uint32_t mVelocityScale;
      std::uint32_t mTargetElevation;
      std::uint32_t mCurElevation;
      std::uint32_t mNewElevation;
      std::uint32_t mElevationOffset;
      std::uint32_t mRandomElevation;
      std::uint32_t mFuelRatio;
      std::uint32_t mLookAheadMult;
      std::uint32_t mLayer;
      std::uint32_t mVertEvent;
      std::uint32_t mCarrierEvent;
      std::uint32_t mCombatState;
      std::uint32_t mCombatStateTimeoutTick;
      std::uint32_t mSustainedTurnTicks;
      const Entity* mFocus;
      std::uint32_t mFocusX;
      std::uint32_t mFocusZ;
      std::uint32_t mCirclingElevation;
      std::uint32_t mCirclingRadius;
      std::uint8_t mCirclingFlipped;
      std::uint8_t mAlwaysUseTopSpeed;
      std::uint8_t mHasDoneCallback;
      std::uint8_t mHasTarget;
      std::uint8_t mUnused[4];
    };
    static_assert(std::has_unique_object_representations_v<SFlightValues>);

    void ReadFlight(
      const Unit& unit,
      SFlightValues& v
    )
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      const SPhysConstants* const constants = unit.SimulationRef->mPhysConstants;
      v.mHeights = HeightFieldRevision();
      v.mConstants = reinterpret_cast<std::uintptr_t>(constants);
      v.mBody = Words<std::tuple_size_v<decltype(v.mBody)>>(*unit.mPhysBody);
      v.mGravity = Words<3>(constants->mGravity);
      v.mPreviousVelocity = Words<3>(motion.mPreviousVelocity);
      v.mForce = Words<3>(motion.mForce);
      v.mTorque = Words<3>(motion.mTorque);
      v.mVelocityScale = Bits(unit.mVarDat.mCurImpactValue);
      v.mTargetElevation = Bits(motion.mTargetElevation);
      v.mCurElevation = Bits(motion.mCurElevation);
      v.mNewElevation = Bits(motion.mNewElevation);
      v.mElevationOffset = Bits(unit.mUnitVarDat.mAttributes.spawnElevationOffset);
      v.mRandomElevation = Bits(motion.mRandomElevation);
      v.mFuelRatio = Bits(unit.mUnitVarDat.mFuelRatio);
      v.mLookAheadMult = Bits(ReadSimConVar(unit.SimulationRef, gSimConVar_AirLookAheadMult));
      v.mLayer = static_cast<std::uint32_t>(motion.mLayer);
      v.mVertEvent = static_cast<std::uint32_t>(motion.mVertEvent);
      v.mCarrierEvent = static_cast<std::uint32_t>(motion.mCarrierEvent);
      v.mCombatState = static_cast<std::uint32_t>(motion.mCombatState);
      v.mCombatStateTimeoutTick = motion.mCombatStateTimeoutTick;
      v.mSustainedTurnTicks = static_cast<std::uint32_t>(motion.mSustainedTurnTicks);
      const Entity* const focus = unit.GetFocusEntity();
      v.mFocus = focus;
      v.mFocusX = focus != nullptr ? Bits(focus->mVarDat.mCurTransform.pos_.x) : 0u;
      v.mFocusZ = focus != nullptr ? Bits(focus->mVarDat.mCurTransform.pos_.z) : 0u;
      v.mCirclingElevation = Bits(motion.mCirclingElevationOffset);
      v.mCirclingRadius = Bits(motion.mCirclingRadiusRatio);
      v.mCirclingFlipped = motion.mCirclingDirFlipped ? 1u : 0u;
      v.mAlwaysUseTopSpeed = motion.mAlwaysUseTopSpeed ? 1u : 0u;
      v.mHasDoneCallback = motion.mHasDoneCallback ? 1u : 0u;
      v.mHasTarget = UNIT_FliesAtTarget(unit) ? 1u : 0u;
      std::memset(v.mUnused, 0, sizeof(v.mUnused));
    }

    /**
     * The same of what only a hovering unit's tick reads.
     */
    struct SHoverValues
    {
      std::array<Bits3, 3> mSway;
      Bits3 mWobbleTarget;
      std::uint32_t mElevation;
      std::uint32_t mUnused;
    };
    static_assert(std::has_unique_object_representations_v<SHoverValues> && sizeof(SHoverValues) % 8u == 0u);

    void ReadHover(
      const Unit& unit,
      SHoverValues& v
    ) noexcept
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      v.mSway = {Words<3>(motion.mBodyTiltOffset), Words<3>(motion.mWobbleOffset), Words<3>(motion.mWobbleVelocity)};
      v.mWobbleTarget = Words<3>(motion.mWobbleTarget);
      v.mElevation = Bits(unit.mUnitVarDat.mAttributes.spawnElevationOffset);
      v.mUnused = 0u;
    }

    /**
     * The same of what only the tick of a unit on or under the water reads.
     */
    struct SWaterValues
    {
      Bits3 mTilt;
      Bits3 mRecoil;
      Bits3 mDive;
      std::uint32_t mDepth;
      std::uint32_t mDivingSpeed;
      std::uint32_t mDepthLimit;
    };
    static_assert(std::has_unique_object_representations_v<SWaterValues> && sizeof(SWaterValues) % 8u == 0u);

    void ReadWater(
      const Unit& unit,
      SWaterValues& v
    ) noexcept
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      v.mTilt = Words<3>(motion.mBodyTiltOffset);
      v.mRecoil = Words<3>(motion.mRecoilImpulse);
      v.mDive = Words<3>(motion.mDiveRoll);
      v.mDepth = Bits(motion.mSubElevation);
      v.mDivingSpeed = Bits(motion.mDivingSpeed);
      v.mDepthLimit = Bits(unit.mUnitVarDat.mAttributes.spawnElevationOffset);
    }

    void ReadTail(
      const Unit& unit,
      STailValues& v
    ) noexcept
    {
      const SSTIUnitVariableData& data = unit.mUnitVarDat;
      const CEconRequest* const request = unit.mConsumptionData;
      v.mStorage = unit.mExtraStorage;
      v.mRequest = request;
      v.mHealth = Bits(unit.mVarDat.mHealth);
      v.mMaxHealth = Bits(unit.mVarDat.mMaxHealth);
      v.mRegenRate = Bits(data.mAttributes.regenRate);
      v.mProductionEnergy = Bits(data.mAttributes.productionPerSecondEnergy);
      v.mProductionMass = Bits(data.mAttributes.productionPerSecondMass);
      v.mProductionScale = unit.ArmyRef != nullptr ? Bits(unit.ArmyRef->ProductionScale) : 0u;
      v.mRequestedEnergy = request != nullptr ? Bits(request->mRequested.energy) : 0u;
      v.mRequestedMass = request != nullptr ? Bits(request->mRequested.mass) : 0u;
      v.mGrantedEnergy = request != nullptr ? Bits(request->mGranted.energy) : 0u;
      v.mGrantedMass = request != nullptr ? Bits(request->mGranted.mass) : 0u;
      v.mSpentEnergy = Bits(data.mResourcesSpent.ENERGY);
      v.mSpentMass = Bits(data.mResourcesSpent.MASS);
      v.mProducedEnergy = Bits(data.mProduced.ENERGY);
      v.mProducedMass = Bits(data.mProduced.MASS);
      v.mResourceConsumed = Bits(unit.ResourceConsumed);
      v.mDead = unit.IsDead() ? 1u : 0u;
      v.mBeingBuilt = unit.IsBeingBuilt() ? 1u : 0u;
      v.mConsumptionActive = unit.ConsumptionActive ? 1u : 0u;
      v.mProductionActive = unit.ProductionActive ? 1u : 0u;
    }

    void ReadOwn(
      const Unit& unit,
      SOwnValues& v
    ) noexcept
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      const SSTIUnitVariableData& data = unit.mUnitVarDat;
      const SInfoCache& cache = unit.mInfoCache;
      const auto hint = [](const std::uint8_t& byte) {
        return std::atomic_ref<std::uint8_t>(const_cast<std::uint8_t&>(byte)).load(std::memory_order_relaxed);
      };
      ReadTail(unit, v.mTail);
      v.mStates = data.mUnitStates;
      v.mQueue = unit.CommandQueue;
      v.mMotion = &motion;
      v.mActor = unit.AniActor;
      v.mGuardFormation = unit.GuardFormation;
      v.mGuarded = unit.GuardedUnitRef.ownerLinkSlot;
      v.mFormationLeader = cache.mFormationLeadRef.ownerLinkSlot;
      v.mFormationLayer = cache.mFormationLayer;
      v.mFormationNumber = cache.mFormationNumber;
      v.mNextWaypoint = motion.mNextWaypoint;
      v.mFollowingWaypoint = motion.mFollowingWaypoint;
      v.mPlatform = motion.mRaisedPlatformUnit.ownerLinkSlot;
      v.mCurTransform = Words<7>(unit.mVarDat.mCurTransform);
      v.mLastTransform = Words<7>(unit.mVarDat.mLastTransform);
      v.mPending = Words<7>(unit.mPendingTransform);
      v.mLayer = static_cast<std::uint32_t>(unit.mVarDat.mLayerMask);
      v.mMoveSpeedMult = Bits(data.mAttributes.moveSpeedMult);
      v.mAccelerationMult = Bits(data.mAttributes.accelerationMult);
      v.mTurnMult = Bits(data.mAttributes.turnMult);
      v.mStunTicks = static_cast<std::uint32_t>(data.mStunTicks);
      v.mFormationTopSpeed = Bits(cache.mFormationTopSpeed);
      v.mFormationDistance = Bits(cache.mFormationDistanceMetric);
      v.mFormationPriority = static_cast<std::uint32_t>(cache.mFormationPriorityOrder);
      v.mFormationHeading = Words<3>(cache.mFormationHeadingHint);
      v.mTargetPosition = Words<3>(motion.mTargetPosition);
      v.mFormationVec = Words<3>(motion.mFormationVec);
      v.mPos = Words<3>(motion.mPos);
      v.mVelocity = Words<3>(motion.mVelocity);
      v.mAcceleration = Words<3>(motion.mAcceleration);
      v.mFuelUseTime = Bits(motion.mFuelUseTime);
      v.mMotionState = static_cast<std::uint32_t>(motion.mMotionState);
      v.mHorzEvent = static_cast<std::uint32_t>(motion.mHorzEvent);
      v.mPreparationTick = static_cast<std::uint32_t>(motion.mPreparationTick);
      v.mLayerTransitionTicks = Bits(motion.mLayerTransitionTicks);
      v.mTaskHints = static_cast<std::uint8_t>(hint(unit.mShootersHint) & ~Entity::kHintChildren);
      v.mGuardedByHint = unit.mGuardedByHint;
      v.mQueueHint = hint(unit.mQueueHint);
      v.mDestroyQueued = unit.DestroyQueuedFlag;
      v.mAltFootprint = unit.mVarDat.mUsingAltFootprint;
      v.mTerrainType = unit.CurrentTerrainType;
      v.mWholeMap = unit.ArmyRef != nullptr && unit.ArmyRef->UseWholeMap() ? 1u : 0u;
      v.mBusy = unit.mUnitVarDat.mIsBusy ? 1u : 0u;
      v.mHasFormationSpeedData = cache.mHasFormationSpeedData ? 1u : 0u;
      v.mSlavedWeaponHint = motion.mSlavedWeaponHint;
      v.mIsBeingPushed = motion.mIsBeingPushed ? 1u : 0u;
      v.mInStateTransition = motion.mInStateTransition ? 1u : 0u;
      v.mProcessSurfaceCollision = motion.mProcessSurfaceCollision ? 1u : 0u;
      v.mTurningToSlavedTarget = motion.mTurningToSlavedTarget ? 1u : 0u;
      v.mUnused[0] = v.mUnused[1] = 0u;
    }

    /**
     * What every tick reads of the map, the switches and the sim.
     */
    struct SStageValues
    {
      const void* mHeightField;
      const void* mHeights;
      const void* mTerrainTypes;
      const void* mBlocking;
      const void* mGrid;
      std::array<std::int32_t, 4> mPlayable;
      std::int32_t mTerrainTypeWidth;
      std::uint32_t mSeaLevel;
      std::uint32_t mTick;
      std::uint8_t mWaterEnabled;
      std::uint8_t mWaterBodies;
      std::uint8_t mSyncLog;
      std::uint8_t mHints;
      std::uint8_t mCollisionsOff;
      std::uint8_t mUnused[7];
    };
    static_assert(std::has_unique_object_representations_v<SStageValues>);

    void ReadStage(
      Sim& sim,
      SStageValues& v
    )
    {
      const STIMap& map = *sim.mMapData;
      v.mHeightField = map.mHeightField.get();
      v.mHeights = map.mHeightField->data;
      v.mTerrainTypes = map.mTerrainType.data;
      v.mBlocking = map.mBlocking;
      v.mGrid = sim.mOGrid;
      v.mPlayable = {map.mPlayableRect.x0, map.mPlayableRect.z0, map.mPlayableRect.x1, map.mPlayableRect.z1};
      v.mTerrainTypeWidth = map.mTerrainType.width;
      v.mSeaLevel = Bits(map.mWaterElevation);
      v.mTick = sim.mCurTick;
      v.mWaterEnabled = map.mWaterEnabled;
      v.mWaterBodies = map.HasWaterBodies() ? 1u : 0u;
      v.mSyncLog = sim.IsSyncLogOn() ? 1u : 0u;
      v.mHints = sim_TaskTickHint && sim_HotHints && sim_EconomyEventHint && sim_BusyAttachHint ? 1u : 0u;
      v.mCollisionsOff = ReadSimConVar(&sim, gSimConVar_AI_DebugCollision) ? 1u : 0u;
      std::memset(v.mUnused, 0, sizeof(v.mUnused));
    }

    /**
     * Which parts of a record a commit has to write; what stays as it was is left alone.
     */
    enum : std::uint32_t
    {
      fTaskHints = 1u << 0,
      fEconomyHint = 1u << 1,
      fGuardedHint = 1u << 2,
      fLeader = 1u << 3,
      fCache = 1u << 4,
      fLayer = 1u << 5,
      fRelink = 1u << 6,
      fMotion = 1u << 7,
      fDrops = 1u << 8,
      fWake = 1u << 9,
      fPlatform = 1u << 10,
      fMoves = 1u << 11,
      fStun = 1u << 12,
      fScroll = 1u << 13,
      fBusy = 1u << 14,
      fHealth = 1u << 15,
      fEconomy = 1u << 16,
      fRequest = 1u << 17,
      fBanks = 1u << 18,
      fNotes = 1u << 19,
      fFlight = 1u << 20, // an aircraft: SFlight follows the record
      fHover = 1u << 21,  // a hovering unit: SHover follows the record
      fWater = 1u << 22,  // a unit on or under the water: SWater follows the record
    };

    /**
     * What only the tick of an aircraft has.
     */
    struct SFlight
    {
      SFlightValues mValues;
      SUnitFlightRecord mRecord;
    };

    /**
     * What only the tick of a hovering unit has.
     */
    struct SHover
    {
      SHoverValues mValues;
      surface_motion::SHoverSway mSway;
      SUnitWobbleRest mWobble;
      std::uint32_t mUnused;
    };

    /**
     * What only the tick of a unit on or under the water has.
     */
    struct SWater
    {
      SWaterValues mValues;
      SUnitWaterState mState;
      std::uint32_t mUnused;
    };

    /**
     * A tick that waits for its turn; what only its kind of unit has, its pushes, new contacts and the keys of what it
     * read follow behind it.
     */
    struct SPrepared
    {
      std::uint32_t mFlags;
      std::uint8_t mTaskHints;
      std::uint8_t mPushes;
      std::uint8_t mContacts;
      std::uint8_t mKeys;
      EPosePlan mPosePlan;
      bool mHasFormationSpeedData;
      void* mPose;
      SOwnValues mOwn;
      SUnitMotionValues mMotion;
      std::int32_t mStunTicks;
      VTransform mPending;
      Unit* mPlatform;
      Unit* mLeader;
      CFormationInstance* mLayer;
      std::uint64_t mFormationNumber;
      float mTopSpeed;
      float mDistance;
      std::int32_t mPriority;
      moho::math::Vector3f mHeading;
      float mHealth;
      float mResourceConsumed;
      SResourcePair mGranted;
      SResourcePair mSpent;
      SResourcePair mProduced;
      SResourcePair mBanked;
      SScrollState mScroll;
    };
    static_assert(SUnitTickReads::kMax + 2u <= std::numeric_limits<std::uint8_t>::max());
    static_assert(sizeof(SPrepared) % alignof(SFlight) == 0u && sizeof(SFlight) % alignof(void*) == 0u);
    static_assert(sizeof(SHover) % alignof(void*) == 0u && sizeof(SHover) <= sizeof(SFlight));
    static_assert(sizeof(SWater) % alignof(void*) == 0u && sizeof(SWater) <= sizeof(SFlight));

    [[nodiscard]] const SFlight& FlightOf(
      const SPrepared& p
    ) noexcept
    {
      return *reinterpret_cast<const SFlight*>(&p + 1);
    }

    [[nodiscard]] const SHover& HoverOf(
      const SPrepared& p
    ) noexcept
    {
      return *reinterpret_cast<const SHover*>(&p + 1);
    }

    [[nodiscard]] const SWater& WaterOf(
      const SPrepared& p
    ) noexcept
    {
      return *reinterpret_cast<const SWater*>(&p + 1);
    }

    [[nodiscard]] const SUnitTickPush* PushesOf(
      const SPrepared& p
    ) noexcept
    {
      const auto* const behind = reinterpret_cast<const std::byte*>(&p + 1);
      return reinterpret_cast<const SUnitTickPush*>(
        behind +
        ((p.mFlags & fFlight) != 0u    ? sizeof(SFlight)
           : (p.mFlags & fHover) != 0u ? sizeof(SHover)
           : (p.mFlags & fWater) != 0u ? sizeof(SWater)
                                       : 0u)
      );
    }

    constexpr std::size_t kLargest = sizeof(SPrepared) + sizeof(SFlight) +
      SUnitTickRecord::kMaxPushes * sizeof(SUnitTickPush) + SUnitTickInput::kMaxContacts * sizeof(Entity*) +
      (SUnitTickReads::kMax + 2u) * sizeof(std::uint32_t) + 16u;

    struct SSlot
    {
      Entity* mEntity;
      const SPrepared* mPrepared;  // null: the ordinary tick
      CPlaceStamps::SCells mPlace; // where on the map the tick read
    };
    struct SCheckedTick
    {
      SUnitTickInput mInput;
      SUnitTickRecord mRecord;
      SUnitTickReads mReads;
      bool mPlaceHolds = true; // the place the tick is dropped for holds all it looked at
    };
    struct SChunk
    {
      std::unique_ptr<std::byte[]> mBytes;
      std::unique_ptr<std::byte[]> mPoses;
      std::size_t mUsed = 0u;
      std::size_t mPoseCount = 0u;
    };

    struct SAhead
    {
      std::vector<std::uint32_t> mOrder;     // ids of the units it is for, in the order of this tick's turns
      std::vector<std::uint32_t> mOrderPrev; // the last tick's: slot i
      std::size_t mMoving = 0u;              // how many of mOrder moved
      bool mNotes = false;                   // whether this tick's order is noted
      std::vector<SSlot> mSlots;
      std::vector<SChunk> mChunks;
      std::vector<SCheckedTick> mChecked; // only with the check on
      std::size_t mCount = 0u;
      std::size_t mCursor = 0u;
      const CEntityFlatList* mFlat = nullptr;
      SStageValues mStage{};
      std::uint32_t mTick = 0u;
      const Sim* mSim = nullptr;
      bool mChecking = false;
      bool mInChecked = false; // the unit ticks inside CheckLeft
      SUnitTicksAheadCounts mCounts{};
    } sAhead;

    /**
     * One bit for every key: set, some object with that key changed. Two objects that share a key cost an ordinary
     * tick, nothing else.
     */
    constexpr std::size_t kStampWords = (std::size_t{1} << kUnitInputKeyBits) / 64u;
    alignas(64) std::uint64_t sStamps[kStampWords];

    void Stamp(
      const std::uint32_t key
    ) noexcept
    {
      sStamps[key / 64u] |= std::uint64_t{1} << (key % 64u);
    }

    [[nodiscard]] bool IsStamped(
      const std::uint32_t key
    ) noexcept
    {
      return (sStamps[key / 64u] >> (key % 64u) & 1u) != 0u;
    }

    CPlaceStamps sPlaceStamps;

    void StampPlace(
      const float minX,
      const float maxX,
      const float minZ,
      const float maxZ
    ) noexcept
    {
      sPlaceStamps.Stamp(CPlaceStamps::CellsOf(minX, maxX, minZ, maxZ));
    }

    /**
     * The places whose ground and collision shapes the tick read: around where the unit is, where its step led, and
     * the box it looked for contacts in.
     */
    [[nodiscard]] SMapBox PlaceOf(
      const SUnitTickInput& in,
      const SUnitTickRecord& out,
      const SUnitTickReads& reads
    ) noexcept
    {
      const RUnitBlueprint& blueprint = *in.mBlueprint;
      const SFootprint& footprint = *in.mFootprint;
      // The corners it stands on turn with it; the sum of the half sizes holds them at every angle.
      const float body = 0.5f * (blueprint.mSizeX + blueprint.mSizeZ);
      const float reach = 2.0f + std::max(body, static_cast<float>(std::max(footprint.mSizeX, footprint.mSizeZ)));
      SMapBox place = reads.mGathered;
      for (const moho::math::Vector3f* const at : {&in.mCurTransform.pos_, &out.mTried}) {
        place.Add(at->x - reach, at->z - reach);
        place.Add(at->x + reach, at->z + reach);
      }
      return place;
    }

    [[nodiscard]] std::uint32_t FlagsOf(
      const Unit& unit,
      const SUnitTickInput& in,
      const SUnitTickRecord& out,
      const bool relinks
    ) noexcept
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      const SInfoCache& cache = unit.mInfoCache;
      const SSTIUnitVariableData& data = unit.mUnitVarDat;
      const auto when = [](const bool condition, const std::uint32_t flag) {
        return condition ? flag : 0u;
      };
      const auto* const layer = As<CFormationInstance>(out.mFormationLayer);
      std::uint32_t flags = when(out.mClearedTaskHints != 0u, fTaskHints) | when(out.mClearsEconomyHint, fEconomyHint) |
        when(out.mClearsGuardedByHint, fGuardedHint) | when(relinks, fRelink) | when(out.mDropsWaypoints, fDrops) |
        when(out.mWakesSteering, fWake) | when(out.mMoves, fMoves) | when(out.mScrolls, fScroll) |
        when(data.mIsBusy, fBusy) | when(out.mHealthChanges, fHealth) | when(out.mBanks, fBanks) |
        when(out.mNotesBeatResources, fNotes) | when(data.mStunTicks != out.mStunTicks, fStun) |
        when(cache.mFormationLeadRef.GetObjectPtr() != As<Unit>(out.mFormationLeader), fLeader) |
        when(cache.mFormationLayer != layer || cache.mFormationNumber != out.mFormationNumber, fCache | fLayer);
      flags |= when(
        !Same(cache.mFormationTopSpeed, out.mFormationTopSpeed) ||
          !Same(cache.mFormationDistanceMetric, out.mFormationDistanceMetric) ||
          cache.mFormationPriorityOrder != out.mFormationPriorityOrder ||
          !Same(cache.mFormationHeadingHint, out.mFormationHeadingHint) ||
          cache.mHasFormationSpeedData != out.mHasFormationSpeedData,
        fCache
      );
      flags |= when(
        !Same(motion.mVelocity, out.mMotion.mVelocity) || !Same(motion.mAcceleration, out.mMotion.mAcceleration) ||
          !Same(motion.mPos, out.mMotion.mPos) || motion.mInStateTransition != out.mMotion.mInStateTransition ||
          motion.mProcessSurfaceCollision != out.mMotion.mProcessSurfaceCollision ||
          motion.mIsBeingPushed != out.mMotion.mIsBeingPushed ||
          motion.mPreparationTick != out.mMotion.mPreparationTick ||
          motion.mTurningToSlavedTarget != out.mMotion.mTurningToSlavedTarget,
        fMotion
      );
      flags |=
        when(out.mRelinksPlatform && motion.mRaisedPlatformUnit.GetObjectPtr() != As<Unit>(out.mPlatform), fPlatform);
      flags |= when(
        !Same(unit.ResourceConsumed, out.mResourceConsumed) || !Same(data.mResourcesSpent.ENERGY, out.mSpent.energy) ||
          !Same(data.mResourcesSpent.MASS, out.mSpent.mass) || !Same(data.mProduced.ENERGY, out.mProduced.energy) ||
          !Same(data.mProduced.MASS, out.mProduced.mass),
        fEconomy
      );
      flags |= when(in.mHasRequest && !Same(in.mGranted, out.mGranted), fRequest);
      return flags;
    }

    /**
     * How the unit's tick leaves it for its animation.
     */
    [[nodiscard]] SPosePlanMotion PoseMotionOf(
      const Unit& unit,
      const SUnitTickInput& in,
      const SUnitTickRecord& out
    )
    {
      const CUnitMotion& motion = *unit.UnitMotion;
      return {
        out.mMoves ? out.mPending : unit.mPendingTransform,
        in.mFlies ? in.mFlight.mVelocity : out.mMotion.mVelocity,
        in.mFlies ? out.mFlight.mForce : motion.mForce,
        in.mFlies ? out.mFlight.mTorque.y : motion.mTorque.y,
        out.mStunTicks != 0,
        !(in.mHovers && out.mWobble.mDraws)
      };
    }

    /**
     * Computes one unit's tick, on a worker while nothing changes.
     */
    void PrepareOne(
      const std::size_t index,
      SChunk& chunk
    )
    {
      thread_local SUnitTickInput tInput;
      thread_local SUnitTickRecord tRecord;
      thread_local SUnitTickReads tReads;
      SAhead& a = sAhead;
      SSlot& slot = a.mSlots[index];
      slot = {};
      Entity* const entity = a.mFlat->Find(a.mOrderPrev[index]);
      if (entity == nullptr) {
        return;
      }
      slot.mEntity = entity;
      Unit& unit = static_cast<Unit&>(*entity);
      if (!UNIT_MayTickSplit(unit)) {
        return;
      }
      SUnitTickInput& in = a.mChecking ? a.mChecked[index].mInput : tInput;
      SUnitTickRecord& out = a.mChecking ? a.mChecked[index].mRecord : tRecord;
      SUnitTickReads& reads = a.mChecking ? a.mChecked[index].mReads : tReads;
      SMapBox asked;
      if (
        UNIT_CaptureTick(unit, true, in, reads) != EUnitTickSerial::None ||
        UNIT_ComputeTick(in, out, a.mChecking ? &asked : nullptr) != EUnitTickSerial::None
      ) {
        return;
      }
      CPlaceStamps::SCells cells{0, -1, 0, -1}; // none: an aircraft watches all heights
      if (!in.mFlies) {
        const SMapBox place = PlaceOf(in, out, reads);
        if (!place.mFinite) {
          return; // no change could be seen to touch it
        }
        cells = CPlaceStamps::CellsOf(place.mMinX, place.mMaxX, place.mMinZ, place.mMaxZ);
        if (a.mChecking) {
          a.mChecked[index].mPlaceHolds = asked.mFinite && place.Holds(asked);
        }
      } else if (a.mChecking) {
        a.mChecked[index].mPlaceHolds = true;
      }

      auto* const prepared = new (chunk.mBytes.get() + chunk.mUsed) SPrepared;
      SPrepared& p = *prepared;
      const CUnitMotion& motion = *unit.UnitMotion;
      ReadOwn(unit, p.mOwn);
      p.mTaskHints = out.mClearedTaskHints;
      p.mHasFormationSpeedData = out.mHasFormationSpeedData;
      p.mMotion = out.mMotion;
      p.mStunTicks = out.mStunTicks;
      p.mPending = out.mPending;
      p.mPlatform = As<Unit>(out.mPlatform);
      p.mLeader = As<Unit>(out.mFormationLeader);
      p.mLayer = As<CFormationInstance>(out.mFormationLayer);
      p.mFormationNumber = out.mFormationNumber;
      p.mTopSpeed = out.mFormationTopSpeed;
      p.mDistance = out.mFormationDistanceMetric;
      p.mPriority = out.mFormationPriorityOrder;
      p.mHeading = out.mFormationHeadingHint;
      p.mHealth = out.mHealth;
      p.mResourceConsumed = out.mResourceConsumed;
      p.mGranted = out.mGranted;
      p.mSpent = out.mSpent;
      p.mProduced = out.mProduced;
      p.mBanked = out.mBanked;
      p.mScroll = out.mScroll;

      p.mFlags = in.mFlies ? fFlight : in.mHovers ? fHover : in.mFloats ? fWater : 0u;
      if (in.mFlies) {
        auto* const flight = new (static_cast<void*>(prepared + 1)) SFlight;
        ReadFlight(unit, flight->mValues);
        flight->mRecord = out.mFlight;
      } else if (in.mHovers) {
        auto* const hover = new (static_cast<void*>(prepared + 1)) SHover;
        ReadHover(unit, hover->mValues);
        hover->mSway = out.mSway;
        hover->mWobble = out.mWobble;
      } else if (in.mFloats) {
        auto* const water = new (static_cast<void*>(prepared + 1)) SWater;
        ReadWater(unit, water->mValues);
        water->mState = out.mWater;
      }
      auto* const pushes = const_cast<SUnitTickPush*>(PushesOf(p));
      p.mPushes = static_cast<std::uint8_t>(out.mPushCount);
      std::copy_n(out.mPushes, out.mPushCount, pushes);
      auto* const contacts = reinterpret_cast<Entity**>(pushes + out.mPushCount);
      std::uint32_t contactCount = 0u;
      bool relinks = false;
      if (out.mRelinksContacts) {
        contactCount = out.mLinksContacts ? in.mContactCount : 0u;
        const auto& known = motion.mRaisedPlatformCandidates;
        relinks = static_cast<std::size_t>(known.end() - known.begin()) != contactCount;
        for (std::uint32_t i = 0u; i < contactCount; ++i) {
          contacts[i] = As<Entity>(in.mContacts[i].mEntity);
          relinks = relinks || known.begin()[i].GetObjectPtr() != contacts[i];
        }
      }
      p.mContacts = static_cast<std::uint8_t>(contactCount);
      p.mFlags |= FlagsOf(unit, in, out, relinks);

      p.mPose = chunk.mPoses.get() + chunk.mPoseCount * kPosePlanBytes;
      p.mPosePlan = POSE_PlanUpdate(unit, PoseMotionOf(unit, in, out), p.mPose);
      chunk.mPoseCount += p.mPosePlan == EPosePlan::Job ? 1u : 0u;

      auto* const keys = reinterpret_cast<std::uint32_t*>(contacts + contactCount);
      keys[0] = UNIT_InputKey(static_cast<const Entity*>(&unit), EUnitInputPart::Own);
      keys[1] = UNIT_InputKey(&unit.AniActor->mPoseEdited, EUnitInputPart::Whole);
      std::copy_n(reads.mKeys, reads.mCount, keys + 2);
      p.mKeys = static_cast<std::uint8_t>(reads.mCount + 2u);
      const auto* const end = reinterpret_cast<const std::byte*>(keys + p.mKeys);
      chunk.mUsed = (static_cast<std::size_t>(end - chunk.mBytes.get()) + 15u) & ~std::size_t{15u};
      slot.mPlace = cells;
      slot.mPrepared = prepared;
    }

    void Fetch(
      const void* const object,
      const std::size_t size
    ) noexcept
    {
      for (std::size_t offset = 0u; offset < size; offset += 64u) {
        __builtin_prefetch(static_cast<const char*>(object) + offset);
      }
    }

    /**
     * Asks for the lines of the unit itself that a tick reads.
     */
    void FetchUnit(
      const Unit& unit
    ) noexcept
    {
      __builtin_prefetch(&unit.UnitMotion);
      __builtin_prefetch(&unit.AniActor);
      __builtin_prefetch(&unit.CommandQueue);
      __builtin_prefetch(&unit.mConsumptionData);
      __builtin_prefetch(&unit.AiNavigator);
      __builtin_prefetch(&unit.mShootersHint);
      __builtin_prefetch(&unit.mInfoCache);
      __builtin_prefetch(&unit.mInfoCache.mFormationHeadingHint);
      __builtin_prefetch(&unit.ResourceConsumed);
      __builtin_prefetch(&unit.mUnitVarDat.mStunTicks);
      __builtin_prefetch(&unit.mUnitVarDat.mProduced);
      __builtin_prefetch(&unit.mUnitVarDat.mUnitStates);
      Fetch(&unit.mVarDat.mCurTransform, 2u * sizeof(VTransform) + 32u);
      Fetch(&unit.mUnitVarDat.mAttributes, sizeof(unit.mUnitVarDat.mAttributes));
    }

    /**
     * Asks for the lines `ReadOwn` reads of the unit itself, each once, and for no others.
     */
    void FetchOwn(
      const Unit& unit
    ) noexcept
    {
      __builtin_prefetch(&unit.mVarDat.mCurTransform);
      __builtin_prefetch(&unit.mVarDat.mHealth);
      __builtin_prefetch(&unit.mPendingTransform);
      __builtin_prefetch(&unit.UnitMotion);
      __builtin_prefetch(&unit.ResourceConsumed);
      __builtin_prefetch(&unit.mUnitVarDat.mStunTicks);
      __builtin_prefetch(&unit.mUnitVarDat.mProduced);
      __builtin_prefetch(&unit.mUnitVarDat.mAttributes.moveSpeedMult);
      __builtin_prefetch(&unit.mUnitVarDat.mAttributes.regenRate);
      __builtin_prefetch(&unit.GuardedUnitRef);
      __builtin_prefetch(&unit.mInfoCache.mFormationPriorityOrder);
      __builtin_prefetch(&unit.CurrentTerrainType);
    }

    /**
     * Asks for what the turns after `at` read, so that it is here by then: the workers had it last. Changes nothing.
     */
    void FetchTurns(
      const std::size_t at
    ) noexcept
    {
      constexpr std::size_t kUnits = 4u;
      constexpr std::size_t kParts = 2u;
      const SAhead& a = sAhead;
      if (at + kUnits < a.mCount) {
        if (const SSlot& slot = a.mSlots[at + kUnits]; slot.mPrepared != nullptr) {
          Fetch(slot.mPrepared, sizeof(SPrepared) + 64u);
          FetchOwn(static_cast<const Unit&>(*slot.mEntity));
        }
      }
      if (at + kParts < a.mCount) {
        if (const SPrepared* const p = a.mSlots[at + kParts].mPrepared; p != nullptr) {
          const CUnitMotion& motion = *p->mOwn.mMotion;
          __builtin_prefetch(&motion.mPos);
          __builtin_prefetch(&motion.mMotionState);
          __builtin_prefetch(&motion.mPreparationTick);
          __builtin_prefetch(&motion.mRaisedPlatformUnit);
          __builtin_prefetch(p->mOwn.mTail.mRequest);
          if ((p->mFlags & fFlight) != 0u) {
            Fetch(p + 1, sizeof(SFlight));
            Fetch(&motion.mCurElevation, 64u);
            Fetch(&motion.mCombatState, 64u);
            Fetch(&motion.mForce, 64u);
            Fetch(static_cast<const Unit&>(*a.mSlots[at + kParts].mEntity).mPhysBody, sizeof(SPhysBody));
          }
        }
      }
    }

    /**
     * Asks for the lines the next captures read: first the units' own, then what they point to.
     */
    void FetchGroup(
      const std::size_t begin,
      const std::size_t end
    ) noexcept
    {
      const Unit* units[8];
      std::size_t count = 0u;
      for (std::size_t i = begin; i < end; ++i) {
        const Unit* const unit = static_cast<const Unit*>(sAhead.mFlat->Find(sAhead.mOrderPrev[i]));
        if (unit == nullptr) {
          continue;
        }
        units[count++] = unit;
        FetchUnit(*unit);
      }
      for (std::size_t i = 0u; i < count; ++i) {
        const Unit& unit = *units[i];
        if (unit.UnitMotion != nullptr) {
          Fetch(unit.UnitMotion, sizeof(CUnitMotion));
        }
        if (unit.AniActor != nullptr) {
          Fetch(unit.AniActor, sizeof(CAniActor));
        }
        __builtin_prefetch(unit.CommandQueue);
        __builtin_prefetch(unit.mConsumptionData);
        __builtin_prefetch(unit.AiNavigator);
        if (unit.mIsAir) {
          Fetch(unit.mPhysBody, sizeof(SPhysBody));
        }
      }
    }

    void PrepareChunk(
      const std::size_t index
    )
    {
      SChunk& chunk = sAhead.mChunks[index];
      if (chunk.mBytes == nullptr) {
        chunk.mBytes = std::make_unique_for_overwrite<std::byte[]>(kLargest * kChunk);
        chunk.mPoses = std::make_unique_for_overwrite<std::byte[]>(kPosePlanBytes * kChunk);
      }
      chunk.mUsed = 0u;
      chunk.mPoseCount = 0u;
      const std::size_t end = std::min(sAhead.mCount, (index + 1u) * kChunk);
      for (std::size_t i = index * kChunk; i < end; ++i) {
        if (i % 8u == 0u) {
          FetchGroup(i, std::min(i + 8u, end));
        }
        PrepareOne(i, chunk);
      }
    }

    /**
     * Whether nothing the tick of `unit` read has changed since.
     */
    [[nodiscard]] bool StillHolds(
      const Unit& unit,
      const SPrepared& p,
      const std::size_t index
    )
    {
      if (sPlaceStamps.IsStamped(sAhead.mSlots[index].mPlace)) {
        return false;
      }
      const SUnitTickPush* const pushes = PushesOf(p);
      const auto* const contacts = reinterpret_cast<Entity* const*>(pushes + p.mPushes);
      const auto* const keys = reinterpret_cast<const std::uint32_t*>(contacts + p.mContacts);
      for (std::uint32_t i = 0u; i < p.mKeys; ++i) {
        if (IsStamped(keys[i])) {
          return false;
        }
      }
      if (unit.UnitMotion == nullptr) {
        return false;
      }
      SOwnValues own;
      ReadOwn(unit, own);
      if ((p.mFlags & fFlight) != 0u) {
        if (unit.mPhysBody == nullptr) {
          return false;
        }
        SFlightValues flight;
        ReadFlight(unit, flight);
        if (!Same(flight, FlightOf(p).mValues)) {
          return false;
        }
      }
      if ((p.mFlags & fHover) != 0u) {
        SHoverValues hover;
        ReadHover(unit, hover);
        if (!Same(hover, HoverOf(p).mValues)) {
          return false;
        }
      }
      if ((p.mFlags & fWater) != 0u) {
        SWaterValues water;
        ReadWater(unit, water);
        if (!Same(water, WaterOf(p).mValues)) {
          return false;
        }
      }
      SStageValues stage;
      ReadStage(*unit.SimulationRef, stage);
      return Same(own, p.mOwn) && Same(stage, sAhead.mStage);
    }

    /**
     * The rest of the ordinary tick after the animation, when a script that ran with it changed the unit.
     */
    void FinishAsOrdinary(
      Unit& unit
    )
    {
      unit.mUnitVarDat.mIsBusy = unit.mAttachInfo.HasAttachTarget();
      const float regenRate = unit.mUnitVarDat.mAttributes.regenRate;
      if (unit.mVarDat.mMaxHealth > unit.mVarDat.mHealth && regenRate > 0.0f) {
        unit.AdjustHealth(&unit, regenRate * 0.1f);
      }
      unit.HandleResourceManagement();
    }

    void CommitFlight(
      Unit& unit,
      const SUnitFlightRecord& flight
    )
    {
      CUnitMotion& motion = *unit.UnitMotion;
      *unit.mPhysBody = flight.mBody;
      motion.mPreviousVelocity = flight.mPreviousVelocity;
      motion.mForce = flight.mForce;
      motion.mTorque = flight.mTorque;
      motion.mFormationVec = flight.mFormationVec;
      motion.mCurElevation = flight.mCurElevation;
      motion.mTargetElevation = flight.mTargetElevation;
      motion.mNewElevation = flight.mNewElevation;
      motion.mCombatState = flight.mCombatState;
      motion.mCombatStateTimeoutTick = flight.mCombatStateTimeoutTick;
      motion.mSustainedTurnTicks = flight.mSustainedTurnTicks;
      if (unit.mUnitVarDat.mUnitStates != flight.mStates) {
        SIM_SharedWrite(unit.mUnitVarDat.mUnitStates, flight.mStates);
      }
      unit.mUnitVarDat.mFuelRatio = flight.mFuelRatio;
    }

    /**
     * The sway of a hovering unit, and how it stands in a step that draws where it sways to.
     */
    void CommitHover(
      Unit& unit,
      const SHover& hover,
      VTransform& pending
    )
    {
      CUnitMotion& motion = *unit.UnitMotion;
      surface_motion::SHoverSway sway = hover.mSway;
      if (hover.mWobble.mDraws) {
        const RUnitBlueprint& blueprint = *unit.GetBlueprint();
        CUnitMotion::DrawWobbleTarget(unit.SimulationRef->mRngState->twister, blueprint.Physics, motion.mWobbleTarget);
        if (!UNIT_FinishWobble(blueprint.Physics, motion.mWobbleTarget, hover.mWobble, sway, pending)) [[unlikely]] {
          scfa::Logf("Unit %s is trying to go to a nonexistent position", blueprint.mBlueprintId.c_str());
        }
      }
      motion.mBodyTiltOffset = sway.mTilt;
      motion.mWobbleOffset = sway.mWobbleOffset;
      motion.mWobbleVelocity = sway.mWobbleVelocity;
    }

    void CommitWater(
      CUnitMotion& motion,
      const SUnitWaterState& water
    ) noexcept
    {
      motion.mBodyTiltOffset = water.mRoll.mTilt;
      motion.mRecoilImpulse = water.mRoll.mRecoil;
      motion.mDiveRoll = water.mRoll.mDive;
      motion.mSubElevation = water.mDepth;
      motion.mDivingSpeed = water.mDivingSpeed;
    }

    void CommitBeforePose(
      Unit& unit,
      const SPrepared& p
    )
    {
      const std::uint32_t flags = p.mFlags;
      CUnitMotion& motion = *unit.UnitMotion;
      if ((flags & fTaskHints) != 0u) {
        unit.ClearTaskHint(p.mTaskHints);
      }
      if ((flags & fEconomyHint) != 0u) {
        std::atomic_ref<std::uint8_t>(unit.mQueueHint)
          .fetch_and(static_cast<std::uint8_t>(~kEconomyHint), std::memory_order_relaxed);
      }
      if ((flags & fGuardedHint) != 0u) {
        unit.mGuardedByHint = 0u;
      }
      unit.mLastTickProcessed = static_cast<std::uint32_t>(unit.SimulationRef->mCurTick);
      if ((flags & fScroll) != 0u) {
        CTextureScroller& scroller = *unit.mScroller;
        scroller.mDir[0] = p.mScroll.mDir[0];
        scroller.mDir[1] = p.mScroll.mDir[1];
        scroller.mSpeed[0] = p.mScroll.mSpeed[0];
        scroller.mSpeed[1] = p.mScroll.mSpeed[1];
        unit.mVarDat.mScrollBeatStart = p.mScroll.mBeatStart;
        unit.mVarDat.mScrollBeatEnd = p.mScroll.mBeatEnd;
      }
      SInfoCache& cache = unit.mInfoCache;
      if ((flags & fLeader) != 0u) {
        cache.mFormationLeadRef.Set(p.mLeader);
      }
      const SUnitTickPush* const pushes = PushesOf(p);
      for (std::uint32_t i = 0u; i < p.mPushes; ++i) {
        As<Unit>(pushes[i].mUnit)->UnitMotion->AddImpulse(pushes[i].mImpulse, false);
      }
      if ((flags & fRelink) != 0u) {
        auto* const contacts = reinterpret_cast<Entity* const*>(pushes + p.mPushes);
        motion.mRaisedPlatformCandidates.ResetStorageToInline();
        for (std::uint32_t i = 0u; i < p.mContacts; ++i) {
          motion.mRaisedPlatformCandidates.push_back(WeakPtr<Entity>(contacts[i]));
        }
      }
      if ((flags & fCache) != 0u) {
        cache.mFormationLayer = p.mLayer;
        cache.mFormationNumber = p.mFormationNumber;
        cache.mFormationPriorityOrder = p.mPriority;
        cache.mFormationHeadingHint = p.mHeading;
        cache.mFormationDistanceMetric = p.mDistance;
        cache.mHasFormationSpeedData = p.mHasFormationSpeedData;
        cache.mFormationTopSpeed = p.mTopSpeed;
        if ((flags & fLayer) != 0u) {
          UNIT_NoteSeenInput(unit); // units that touch it ask whether they share its formation
        }
      }
      if ((flags & fStun) != 0u) {
        unit.mUnitVarDat.mStunTicks = p.mStunTicks;
      }
      if ((flags & fMotion) != 0u) {
        motion.mPreparationTick = p.mMotion.mPreparationTick;
        motion.mTurningToSlavedTarget = p.mMotion.mTurningToSlavedTarget;
        motion.mAcceleration = p.mMotion.mAcceleration;
        motion.mPos = p.mMotion.mPos;
        motion.mVelocity = p.mMotion.mVelocity;
        motion.mInStateTransition = p.mMotion.mInStateTransition;
        motion.mProcessSurfaceCollision = p.mMotion.mProcessSurfaceCollision;
        motion.mIsBeingPushed = p.mMotion.mIsBeingPushed;
      }
      if ((flags & fFlight) != 0u) {
        CommitFlight(unit, FlightOf(p).mRecord);
      }
      VTransform pending = p.mPending;
      if ((flags & fHover) != 0u) {
        CommitHover(unit, HoverOf(p), pending);
      }
      if ((flags & fWater) != 0u) {
        CommitWater(motion, WaterOf(p).mState);
      }
      if ((flags & fDrops) != 0u) {
        motion.mFollowingWaypoint = nullptr;
        motion.mNextWaypoint = nullptr;
      }
      if ((flags & fWake) != 0u) {
        (void)unit.GetPhysBody(false); // a push makes sure there is one
        AI_WakeSteering(&unit);
      }
      if ((flags & fPlatform) != 0u) {
        motion.mRaisedPlatformUnit.ResetFromObject(p.mPlatform);
      }
      if ((flags & fMoves) != 0u) {
        unit.SetPendingTransform(pending, 1.0f);
      }
    }

    void CommitAfterPose(
      Unit& unit,
      const SPrepared& p
    )
    {
      const std::uint32_t flags = p.mFlags;
      if ((flags & fBusy) != 0u) {
        unit.mUnitVarDat.mIsBusy = false;
      }
      if ((flags & fEconomy) != 0u) {
        unit.ResourceConsumed = p.mResourceConsumed;
        unit.mUnitVarDat.mResourcesSpent.ENERGY = p.mSpent.energy;
        unit.mUnitVarDat.mResourcesSpent.MASS = p.mSpent.mass;
        unit.mUnitVarDat.mProduced.ENERGY = p.mProduced.energy;
        unit.mUnitVarDat.mProduced.MASS = p.mProduced.mass;
      }
      if ((flags & fRequest) != 0u) {
        unit.mConsumptionData->mGranted.energy = p.mGranted.energy;
        unit.mConsumptionData->mGranted.mass = p.mGranted.mass;
      }
      if ((flags & fHealth) != 0u) {
        unit.mVarDat.mHealth = p.mHealth;
        unit.LinkDirty(*unit.SimulationRef);
      }
      if ((flags & fBanks) != 0u) {
        CEconomy& economy = *unit.ArmyRef->GetEconomy();
        economy.mResources.energy += p.mBanked.energy;
        economy.mResources.mass += p.mBanked.mass;
        economy.mPendingResources.energy += p.mBanked.energy;
        economy.mPendingResources.mass += p.mBanked.mass;
      }
      if ((flags & fNotes) != 0u) {
        unit.NoteBeatAccumulated();
      }
    }

    void Commit(
      Unit& unit,
      const SPrepared& p
    )
    {
      CommitBeforePose(unit, p);
      if (p.mPosePlan == EPosePlan::Job) {
        if ((p.mFlags & fHover) != 0u && HoverOf(p).mWobble.mDraws) {
          POSE_RunPlanFrom(p.mPose, unit.mPendingTransform);
        } else {
          POSE_RunPlan(p.mPose);
        }
      } else if (p.mPosePlan == EPosePlan::None) {
        POSE_UpdateManipulators(unit);
        STailValues tail;
        ReadTail(unit, tail);
        if (!Same(tail, p.mOwn.mTail) || unit.mAttachInfo.HasAttachTarget()) [[unlikely]] {
          FinishAsOrdinary(unit);
          return;
        }
      }
      CommitAfterPose(unit, p);
    }

    /**
     * How a member of the input is known to be still true in the unit's turn.
     */
    enum class EGuard : std::uint8_t
    {
      Own,   // SOwnValues, compared
      Stage, // SStageValues, compared
      Keys,  // stamped by whoever changes it
      Place, // the unit's place on the map, stamped by whoever changes ground or shapes there; and the keys
      Fixed  // never changes while the unit lives, or only outside the units' turns
    };
    struct SMember
    {
      const char* mName;
      EGuard mGuard;
      const void* mAt;
      std::size_t mSize;
    };
    struct SMembers
    {
      std::array<SMember, 128u + 16u * SUnitTickInput::kMaxContacts> mList;
      std::size_t mCount = 0u;

      template <class T>
      void Add(
        const char* const name,
        const EGuard guard,
        const T& member
      )
      {
        mList[mCount++] = {name, guard, &member, sizeof(T)};
      }
    };

    /**
     * The lists below bind every member of their struct by position: a new member stops the build here until it
     * is listed, with the guard that protects it.
     */
    void ListFormation(
      const SUnitFormationFacts& facts,
      SMembers& list
    )
    {
      // clang-format off
      const auto& [
        formation, number, leader, target, forward, weight, fromLeader, toTarget, average, speed, guarding, allIn,
        leaderCounts, ignores, follows, isLeader
      ] = facts;
      // clang-format on
      list.Add("formation", EGuard::Keys, formation);
      if (!formation) {
        return; // the rest was not asked for
      }
      list.Add("formation number", EGuard::Keys, number);
      list.Add("formation leader", EGuard::Keys, leader);
      list.Add("formation target", EGuard::Keys, target);
      list.Add("formation direction", EGuard::Keys, forward);
      list.Add("formation weight", EGuard::Keys, weight);
      list.Add("distance from the leader", EGuard::Keys, fromLeader);
      list.Add("distance to the target", EGuard::Keys, toTarget);
      list.Add("average distance", EGuard::Keys, average);
      list.Add("formation speed", EGuard::Keys, speed);
      list.Add("guards", EGuard::Own, guarding);
      list.Add("formation reached", EGuard::Keys, allIn);
      list.Add("leader counts", EGuard::Keys, leaderCounts);
      list.Add("ignores formation", EGuard::Keys, ignores);
      list.Add("follows leader", EGuard::Keys, follows);
      list.Add("is leader", EGuard::Keys, isLeader);
    }

    void ListContact(
      const SUnitContact& contact,
      const bool gathered,
      SMembers& list
    )
    {
      // clang-format off
      const auto& [
        entity, unit, blueprint, layer, position, penetration, isProp, ignored, sameCommand, mobile, attacking,
        pushesOwner, pushedByOwner, dead
      ] = contact;
      // clang-format on
      list.Add("contact", EGuard::Place, entity);
      list.Add("contact unit", EGuard::Fixed, unit);
      list.Add("contact is a prop", EGuard::Fixed, isProp);
      list.Add("contact depth", EGuard::Place, penetration);
      if (!unit) {
        return;
      }
      list.Add("contact blueprint", EGuard::Fixed, blueprint);
      list.Add("contact position", EGuard::Keys, position);
      list.Add("contact mobile", EGuard::Fixed, mobile);
      list.Add("contact dead", EGuard::Keys, dead);
      list.Add("contact ignored", EGuard::Keys, ignored);
      if (!gathered || ignored) {
        return;
      }
      list.Add("contact formation", EGuard::Keys, layer);
      list.Add("contact command", EGuard::Keys, sameCommand);
      list.Add("contact attacks", EGuard::Keys, attacking);
      list.Add("contact pushes", EGuard::Keys, pushesOwner);
      list.Add("contact is pushed", EGuard::Keys, pushedByOwner);
    }

    void ListFlight(
      const SUnitFlightInput& flight,
      SMembers& list
    )
    {
      // clang-format off
      const auto& [
        body, previousVelocity, velocity, states, targetElevation, ownElevation, fuelRatio, fuelUseTime, lookAheadMult,
        combatState, combatStateTimeoutTick, sustainedTurnTicks, curElevation, newElevation, force, torque, vertEvent,
        alwaysUseTopSpeed, targetChaser, hasFocus, focusX, focusZ, circling
      ] = flight;
      // clang-format on
      list.Add("physics body", EGuard::Own, body);
      list.Add("previous velocity", EGuard::Own, previousVelocity);
      list.Add("velocity in flight", EGuard::Own, velocity);
      list.Add("unit states", EGuard::Own, states);
      list.Add("height of the ground kept", EGuard::Own, targetElevation);
      list.Add("height it flies at", EGuard::Own, ownElevation);
      list.Add("fuel", EGuard::Own, fuelRatio);
      list.Add("fuel use", EGuard::Own, fuelUseTime);
      list.Add("look-ahead", EGuard::Own, lookAheadMult);
      list.Add("combat state", EGuard::Own, combatState);
      list.Add("combat timeout", EGuard::Own, combatStateTimeoutTick);
      list.Add("turn ticks", EGuard::Own, sustainedTurnTicks);
      list.Add("elevation", EGuard::Own, curElevation);
      list.Add("new elevation", EGuard::Own, newElevation);
      list.Add("force", EGuard::Own, force);
      list.Add("torque", EGuard::Own, torque);
      list.Add("vertical event", EGuard::Own, vertEvent);
      list.Add("always at top speed", EGuard::Own, alwaysUseTopSpeed);
      list.Add("chases targets", EGuard::Fixed, targetChaser);
      list.Add("focus", EGuard::Own, hasFocus);
      list.Add("focus place", EGuard::Own, focusX);
      list.Add("focus place", EGuard::Own, focusZ);
      list.Add("circling height", EGuard::Own, circling.mElevationOffset);
      list.Add("circling radius", EGuard::Own, circling.mRadiusRatio);
      list.Add("circling side", EGuard::Own, circling.mFlipped);
    }

    void ListInput(
      const SUnitTickInput& in,
      SMembers& list
    )
    {
      // clang-format off
      const auto& [
        ground, blueprint, footprint, tick, curTransform, lastTransform, layer, health, maxHealth, stunTicks,
        terrainType, wholeMap, immobile, teleporting, attacking, naval, usesFormationVector, hasHeadCommand,
        collisionsOff, moveSpeedMult, accelerationMult, turnMult, regenRate, emptyTaskHints, guardedByEmpty,
        economyEventsEmpty, hasScroller, scroller, scroll, formation, motion, targetPosition, formationVec, hasWaypoint,
        waypoint, navigatorIdle, hasSlavedTarget, slavedWeaponKnown, slavedArcRange, slavedTargetPosition, gathers,
        clearsContacts, contactCount, contacts, consumes, hasRequest, produces, naturalProducer, requested, granted,
        productionPerSecond, hasStorage, bankedScale, spent, produced, flies, flight,
        hovers, hover, floats, water, dives
      ] = in;
      const auto& [
        heightField, terrainTypes, terrainTypeWidth, blockingTypes, terrainOccupation, waterOccupation, playableRect,
        seaLevel
      ] = ground;
      // clang-format on
      list.Add("height field", EGuard::Stage, heightField);
      list.Add("terrain types", EGuard::Stage, terrainTypes);
      list.Add("terrain type width", EGuard::Stage, terrainTypeWidth);
      list.Add("blocking types", EGuard::Stage, blockingTypes);
      list.Add("terrain occupation", EGuard::Stage, terrainOccupation);
      list.Add("water occupation", EGuard::Stage, waterOccupation);
      list.Add("playable area", EGuard::Stage, playableRect);
      list.Add("sea level", EGuard::Stage, seaLevel);
      list.Add("blueprint", EGuard::Fixed, blueprint);
      list.Add("footprint", EGuard::Own, footprint);
      list.Add("tick", EGuard::Stage, tick);
      list.Add("transform", EGuard::Own, curTransform);
      list.Add("last transform", EGuard::Own, lastTransform);
      list.Add("layer", EGuard::Own, layer);
      list.Add("health", EGuard::Own, health);
      list.Add("maximum health", EGuard::Own, maxHealth);
      list.Add("stun ticks", EGuard::Own, stunTicks);
      list.Add("terrain type", EGuard::Own, terrainType);
      list.Add("whole map", EGuard::Own, wholeMap);
      list.Add("immobile", EGuard::Own, immobile);
      list.Add("teleporting", EGuard::Own, teleporting);
      list.Add("attacking", EGuard::Own, attacking);
      list.Add("naval", EGuard::Fixed, naval);
      list.Add("turns with the formation", EGuard::Own, usesFormationVector);
      list.Add("head command", EGuard::Keys, hasHeadCommand);
      list.Add("collisions off", EGuard::Stage, collisionsOff);
      list.Add("speed", EGuard::Own, moveSpeedMult);
      list.Add("acceleration", EGuard::Own, accelerationMult);
      list.Add("turn rate", EGuard::Own, turnMult);
      list.Add("regeneration", EGuard::Own, regenRate);
      list.Add("task hints", EGuard::Keys, emptyTaskHints);
      list.Add("guarded-by hint", EGuard::Keys, guardedByEmpty);
      list.Add("economy event hint", EGuard::Keys, economyEventsEmpty);
      list.Add("has a scroller", EGuard::Keys, hasScroller);
      if (hasScroller) {
        list.Add("scroller", EGuard::Keys, scroller);
        list.Add("scroll state", EGuard::Keys, scroll);
      }
      ListFormation(formation, list);
      // clang-format off
      const auto& [
        velocity, acceleration, pos, horzEvent, preparationTick, pushed, transition, surface, turning
      ] = motion;
      // clang-format on
      list.Add("velocity", EGuard::Own, velocity);
      list.Add("acceleration of the motion", EGuard::Own, acceleration);
      list.Add("last position", EGuard::Own, pos);
      list.Add("motion event", EGuard::Own, horzEvent);
      list.Add("preparation tick", EGuard::Own, preparationTick);
      list.Add("being pushed", EGuard::Own, pushed);
      list.Add("state transition", EGuard::Own, transition);
      list.Add("surface collision", EGuard::Own, surface);
      list.Add("turning to the target", EGuard::Own, turning);
      list.Add("motion target", EGuard::Own, targetPosition);
      list.Add("facing", EGuard::Own, formationVec);
      list.Add("has a waypoint", EGuard::Own, hasWaypoint);
      if (hasWaypoint) {
        list.Add("waypoint", EGuard::Keys, waypoint);
      }
      list.Add("navigator idle", EGuard::Keys, navigatorIdle);
      // Only of a target on the ground: a unit whose body turns to another unit is not computed ahead.
      list.Add("has a body target", EGuard::Keys, hasSlavedTarget);
      list.Add("body weapon", EGuard::Keys, slavedWeaponKnown);
      list.Add("body weapon arc", EGuard::Keys, slavedArcRange);
      list.Add("body target", EGuard::Keys, slavedTargetPosition);
      list.Add("gathers", EGuard::Own, gathers);
      list.Add("clears contacts", EGuard::Own, clearsContacts);
      list.Add("number of contacts", EGuard::Place, contactCount);
      for (std::uint32_t i = 0u; i < contactCount; ++i) {
        ListContact(contacts[i], gathers, list);
      }
      list.Add("consumes", EGuard::Own, consumes);
      list.Add("has a request", EGuard::Own, hasRequest);
      list.Add("produces", EGuard::Own, produces);
      list.Add("natural producer", EGuard::Fixed, naturalProducer);
      list.Add("requested", EGuard::Own, requested);
      list.Add("granted", EGuard::Own, granted);
      list.Add("production", EGuard::Own, productionPerSecond);
      list.Add("storage", EGuard::Own, hasStorage);
      list.Add("income bonus", EGuard::Own, bankedScale);
      list.Add("spent", EGuard::Own, spent);
      list.Add("produced", EGuard::Own, produced);
      list.Add("flies", EGuard::Fixed, flies);
      if (flies) {
        ListFlight(flight, list);
      }
      list.Add("hovers", EGuard::Fixed, hovers);
      if (hovers) {
        const auto& [sway, wobbleTarget, elevation, drawsWobble] = hover;
        list.Add("sway", EGuard::Own, sway);
        list.Add("wobble target", EGuard::Own, wobbleTarget);
        list.Add("height it hovers at", EGuard::Own, elevation);
        list.Add("draws a wobble", EGuard::Stage, drawsWobble);
      }
      list.Add("floats", EGuard::Own, floats);
      if (floats) {
        const auto& [roll, depth, divingSpeed] = water;
        list.Add("roll on the water", EGuard::Own, roll);
        list.Add("depth", EGuard::Own, depth);
        list.Add("diving speed", EGuard::Own, divingSpeed);
        list.Add("can dive", EGuard::Own, dives);
      }
    }

    [[nodiscard]] const char* InputDifference(
      const SUnitTickInput& then,
      const SUnitTickInput& now
    )
    {
      static SMembers sThen;
      static SMembers sNow;
      sThen.mCount = sNow.mCount = 0u;
      ListInput(then, sThen);
      ListInput(now, sNow);
      for (std::size_t i = 0u; i < std::min(sThen.mCount, sNow.mCount); ++i) {
        if (std::memcmp(sThen.mList[i].mAt, sNow.mList[i].mAt, sThen.mList[i].mSize) != 0) {
          return sThen.mList[i].mName;
        }
      }
      return sThen.mCount != sNow.mCount ? "number of inputs" : nullptr;
    }

    [[nodiscard]] bool SameFlight(
      const SUnitFlightRecord& a,
      const SUnitFlightRecord& b
    ) noexcept
    {
      return Same(a.mBody, b.mBody) && Same(a.mPreviousVelocity, b.mPreviousVelocity) && Same(a.mForce, b.mForce) &&
        Same(a.mTorque, b.mTorque) && Same(a.mFormationVec, b.mFormationVec) && a.mStates == b.mStates &&
        Same(a.mCurElevation, b.mCurElevation) && Same(a.mTargetElevation, b.mTargetElevation) &&
        Same(a.mNewElevation, b.mNewElevation) && Same(a.mFuelRatio, b.mFuelRatio) &&
        a.mCombatState == b.mCombatState && a.mCombatStateTimeoutTick == b.mCombatStateTimeoutTick &&
        a.mSustainedTurnTicks == b.mSustainedTurnTicks;
    }

    [[nodiscard]] const char* RecordDifference(
      const SUnitTickRecord& a,
      const SUnitTickRecord& b,
      const bool flies,
      const bool hovers,
      const bool floats
    ) noexcept
    {
      if (floats && !Same(a.mWater, b.mWater)) {
        return "roll on the water";
      }
      if (
        hovers &&
        (!Same(a.mSway, b.mSway) || !Same(a.mWobble.mSurfaceNormal, b.mWobble.mSurfaceNormal) ||
         a.mWobble.mDraws != b.mWobble.mDraws || a.mWobble.mTilts != b.mWobble.mTilts)
      ) {
        return "sway";
      }
      if (flies && !SameFlight(a.mFlight, b.mFlight)) {
        return "flight result";
      }
      if (
        !Same(a.mFormationTopSpeed, b.mFormationTopSpeed) || !Same(a.mFormationHeadingHint, b.mFormationHeadingHint) ||
        !Same(a.mFormationDistanceMetric, b.mFormationDistanceMetric) || a.mFormationLayer != b.mFormationLayer ||
        a.mFormationNumber != b.mFormationNumber || a.mFormationLeader != b.mFormationLeader ||
        a.mFormationPriorityOrder != b.mFormationPriorityOrder || a.mHasFormationSpeedData != b.mHasFormationSpeedData
      ) {
        return "formation result";
      }
      if (
        !Same(a.mMotion.mVelocity, b.mMotion.mVelocity) || !Same(a.mMotion.mAcceleration, b.mMotion.mAcceleration) ||
        !Same(a.mMotion.mPos, b.mMotion.mPos) || a.mMotion.mHorzEvent != b.mMotion.mHorzEvent ||
        a.mMotion.mPreparationTick != b.mMotion.mPreparationTick ||
        a.mMotion.mIsBeingPushed != b.mMotion.mIsBeingPushed ||
        a.mMotion.mInStateTransition != b.mMotion.mInStateTransition ||
        a.mMotion.mProcessSurfaceCollision != b.mMotion.mProcessSurfaceCollision ||
        a.mMotion.mTurningToSlavedTarget != b.mMotion.mTurningToSlavedTarget ||
        a.mDropsWaypoints != b.mDropsWaypoints || a.mStunTicks != b.mStunTicks || a.mWakesSteering != b.mWakesSteering
      ) {
        return "motion result";
      }
      if (
        a.mMoves != b.mMoves || (a.mMoves && !Same(a.mPending, b.mPending)) || a.mPlatform != b.mPlatform ||
        a.mRelinksPlatform != b.mRelinksPlatform
      ) {
        return "next transform";
      }
      if (
        a.mRelinksContacts != b.mRelinksContacts || a.mLinksContacts != b.mLinksContacts ||
        !std::equal(
          a.mPushes,
          a.mPushes + a.mPushCount,
          b.mPushes,
          b.mPushes + b.mPushCount,
          [](const SUnitTickPush& x, const SUnitTickPush& y) {
        return x.mUnit == y.mUnit && Same(x.mImpulse, y.mImpulse);
      }
        )
      ) {
        return "pushes";
      }
      if (
        a.mHealthChanges != b.mHealthChanges || !Same(a.mHealth, b.mHealth) || a.mBanks != b.mBanks ||
        !Same(a.mBanked, b.mBanked) || !Same(a.mSpent, b.mSpent) || !Same(a.mProduced, b.mProduced) ||
        !Same(a.mGranted, b.mGranted) || !Same(a.mResourceConsumed, b.mResourceConsumed) ||
        a.mNotesBeatResources != b.mNotesBeatResources
      ) {
        return "health or economy result";
      }
      return a.mScrolls != b.mScrolls || a.mClearedTaskHints != b.mClearedTaskHints ||
          a.mClearsGuardedByHint != b.mClearsGuardedByHint || a.mClearsEconomyHint != b.mClearsEconomyHint
        ? "hints"
        : nullptr;
    }

    /**
     * Computes the tick again and names the first thing that is not as it was ahead, or gives null.
     */
    [[nodiscard]] const char* Recomputed(
      const Unit& unit,
      const SPrepared& p,
      const SCheckedTick& then
    )
    {
      static SCheckedTick sNow;
      const EUnitTickSerial captured = UNIT_CaptureTick(unit, true, sNow.mInput, sNow.mReads);
      if (captured != EUnitTickSerial::None) {
        return UNIT_TickSerialName(captured);
      }
      if (const char* const input = InputDifference(then.mInput, sNow.mInput); input != nullptr) {
        return input;
      }
      if (!std::equal(
            then.mReads.mKeys,
            then.mReads.mKeys + then.mReads.mCount,
            sNow.mReads.mKeys,
            sNow.mReads.mKeys + sNow.mReads.mCount
          )) {
        return "objects read";
      }
      const EUnitTickSerial computed = UNIT_ComputeTick(sNow.mInput, sNow.mRecord);
      if (computed != EUnitTickSerial::None) {
        return UNIT_TickSerialName(computed);
      }
      if (
        const char* const record =
          RecordDifference(then.mRecord, sNow.mRecord, then.mInput.mFlies, then.mInput.mHovers, then.mInput.mFloats);
        record != nullptr
      ) {
        return record;
      }
      return POSE_PlanDiffers(unit, p.mPosePlan, PoseMotionOf(unit, then.mInput, then.mRecord), p.mPose);
    }

    /**
     * Checks one waiting tick against a new one made now. False: it is not what the unit's turn would do.
     */
    [[nodiscard]] bool CheckPrepared(
      const Unit& unit,
      const SPrepared& p,
      const std::size_t index,
      const bool holds
    )
    {
      SUnitTicksAheadCounts& counts = sAhead.mCounts;
      ++counts.mChecked;
      const SCheckedTick& then = sAhead.mChecked[index];
      if (!then.mPlaceHolds) {
        ++counts.mStale;
        scfa::Warnf(
          "UNITAHEAD stale: unit 0x%08x %s beat %u: looked at ground outside its place",
          static_cast<unsigned>(unit.GetEntityId()),
          unit.GetBlueprintId(),
          static_cast<unsigned>(unit.SimulationRef->mCurTick)
        );
      }
      const char* const difference = Recomputed(unit, p, then);
      if (!holds) {
        counts.mNeedless += difference == nullptr ? 1u : 0u;
        return true;
      }
      if (difference == nullptr) {
        return true;
      }
      if (++counts.mStale <= 60u) {
        scfa::Warnf(
          "UNITAHEAD stale: unit 0x%08x %s beat %u: %s changed and nothing said so",
          static_cast<unsigned>(unit.GetEntityId()),
          unit.GetBlueprintId(),
          static_cast<unsigned>(unit.SimulationRef->mCurTick),
          difference
        );
      }
      return false;
    }

    /**
     * After the tick of `unit`: whether its pose was planned for, and if the tick was written back also run from, the
     * place the unit has now, where the ordinary tick poses it. Names what is not, or gives null.
     */
    [[nodiscard]] const char* PosePlaceDiffers(
      const Unit& unit,
      const SPrepared& p,
      const SPosePlanMotion& planned,
      const bool writtenBack
    ) noexcept
    {
      if (p.mPosePlan == EPosePlan::None) {
        return nullptr; // the ordinary update ran
      }
      if (planned.mWorldKnown && !Same(planned.mWorld, unit.mPendingTransform)) {
        return "place its pose was planned for";
      }
      return writtenBack && p.mPosePlan == EPosePlan::Job && !POSE_RanFrom(p.mPose, unit.mPendingTransform)
        ? "place its pose was updated at"
        : nullptr;
    }

    /**
     * Has the unit tick, one step from what was computed and the next step as before, and compares every byte the tick
     * left with the record. So a result that is not written back, or that the record lacks, shows.
     */
    void CheckLeft(
      Unit& unit,
      const SPrepared& p,
      const std::size_t index,
      int& result
    )
    {
      const SCheckedTick& then = sAhead.mChecked[index];
      const SCheckedTickRun commit{[](Unit& ticked, const void* const prepared) {
        Commit(ticked, *static_cast<const SPrepared*>(prepared));
        return static_cast<int>(TASKSTATUS_Wait);
      }, &p};
      const bool asBefore = ((unit.SimulationRef->mCurTick ^ static_cast<std::uint32_t>(unit.id_)) & 1u) != 0u;
      const SPosePlanMotion planned = PoseMotionOf(unit, then.mInput, then.mRecord);
      sAhead.mInChecked = true;
      const char* difference = UNIT_CheckTick(unit, then.mInput, then.mRecord, result, asBefore ? nullptr : &commit);
      sAhead.mInChecked = false;
      if (difference == nullptr) {
        difference = PosePlaceDiffers(unit, p, planned, !asBefore);
      }
      if (difference != nullptr && ++sAhead.mCounts.mStale <= 60u) {
        scfa::Warnf(
          "UNITAHEAD left: unit 0x%08x %s beat %u: %s is not as the record says after %s",
          static_cast<unsigned>(unit.GetEntityId()),
          unit.GetBlueprintId(),
          static_cast<unsigned>(unit.SimulationRef->mCurTick),
          difference,
          asBefore ? "the tick as before" : "the write-back"
        );
      }
    }

    void PrepareTicks(
      Sim& sim
    )
    {
      SAhead& a = sAhead;
      const std::size_t count = a.mOrderPrev.size();
      a.mFlat = sim.mEntityDB != nullptr ? sim.mEntityDB->FlatUnits() : nullptr;
      if (count == 0u || a.mFlat == nullptr || sim.mMapData == nullptr || sim.mOGrid == nullptr) {
        return;
      }
      // Both build a table on their first use, which only one thread may do.
      if (sim.mFormationDB != nullptr) {
        for (CAiFormationInstance* const formation :
             static_cast<CAiFormationDBImpl*>(sim.mFormationDB)->mFormInstances) {
          if (formation != nullptr) {
            formation->BuildIndexes();
          }
        }
      }
      ReadStage(sim, a.mStage);
      (void)ReadSimConVar(&sim, gSimConVar_AirLookAheadMult); // makes the sim's value on its first use
      a.mChecking = sim_UnitTicksAheadCheck;
      if (a.mSlots.size() < count) {
        a.mSlots.resize(count + 1024u);
      }
      if (a.mChecking && a.mChecked.size() < count) {
        a.mChecked.resize(count + 1024u);
      }
      const std::size_t chunks = (count + kChunk - 1u) / kChunk;
      if (a.mChunks.size() < chunks) {
        a.mChunks.resize(chunks);
      }
      // Before the workers read anything: a turn that ended early leaves no stamp behind that could be taken for a new
      // one, and none is missing.
      std::memset(sStamps, 0, sizeof(sStamps));
      sPlaceStamps.Clear();
      ++a.mCounts.mSteps;
      a.mCount = count;
      CSimWorkerPool::Get().ParallelFor(chunks, 1u, [](const std::size_t begin, const std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
          PrepareChunk(i);
        }
      });
      tUnitTicksAhead = EUnitTicksAhead::Prepared;
    }

    /**
     * A unit that stands has a short tick, which hardly pays for the hand-over. One that hovers or flies never has.
     */
    [[nodiscard]] bool Moves(
      const Unit& unit
    ) noexcept
    {
      return unit.UnitMotion != nullptr &&
        (moho::math::Vector3f::LengthSq(unit.UnitMotion->mVelocity) > 0.0f || unit.mVarDat.mLayerMask == LAYER_Air ||
         unit.GetBlueprint()->Physics.MotionType == RULEUMT_Hover);
    }

    /**
     * The place in the order of the unit whose turn it is, or `mCount`. It is the next one, unless units in front of
     * it died or it woke since.
     */
    [[nodiscard]] std::size_t FindSlot(
      const Entity& entity
    ) noexcept
    {
      const SAhead& a = sAhead;
      const auto id = static_cast<std::uint32_t>(entity.id_);
      const std::size_t end = std::min(a.mCount, a.mCursor + kLookAhead);
      const auto first = a.mOrderPrev.begin();
      const auto found =
        std::find(first + static_cast<std::ptrdiff_t>(a.mCursor), first + static_cast<std::ptrdiff_t>(end), id);
      const auto at = static_cast<std::size_t>(found - first);
      return at < end ? at : a.mCount;
    }
  } // namespace

  CUnitTicksAhead::CUnitTicksAhead(
    Sim& sim
  )
  {
    SAhead& a = sAhead;
    a.mCount = 0u;
    a.mCursor = 0u;
    tUnitTicksAhead = EUnitTicksAhead::Off;
    // The order of another game, or of one before a load, says nothing here.
    const bool goesOn = a.mSim == &sim && sim.mCurTick == a.mTick + 1u;
    a.mSim = &sim;
    a.mTick = sim.mCurTick;
    a.mOrderPrev.swap(a.mOrder);
    a.mOrder.clear();
    const std::size_t moving = std::exchange(a.mMoving, 0u);
    const std::size_t counted = std::exchange(gUnitsMoved, 0u);
    const std::size_t moved = !goesOn ? 0u : a.mNotes ? moving : counted;
    a.mNotes = false;
    a.mCounts.mMostMovers = std::max<std::uint64_t>(a.mCounts.mMostMovers, moved);
    if (!goesOn) {
      a.mOrderPrev.clear();
    }
    // With one worker the copying costs what the worker saves.
    const bool wanted =
      sim_UnitTicksAhead && CSimWorkerPool::ParallelEnabled() && CSimWorkerPool::Get().WantedWorkerCount() > 1u;
    if (sim_UnitComputeCheck) [[unlikely]] {
      tUnitTicksAhead = EUnitTicksAhead::Compared;
      static bool sSaid = false;
      if (wanted && !std::exchange(sSaid, true)) {
        scfa::Warnf(
          "sim_UnitTicksAhead: off while sim_UnitComputeCheck is on, which needs every tick as before; "
          "sim_UnitTicksAheadCheck has nothing to check"
        );
      }
      return;
    }
    if (!wanted) {
      return; // the order would be noted for nothing
    }
    if (moved < static_cast<std::size_t>(std::max(sim_UnitTicksAheadMin, 0))) {
      return; // after a step that reaches it, the next one is noted, and the one after that is computed ahead
    }
    a.mNotes = true;
    tUnitTicksAhead = EUnitTicksAhead::Noting;
    PrepareTicks(sim);
    if (sim_UnitTicksAheadCheck && sim.mCurTick % 500u == 0u) {
      UNIT_ReportTicksAhead();
    }
  }

  CUnitTicksAhead::~CUnitTicksAhead()
  {
    tUnitTicksAhead = EUnitTicksAhead::Off;
    sAhead.mCount = 0u;
  }

  bool UNIT_TickAhead(
    Entity& entity,
    int& result
  )
  {
    if (tUnitTicksAhead == EUnitTicksAhead::Compared) [[unlikely]] {
      return UNIT_TickSplit(entity, result);
    }
    SAhead& a = sAhead;
    if (a.mInChecked) [[unlikely]] {
      return false; // CheckLeft has it tick as before
    }
    std::size_t at = a.mCursor;
    if (at >= a.mCount || a.mSlots[at].mEntity != &entity) {
      const Unit* const unit = entity.IsUnit();
      if (unit == nullptr || !UNIT_MayTickSplit(*unit)) {
        return false;
      }
      at = FindSlot(entity);
    }
    a.mOrder.push_back(static_cast<std::uint32_t>(entity.id_));
    a.mMoving += Moves(static_cast<const Unit&>(entity)) ? 1u : 0u;
    if (at >= a.mCount) {
      a.mCounts.mUnknown += UNIT_TicksPrepared() ? 1u : 0u;
      return false;
    }
    a.mCursor = at + 1u;
    FetchTurns(at);
    const SPrepared* const prepared = a.mSlots[at].mPrepared;
    if (prepared == nullptr) {
      ++a.mCounts.mOrdinary;
      return false;
    }
    Unit& unit = static_cast<Unit&>(entity);
    bool holds = StillHolds(unit, *prepared, at);
    if (a.mChecking) [[unlikely]] {
      holds = CheckPrepared(unit, *prepared, at, holds) && holds;
    }
    if (!holds) {
      ++a.mCounts.mOutOfDate;
      return false;
    }
    ++a.mCounts.mCommitted;
    a.mCounts.mFlights += (prepared->mFlags & fFlight) != 0u ? 1u : 0u;
    a.mCounts.mHovers += (prepared->mFlags & fHover) != 0u ? 1u : 0u;
    a.mCounts.mFloats += (prepared->mFlags & fWater) != 0u ? 1u : 0u;
    if (a.mChecking) [[unlikely]] {
      CheckLeft(unit, *prepared, at, result);
      return true;
    }
    Commit(unit, *prepared);
    result = static_cast<int>(TASKSTATUS_Wait);
    return true;
  }

  void UNIT_ReportTicksAhead()
  {
    const SUnitTicksAheadCounts& counts = sAhead.mCounts;
    if (counts.mMostMovers == 0u) {
      return;
    }
    scfa::Logf(
      "sim_UnitTicksAhead: %llu steps computed ahead; at most %llu units moved in one step",
      static_cast<unsigned long long>(counts.mSteps),
      static_cast<unsigned long long>(counts.mMostMovers)
    );
    scfa::Logf(
      "sim_UnitTicksAhead: %llu ticks computed ahead, %llu of them aircraft, %llu hovering and %llu in the water, "
      "%llu out of date in their turn, %llu not for this path, %llu of units no worker saw",
      static_cast<unsigned long long>(counts.mCommitted),
      static_cast<unsigned long long>(counts.mFlights),
      static_cast<unsigned long long>(counts.mHovers),
      static_cast<unsigned long long>(counts.mFloats),
      static_cast<unsigned long long>(counts.mOutOfDate),
      static_cast<unsigned long long>(counts.mOrdinary),
      static_cast<unsigned long long>(counts.mUnknown)
    );
    if (counts.mChecked != 0u) {
      scfa::Logf(
        "UNITAHEAD %llu checked, %llu stale, %llu dropped needlessly",
        static_cast<unsigned long long>(counts.mChecked),
        static_cast<unsigned long long>(counts.mStale),
        static_cast<unsigned long long>(counts.mNeedless)
      );
    }
  }

  const SUnitTicksAheadCounts& UNIT_TicksAheadCounts() noexcept
  {
    return sAhead.mCounts;
  }

  namespace unit_ticks_detail
  {
    namespace
    {
      /**
       * What a script object is to a unit's tick.
       */
      enum class EScriptKind : std::uint8_t
      {
        Other,
        Unit,
        Prop,
        Weapon,
        Navigator,
        Attacker
      };

      [[nodiscard]] EScriptKind KindOf(
        const CScriptObject& object
      )
      {
        if (dynamic_cast<const Unit*>(&object) != nullptr) {
          return EScriptKind::Unit;
        }
        if (dynamic_cast<const Prop*>(&object) != nullptr) {
          return EScriptKind::Prop;
        }
        if (dynamic_cast<const UnitWeapon*>(&object) != nullptr) {
          return EScriptKind::Weapon;
        }
        if (dynamic_cast<const CAiNavigatorImpl*>(&object) != nullptr) {
          return EScriptKind::Navigator;
        }
        return dynamic_cast<const CAiAttackerImpl*>(&object) != nullptr ? EScriptKind::Attacker : EScriptKind::Other;
      }

      /**
       * `KindOf`, remembered for each class.
       */
      [[nodiscard]] EScriptKind RememberedKindOf(
        const CScriptObject& object
      )
      {
        struct SEntry
        {
          const std::type_info* mType;
          EScriptKind mKind;
        };
        static SEntry sEntries[64]{};
        const std::type_info* const type = &typeid(object);
        SEntry& entry = sEntries[(reinterpret_cast<std::uintptr_t>(type) >> 4u) % std::size(sEntries)];
        if (entry.mType != type) {
          entry = {type, KindOf(object)};
        }
        return entry.mKind;
      }
    } // namespace

    void StampOwn(
      const Entity& entity
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        return; // no answer is read from it
      }
      Stamp(UNIT_InputKey(&entity, EUnitInputPart::Own));
    }

    void StampSeen(
      const Entity& entity
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        if ((entity.mBucketFlags & ENTITYTYPE_Unit) != 0u) {
          NAV_AheadEnd();
        }
        return;
      }
      StampOwn(entity);
      const Unit* const unit = const_cast<Entity&>(entity).IsUnit();
      Stamp(UNIT_InputKey(
        unit != nullptr ? static_cast<const void*>(&unit->mUnitVarDat.mUnitStates) : &entity, EUnitInputPart::Seen
      ));
    }

    void StampGone(
      const Entity& entity
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        if ((entity.mBucketFlags & ENTITYTYPE_Unit) != 0u) {
          NAV_AheadEnd();
        }
        return;
      }
      StampSeen(entity);
      Stamp(UNIT_InputKey(&entity, EUnitInputPart::Alive));
    }

    void StampObject(
      const void* const object
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        return; // no answer is read from it
      }
      Stamp(UNIT_InputKey(object, EUnitInputPart::Whole));
    }

    void StampStates(
      const void* const states,
      const std::uint64_t changed
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        if ((changed & ~kPathUnitStates) != 0u) { // no answer is read from the others
          NAV_AheadEnd();
        }
        return;
      }
      constexpr std::uint64_t kSeenByOthers = (std::uint64_t{1} << UNITSTATE_Immobile) |
        (std::uint64_t{1} << UNITSTATE_Attacking) | (std::uint64_t{1} << UNITSTATE_Upgrading) |
        (std::uint64_t{1} << UNITSTATE_WaitingForTransport) | (std::uint64_t{1} << UNITSTATE_Attached);
      if ((changed & kSeenByOthers) != 0u) {
        Stamp(UNIT_InputKey(states, EUnitInputPart::Seen));
      }
    }

    void StampShape(
      const Entity& entity
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        if ((entity.mBucketFlags & ENTITYTYPE_Unit) != 0u) {
          NAV_AheadEnd();
        }
        return;
      }
      if ((entity.mBucketFlags & (ENTITYTYPE_Unit | ENTITYTYPE_Prop)) == 0u) {
        return;
      }
      StampSeen(entity);
      const moho::math::AxisAlignedBox3f& bounds = entity.mAABox;
      StampPlace(bounds.Min.x, bounds.Max.x, bounds.Min.z, bounds.Max.z);
    }

    void StampGround(
      const scfa::Rect2i& cells
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        NAV_AheadEnd();
        return;
      }
      StampPlace(
        static_cast<float>(cells.x0),
        static_cast<float>(cells.x1),
        static_cast<float>(cells.z0),
        static_cast<float>(cells.z1)
      );
    }

    void StampScriptObject(
      const CScriptObject* const* const slot
    ) noexcept
    {
      if (tUnitTicksAhead == EUnitTicksAhead::Navigators) {
        return; // no answer is read from it
      }
      if (slot == nullptr || *slot == nullptr) {
        return;
      }
      const CScriptObject& object = **slot;
      const auto stamp = [](const Unit* const unit) {
        if (unit != nullptr) {
          StampSeen(*unit);
        }
      };
      switch (RememberedKindOf(object)) {
      case EScriptKind::Unit:
      case EScriptKind::Prop:
        StampSeen(static_cast<const Entity&>(object));
        break;
      case EScriptKind::Weapon:
        stamp(static_cast<const UnitWeapon&>(object).mUnit);
        break;
      case EScriptKind::Navigator:
        stamp(static_cast<const CAiNavigatorImpl&>(object).mUnit);
        break;
      case EScriptKind::Attacker:
        stamp(static_cast<const CAiAttackerImpl&>(object).mUnit);
        break;
      case EScriptKind::Other:
        break;
      }
    }
  } // namespace unit_ticks_detail
} // namespace moho

#endif
