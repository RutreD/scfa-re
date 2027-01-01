// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/ai/CAiPathSpline.h"
#include "moho/ai/EAirCombatState.h"
#include "moho/entity/CTextureScroller.h"
#include "moho/entity/EntityAttributes.h"
#include "moho/math/Vector3.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/GroundView.h"
#include "moho/sim/SPhysBody.h"
#include "moho/unit/AirMotionMath.h"
#include "moho/unit/EUnitMotionEnums.h"
#include "moho/unit/SurfaceMotionMath.h"

/**
 * Added in our engine implementation (sim_UnitTicksAhead, 64-bit): the tick of a ground unit, a hovering one
 * (sim_UnitTicksAheadHover) or an aircraft in the air (sim_UnitTicksAheadAir), split in three.
 *
 * Capture (`UnitTickCapture.cpp`) copies what the tick reads into `SUnitTickInput`: values, and const pointers to
 * plain data that doesn't change while the units tick. Compute (`UnitTickCompute.cpp`) works the whole tick out from
 * that and nothing else, into `SUnitTickRecord`: the unit's new state and, in order, what it does to others. In the
 * unit's turn `UnitTickAhead.cpp` writes the record, if nothing the capture read has changed since. What the split
 * doesn't cover ends as an `EUnitTickSerial` reason with nothing changed, and the unit's ordinary tick runs.
 */
namespace moho
{
  /**
   * Why a tick has to run as one piece on the sim thread.
   */
  enum class EUnitTickSerial : std::uint8_t
  {
    None,
    Switches,
    SyncLog,
    WaterBodies,
    NotMobile,
    Dead,
    BeingBuilt,
    MotionType,
    Layer,
    MotionState,
    LayerTransition,
    Fuel,
    Attached,
    Silo,
    GuardFormation,
    EconomyEvent,
    Storage,
    Assist,
    Factory,
    Shooters,
    FormationIndex,
    FormationLeader,
    Crowded,
    PropCollision,
    RandomPush,
    ManyPushes,
    LayerChange,
    TerrainType,
    WrongLayer,
    HorzEvent,
    HealthStep,
    BadPosition,
    MovingTarget,
    AirTarget,
    Landing,
    Carrier,
    Circling,
    VertEvent,
    FuelEmpty,
    Wobble,
    Diving,
    Count
  };

  [[nodiscard]] const char* UNIT_TickSerialName(EUnitTickSerial reason) noexcept;

  /**
   * An object the compute part may pass on but never look into.
   */
  struct SOpaqueHandle
  {
    const void* mObject = nullptr;

    [[nodiscard]] explicit operator bool() const noexcept
    {
      return mObject != nullptr;
    }
    [[nodiscard]] friend bool operator==(const SOpaqueHandle& a, const SOpaqueHandle& b) noexcept = default;
  };

  struct SResourcePair
  {
    float energy;
    float mass;
  };

  /**
   * One entity the unit's collision box touches, or one it touched when it last looked.
   */
  struct SUnitContact
  {
    SOpaqueHandle mEntity;
    SOpaqueHandle mUnit; // null for a prop
    const RUnitBlueprint* mBlueprint;
    std::uint64_t mFormationNumber; // SInfoCache::FormationKey, 0 for none
    moho::math::Vector3f mPosition;
    float mPenetration;
    bool mIsProp;
    bool mIgnored;     // never pushed: itself, airborne, attached, on another layer ...
    bool mSameCommand; // runs the very command the owner runs
    bool mMobile;
    bool mAttacking;
    bool mPushesOwner;   // the footprints let it push the owner, and the owner may move
    bool mPushedByOwner; // the footprints let the owner push it, and it may move
    bool mDead;
  };

  /**
   * The formation's answers for one unit.
   */
  struct SUnitFormationFacts
  {
    SOpaqueHandle mFormation; // null: the unit is in no formation that keeps its shape
    std::uint64_t mNumber;    // its number, by which units compare theirs (SimBlockLane)
    SOpaqueHandle mLeader;
    moho::math::Vector3f mTargetPosition;
    moho::math::Vector3f mForwardVector;
    float mWeight;
    float mDistFromLeader;
    float mDistToTarget;
    float mAvgDistToTarget;
    float mSpeed;
    bool mGuarding; // the unit guards something
    bool mAllInFormation;
    bool mLeaderCounts; // no leader, or one that is placed or can move
    bool mIgnoresFormation;
    bool mFollowsLeader;
    bool mIsLeader;
  };

  /**
   * The part of a unit's motion state the split tick reads or writes.
   */
  struct SUnitMotionValues
  {
    moho::math::Vector3f mVelocity;
    moho::math::Vector3f mAcceleration;
    moho::math::Vector3f mPos;
    EUnitMotionHorzEvent mHorzEvent;
    std::int32_t mPreparationTick;
    bool mIsBeingPushed;
    bool mInStateTransition;
    bool mProcessSurfaceCollision;
    bool mTurningToSlavedTarget;
  };

  /**
   * What an aircraft's step reads besides what every unit's tick does.
   */
  struct SUnitFlightInput
  {
    SPhysBody mBody;
    moho::math::Vector3f mPreviousVelocity;
    moho::math::Vector3f mVelocity; // from its last two places, `Unit::GetVelocity`
    std::uint64_t mStates;
    float mTargetElevation; // of the ground it keeps its height above
    float mOwnElevation;    // the height it keeps
    float mFuelRatio;
    float mFuelUseTime;
    float mLookAheadMult;
    EAirCombatState mCombatState;
    std::uint32_t mCombatStateTimeoutTick;
    std::int32_t mSustainedTurnTicks;
    float mCurElevation;
    float mNewElevation;
    moho::math::Vector3f mForce;
    moho::math::Vector3f mTorque;
    EUnitMotionVertEvent mVertEvent;
    bool mAlwaysUseTopSpeed;
    bool mTargetChaser;
    bool mHasFocus;
    float mFocusX; // where the thing it works on is
    float mFocusZ;
    air_motion::SCircling mCircling;
  };

  /**
   * What a hovering unit's step reads besides what every unit's tick does.
   */
  struct SUnitHoverInput
  {
    surface_motion::SHoverSway mSway;
    moho::math::Vector3f mWobbleTarget;
    float mElevation;  // above the surface
    bool mDrawsWobble; // this step draws a new target at random
  };

  /**
   * The state of a hull on or under the water.
   */
  struct SUnitWaterState
  {
    surface_motion::SWaterRoll mRoll;
    float mDepth; // under the surface, negative
    float mDivingSpeed;
  };

  struct SUnitTickInput
  {
    static constexpr std::size_t kMaxContacts = 24u;

    SGroundView mGround;
    const RUnitBlueprint* mBlueprint;
    const SFootprint* mFootprint;
    std::uint32_t mCurTick;

    VTransform mCurTransform;
    VTransform mLastTransform;
    ELayer mLayer;
    float mHealth;
    float mMaxHealth;
    std::int32_t mStunTicks;
    std::uint8_t mTerrainType;
    bool mWholeMap; // the army's units may leave the playable area
    bool mImmobile;
    bool mTeleporting;
    bool mAttacking;
    bool mNaval;
    bool mUsesFormationVector; // not loading and not refueling
    bool mHasHeadCommand;
    bool mCollisionsOff;

    /**
     * The unit's attributes.
     */
    float mMoveSpeedMult;
    float mAccelerationMult;
    float mTurnMult;
    float mRegenRate;

    /**
     * Hints that say "may have", where the unit was just seen to have none.
     */
    std::uint8_t mEmptyTaskHints;
    bool mGuardedByEmpty;
    bool mEconomyEventsEmpty;

    bool mHasScroller;
    SScroller mScroller;
    SScrollState mScroll;

    SUnitFormationFacts mFormation;

    SUnitMotionValues mMotion;
    moho::math::Vector3f mTargetPosition;
    moho::math::Vector3f mFormationVec;
    bool mHasWaypoint;
    CPathPoint mWaypoint;
    bool mNavigatorIdle;

    /**
     * A weapon whose target the body turns to.
     */
    bool mHasSlavedTarget;
    bool mSlavedWeaponKnown; // the weapon has a blueprint
    float mSlavedArcRange;
    moho::math::Vector3f mSlavedTargetPosition;

    /**
     * What the collision box touches now (`mGathers`), else what it touched when the unit last looked.
     */
    bool mGathers;
    bool mClearsContacts; // the unit looks, but may not gather this tick
    std::uint32_t mContactCount;
    SUnitContact mContacts[kMaxContacts];

    /**
     * The economy.
     */
    bool mConsumes; // the unit has a request and its consumption is on
    bool mHasRequest;
    bool mProduces;
    bool mNaturalProducer;
    SResourcePair mRequested;
    SResourcePair mGranted;
    SResourcePair mProductionPerSecond;
    bool mHasStorage;   // the unit adds to what its army can store, and goes on doing so
    float mBankedScale; // the player's income bonus, 1 for units without it
    SResourcePair mSpent;
    SResourcePair mProduced;

    bool mFlies;
    SUnitFlightInput mFlight; // set for an aircraft
    bool mHovers;
    SUnitHoverInput mHover; // set for a hovering unit
    bool mFloats;           // on the water or under it, and not hovering
    SUnitWaterState mWater; // set for a unit that floats
    bool mDives;            // it can, and doesn't now
  };

  /**
   * A push the unit gives another one.
   */
  struct SUnitTickPush
  {
    SOpaqueHandle mUnit;
    moho::math::Vector3f mImpulse;
  };

  /**
   * The state an aircraft's step leaves.
   */
  struct SUnitFlightRecord
  {
    SPhysBody mBody;
    moho::math::Vector3f mPreviousVelocity;
    moho::math::Vector3f mForce;
    moho::math::Vector3f mTorque;
    moho::math::Vector3f mFormationVec;
    std::uint64_t mStates;
    float mCurElevation;
    float mTargetElevation;
    float mNewElevation;
    float mFuelRatio;
    EAirCombatState mCombatState;
    std::uint32_t mCombatStateTimeoutTick;
    std::int32_t mSustainedTurnTicks;
  };

  /**
   * What is left of a hovering unit's step until its new wobble target is drawn, in the unit's turn.
   */
  struct SUnitWobbleRest
  {
    moho::math::Vector3f mSurfaceNormal; // under it, without the sway
    bool mDraws;                         // the step draws a target: `UNIT_FinishWobble` ends it
    bool mTilts;                         // the unit stands on the surface and sways on its normal
  };

  struct SUnitTickRecord
  {
    static constexpr std::size_t kMaxPushes = 12u;

    /**
     * The unit's new state.
     */
    bool mScrolls;
    SScrollState mScroll;
    SOpaqueHandle mFormationLayer;
    std::uint64_t mFormationNumber;
    float mFormationTopSpeed;
    float mFormationDistanceMetric;
    std::int32_t mFormationPriorityOrder;
    bool mHasFormationSpeedData;
    moho::math::Vector3f mFormationHeadingHint;
    std::int32_t mStunTicks;
    SUnitMotionValues mMotion;
    bool mDropsWaypoints;
    float mResourceConsumed;
    SResourcePair mGranted;
    SResourcePair mSpent;
    SResourcePair mProduced;
    std::uint8_t mClearedTaskHints;
    bool mClearsGuardedByHint;
    bool mClearsEconomyHint;

    /**
     * What it does to others, in this order.
     */
    SOpaqueHandle mFormationLeader; // the unit's link to its leader
    bool mRelinksContacts;          // the links to the contacts are dropped and, with `mLinksContacts`, made anew
    bool mLinksContacts;
    bool mNotesGather;
    std::uint32_t mPushCount;
    SUnitTickPush mPushes[kMaxPushes];
    bool mWakesSteering;
    bool mRelinksPlatform;
    SOpaqueHandle mPlatform;
    moho::math::Vector3f mTried; // where the step led, also when the ground there turned it back
    bool mMoves;                 // hands `mPending` over as the next transform
    VTransform mPending;
    SUnitFlightRecord mFlight;        // set for an aircraft
    surface_motion::SHoverSway mSway; // set for a hovering unit
    SUnitWobbleRest mWobble;          // set for a hovering unit
    SUnitWaterState mWater;           // set for a unit that floats
    // Here the unit's animation runs, from the transform just handed over.
    bool mHealthChanges;
    float mHealth;
    bool mNotesBeatResources;
    bool mBanks;
    SResourcePair mBanked; // added to the army's stored and to its pending resources
  };

  /**
   * Works one tick out. Returns why it can't, with `record` in an unusable state and nothing else touched. `asked`,
   * for checks, grows by every place of the map whose ground the tick looked at.
   */
  [[nodiscard]] EUnitTickSerial
  UNIT_ComputeTick(const SUnitTickInput& input, SUnitTickRecord& record, SMapBox* asked = nullptr);

  /**
   * Ends the step of a hovering unit that drew `target`: its `sway`, and how it stands in `pending`. False: no valid
   * orientation came out.
   */
  [[nodiscard]] bool UNIT_FinishWobble(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& target,
    const SUnitWobbleRest& rest,
    surface_motion::SHoverSway& sway,
    VTransform& pending
  ) noexcept;
} // namespace moho
