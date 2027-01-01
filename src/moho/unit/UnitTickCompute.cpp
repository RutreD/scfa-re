// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/UnitTickCompute.h"

#include <type_traits>

#include "moho/entity/HealthMath.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/EconomyMath.h"
#include "moho/unit/AirMotionMath.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/unit/core/IUnit.h"

namespace moho
{
  class CArmyImpl;
  class COGrid;
  class CUnitMotion;
  class Entity;
  class Sim;
  class Unit;

  namespace
  {
    template <class T, class = void>
    struct SIsComplete : std::false_type
    {};
    template <class T>
    struct SIsComplete<T, std::void_t<decltype(sizeof(T))>> : std::true_type
    {};
    /**
     * This file works from its input alone. An include that brings one of these in would let it reach the live sim.
     */
    static_assert(!SIsComplete<Unit>::value && !SIsComplete<Entity>::value && !SIsComplete<Sim>::value);
    static_assert(!SIsComplete<CUnitMotion>::value && !SIsComplete<COGrid>::value && !SIsComplete<CArmyImpl>::value);

    constexpr EUnitMotionHorzEvent kStopped = static_cast<EUnitMotionHorzEvent>(3);
    constexpr float kMovingSpeedSq = 0.000001f;

    /**
     * One tick in the making: what the later steps read of the earlier ones.
     */
    struct STickWork
    {
      const SUnitTickInput& in;
      SUnitTickRecord& out;
      const RUnitBlueprint& blueprint;
      const RUnitBlueprintPhysics& physics;
      SUnitMotionValues& motion;
      VTransform transform;
      std::uint32_t contacts = 0u; // how many of the input's contacts the unit is linked to now
      bool hasWaypoint = false;
      EUnitTickSerial serial = EUnitTickSerial::None;
      SMapBox* asked = nullptr;

      /**
       * The footprint's cells at `position`, and the heights at their corners, are looked at.
       */
      void AsksCells(
        const moho::math::Vector3f& position
      ) const
      {
        if (asked != nullptr) {
          const SOCellPos cell = in.mFootprint->ToCellPos(position);
          asked->Add(static_cast<float>(cell.x), static_cast<float>(cell.z));
          asked->Add(
            static_cast<float>(cell.x + in.mFootprint->mSizeX + 1),
            static_cast<float>(cell.z + in.mFootprint->mSizeZ + 1)
          );
        }
      }
      /**
       * The heights at the corners of the cell around `position` are looked at.
       */
      void AsksHeight(
        const moho::math::Vector3f& position
      ) const
      {
        if (asked != nullptr) {
          asked->Add(std::floor(position.x), std::floor(position.z));
          asked->Add(std::floor(position.x) + 1.0f, std::floor(position.z) + 1.0f);
        }
      }
    };

    void AdvanceFormation(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      SUnitTickRecord& out = work.out;
      const SUnitFormationFacts& facts = in.mFormation;
      const float topSpeed = (in.mFlies ? work.blueprint.Air.MaxAirspeed : work.physics.MaxSpeed) * in.mMoveSpeedMult;
      float formationSpeed = 0.0f;
      float speedScale = 1.0f;

      out.mFormationLayer = facts.mFormation;
      out.mFormationNumber = facts.mFormation ? facts.mNumber : 0u;
      if (facts.mFormation) {
        out.mFormationPriorityOrder = facts.mGuarding ? 1 : surface_motion::FormationPriority(facts.mWeight);
        out.mFormationLeader = facts.mLeader;
        out.mFormationHeadingHint = facts.mTargetPosition;
        out.mFormationDistanceMetric = facts.mDistFromLeader;
        out.mHasFormationSpeedData = facts.mAllInFormation;
        if (facts.mLeaderCounts && !facts.mIgnoresFormation) {
          speedScale = 0.85f;
          if (facts.mAvgDistToTarget > 0.0f && (facts.mFollowsLeader || facts.mIsLeader)) {
            speedScale = surface_motion::FormationSpeedScale(in.mFlies, facts.mDistToTarget, facts.mAvgDistToTarget);
          }
          formationSpeed = facts.mSpeed;
        }
      } else {
        out.mFormationPriorityOrder = 1;
        out.mFormationLeader = {};
        out.mFormationHeadingHint = in.mCurTransform.pos_;
        out.mFormationDistanceMetric = 0.0f;
        out.mHasFormationSpeedData = false;
      }
      out.mFormationTopSpeed = surface_motion::LimitedTopSpeed(topSpeed, formationSpeed, speedScale);
    }

    /**
     * `CUnitMotion::AddImpulse` for the unit itself, on the ground.
     */
    void PushSelf(
      STickWork& work,
      const moho::math::Vector3f& impulse
    )
    {
      SUnitMotionValues& motion = work.motion;
      if (work.hasWaypoint) {
        motion.mInStateTransition = true;
      }
      surface_motion::BlendImpulse(motion.mVelocity, motion.mAcceleration, impulse);
      surface_motion::LimitPushedSpeed(motion.mVelocity, motion.mAcceleration, work.out.mFormationTopSpeed);
      motion.mProcessSurfaceCollision = true;
      motion.mIsBeingPushed = true;
      work.out.mWakesSteering = true;
    }

    void CollideWithContacts(
      STickWork& work
    )
    {
      constexpr float kMinPenetration = 0.001f;
      constexpr float kMinSeparationSq = 0.000001f;
      constexpr float kMinPushFactor = 0.1f;

      const SUnitTickInput& in = work.in;
      SUnitTickRecord& out = work.out;
      if (in.mCollisionsOff || in.mNaval) {
        return;
      }
      const float ownerMass = BlueprintCollisionMass(work.blueprint);
      const float approachSpeed = surface_motion::ApproachSpeed(work.motion.mVelocity, work.physics.MaxSpeed);

      for (std::uint32_t i = 0u; i < work.contacts; ++i) {
        const SUnitContact& contact = in.mContacts[i];
        if (contact.mPenetration < kMinPenetration) {
          continue;
        }
        if (contact.mIsProp) {
          work.serial = EUnitTickSerial::PropCollision;
          return;
        }
        if (!contact.mUnit || contact.mIgnored) {
          continue;
        }
        if (contact.mSameCommand) {
          return;
        }
        const bool sameFormation = !in.mAttacking && !contact.mAttacking && out.mFormationNumber != 0u &&
          out.mFormationNumber == contact.mFormationNumber;
        if (!contact.mMobile || sameFormation) {
          continue;
        }

        moho::math::Vector3f pushDir{};
        pushDir.x = in.mLastTransform.pos_.x - contact.mPosition.x;
        pushDir.y = 0.0f;
        pushDir.z = in.mLastTransform.pos_.z - contact.mPosition.z;
        const float separationSq = (pushDir.z * pushDir.z) + (pushDir.x * pushDir.x);
        if (separationSq < kMinSeparationSq) {
          work.serial = EUnitTickSerial::RandomPush;
          return;
        }
        moho::math::Vector3f::Normalize(&pushDir);

        const float pushMagnitude = surface_motion::PushMagnitude(work.blueprint, contact.mPenetration, approachSpeed);
        const float contactMass = BlueprintCollisionMass(*contact.mBlueprint);
        const float contactShare = ownerMass / (contactMass + ownerMass);
        const float ownerShare = 1.0f - contactShare;

        if (ownerShare > kMinPushFactor && contact.mPushesOwner) {
          PushSelf(work, surface_motion::OwnerPushImpulse(pushDir, pushMagnitude, ownerShare));
        }
        if (contactShare > kMinPushFactor && contact.mPushedByOwner) {
          if (out.mPushCount == SUnitTickRecord::kMaxPushes) {
            work.serial = EUnitTickSerial::ManyPushes;
            return;
          }
          out.mPushes[out.mPushCount++] =
            SUnitTickPush{contact.mUnit, surface_motion::ContactPushImpulse(pushDir, pushMagnitude, contactShare)};
        }
      }
    }

    /**
     * `CUnitMotion::CalcMoveCommon` for a unit that walks or drives.
     */
    [[nodiscard]] bool MoveOnSurface(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      SUnitMotionValues& motion = work.motion;
      const float attackAngle = work.blueprint.AI.AttackAngle;

      moho::math::Vector3f desiredTarget{};
      if (in.mHasSlavedTarget) {
        if (attackAngle > 0.0f) {
          desiredTarget = in.mSlavedTargetPosition;
        } else if (in.mSlavedWeaponKnown && in.mSlavedArcRange < 180.0f) {
          desiredTarget = surface_motion::SlavedWeaponHeading(
            in.mCurTransform,
            in.mSlavedTargetPosition,
            in.mSlavedArcRange,
            in.mHovers && work.hasWaypoint,
            motion.mTurningToSlavedTarget
          );
        }
      } else {
        motion.mTurningToSlavedTarget = false;
      }

      if (!surface_motion::IsLayerValidFor(in.mLayer, work.physics.MotionType)) {
        work.serial = EUnitTickSerial::WrongLayer;
        return false;
      }

      VTransform& transform = work.transform;
      const moho::math::Vector3f originalPosition = transform.pos_;
      if (!work.hasWaypoint || motion.mIsBeingPushed) {
        bool rotated = false;
        if (!surface_motion::IsBinaryZero(desiredTarget)) {
          moho::math::Vector3f steeringTarget = desiredTarget;
          if (attackAngle > 0.0f) {
            steeringTarget = surface_motion::AtAttackAngle(in.mCurTransform, steeringTarget, attackAngle);
          }
          rotated =
            surface_motion::TurnTowardDestination(work.physics, in.mTurnMult, transform, steeringTarget, in.mHovers);
        } else if (in.mNavigatorIdle) {
          moho::math::Vector3f formationVector{0.0f, 0.0f, 0.0f};
          if (in.mFormation.mFormation && in.mUsesFormationVector) {
            formationVector = in.mFormation.mForwardVector;
          }
          if (surface_motion::IsBinaryZero(formationVector)) {
            formationVector = in.mFormationVec;
          }
          if (!surface_motion::IsBinaryZero(formationVector)) {
            const moho::math::Vector3f formationDestination{
              originalPosition.x + formationVector.x,
              originalPosition.y + formationVector.y,
              originalPosition.z + formationVector.z,
            };
            rotated = surface_motion::TurnTowardDestination(
              work.physics, in.mTurnMult, transform, formationDestination, in.mHovers
            );
          }
        }

        motion.mAcceleration = {};
        const float speedSq = surface_motion::SpeedSqYZX(motion.mVelocity);
        if (!rotated && speedSq < surface_motion::kVelocityStopThresholdSq) {
          motion.mPos = transform.pos_;
          motion.mVelocity = {};
          return false;
        }

        motion.mVelocity = surface_motion::BrakedVelocity(motion.mVelocity, work.physics, in.mAccelerationMult);
        transform.pos_.x += motion.mVelocity.x;
        transform.pos_.y += motion.mVelocity.y;
        transform.pos_.z += motion.mVelocity.z;
        motion.mPos = transform.pos_;
      } else {
        transform.pos_ = in.mWaypoint.mPosition;
        if (in.mHovers) {
          surface_motion::TurnOnWaypoint(work.physics, in.mTurnMult, transform, in.mWaypoint, desiredTarget);
        } else {
          transform.orient_ = COORDS_Orient(in.mWaypoint.mDirection);
        }
        surface_motion::StepVelocity(transform.pos_, motion.mPos, motion.mVelocity, motion.mAcceleration);
        motion.mPos = in.mWaypoint.mPosition;
      }

      work.out.mTried = transform.pos_;
      const auto wontFit = [&](const moho::math::Vector3f& position) {
        work.AsksCells(position);
        return ground::WontFitAt(in.mGround, *in.mFootprint, position, in.mWholeMap, in.mLayer == LAYER_Water);
      };
      if (!wontFit(originalPosition) && wontFit(transform.pos_)) {
        motion.mAcceleration = {};
        motion.mVelocity = {};
        if (!motion.mIsBeingPushed) {
          PushSelf(
            work, surface_motion::BlockedStepImpulse(originalPosition, transform.pos_, work.out.mFormationTopSpeed)
          );
        }
        transform.pos_ = originalPosition;
        motion.mPos = transform.pos_;
      }
      return true;
    }

    /**
     * The raised platform under the unit, `CUnitMotion::FindIntersectingRaisedPlatform`.
     */
    [[nodiscard]] const SUnitContact* FindPlatform(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      const SUnitContact* platform = nullptr;
      float nearestDistanceSq = std::numeric_limits<float>::infinity();
      for (std::uint32_t i = 0u; i < work.contacts; ++i) {
        const SUnitContact& contact = in.mContacts[i];
        if (!contact.mUnit || contact.mMobile || contact.mBlueprint->Physics.RaisedPlatforms.empty()) {
          continue;
        }
        const float distanceSq = surface_motion::PlatformDistanceSq(in.mCurTransform.pos_, contact.mPosition);
        if (distanceSq < nearestDistanceSq) {
          nearestDistanceSq = distanceSq;
          platform = &contact;
        }
      }
      work.out.mRelinksPlatform = true;
      work.out.mPlatform = platform != nullptr ? platform->mUnit : SOpaqueHandle{};
      return platform;
    }

    /**
     * Puts the unit on the deck of `platform` or on the ground, a hovering one above it or above the water.
     */
    void SettleOnGround(
      STickWork& work,
      const SUnitContact* const platform
    )
    {
      const SUnitTickInput& in = work.in;
      const CHeightField& field = *in.mGround.heightField;
      moho::math::Vector3f surfaceNormal{};
      surface_motion::FitToGround(
        work.blueprint, work.transform, surfaceNormal, [&](const moho::math::Vector3f& corner) {
        work.AsksHeight(corner);
        float elevation = field.GetElevation(corner.x, corner.z);
        if (in.mHovers && in.mGround.seaLevel > elevation) {
          elevation = in.mGround.seaLevel;
        }
        if (platform != nullptr) {
          elevation += platform->mDead
            ? 0.0f
            : surface_motion::RaisedPlatformHeight(platform->mBlueprint->Physics, platform->mPosition, corner);
        }
        return elevation;
      }, [&] {
        work.AsksHeight(work.transform.pos_);
        return field.GetElevation(work.transform.pos_.x, work.transform.pos_.z);
      }
      );
      if (in.mHovers) {
        work.transform.pos_.y += in.mHover.mElevation;
        work.motion.mProcessSurfaceCollision = false;
        if (work.out.mWobble.mDraws) {
          work.out.mWobble.mSurfaceNormal = surfaceNormal;
          work.out.mWobble.mTilts = true;
          return;
        }
        const surface_motion::SHoverSway& sway = work.out.mSway;
        surfaceNormal = surface_motion::SwayingNormal(surfaceNormal, sway.mTilt, sway.mWobbleOffset);
      }
      COORDS_Tilt(&work.transform.orient_, surfaceNormal);
      work.motion.mProcessSurfaceCollision = false;
    }

    /**
     * `CUnitMotion::CalcMoveWater` after the step, for a unit that neither dives nor comes up and was on no platform.
     */
    void SettleOnWater(
      STickWork& work,
      const bool moved
    )
    {
      const SUnitTickInput& in = work.in;
      SUnitWaterState& water = work.out.mWater;
      if (in.mDives) {
        water.mDivingSpeed = 0.0f;
      }
      const SUnitContact* const platform = moved ? FindPlatform(work) : nullptr;
      const moho::math::Vector3f& dive = water.mRoll.mDive;
      const float rollSq = (dive.x * dive.x) + (dive.y * dive.y) + (dive.z * dive.z);
      if (!moved && !(rollSq > kMovingSpeedSq)) {
        return;
      }
      VTransform& transform = work.transform;
      const moho::math::Vector3f up =
        surface_motion::RollOnWater(work.physics, moho::math::Vector3f{0.0f, 0.0f, 0.0f}, water.mRoll);
      work.AsksHeight(transform.pos_);
      const float terrain = in.mGround.heightField->GetElevation(transform.pos_.x, transform.pos_.z);
      float deck = terrain;
      if (platform != nullptr) {
        deck += platform->mDead
          ? 0.0f
          : surface_motion::RaisedPlatformHeight(platform->mBlueprint->Physics, platform->mPosition, transform.pos_);
      }
      transform.pos_.y = surface_motion::HeightInWater(terrain, deck, in.mGround.seaLevel, water.mDepth);
      COORDS_Tilt(&transform.orient_, up);
    }

    /**
     * Whether the unit's step crossed onto another layer or terrain type, which its script is told about.
     */
    [[nodiscard]] EUnitTickSerial GroundChangeUnder(
      const STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      const moho::math::Vector3f& position = in.mCurTransform.pos_;
      const ERuleBPUnitMovementType motionType = work.physics.MotionType;
      work.AsksHeight(position);
      const float groundElevation = in.mGround.heightField->GetElevation(position.x, position.z);
      float waterSurface = in.mGround.seaLevel;
      if ((std::to_underlying(in.mFootprint->mOccupancyCaps) & std::to_underlying(EOccupancyCaps::OC_LAND)) != 0) {
        waterSurface += work.physics.LayerChangeOffsetHeight;
      }
      const bool walksUnderWater = motionType == RULEUMT_Amphibious || motionType == RULEUMT_Land;
      if (!(groundElevation > waterSurface)) {
        const bool floats = motionType == RULEUMT_Hover || motionType == RULEUMT_AmphibiousFloating;
        if (waterSurface > groundElevation && in.mLayer == LAYER_Land && (walksUnderWater || floats)) {
          return EUnitTickSerial::LayerChange;
        }
      } else if (
        (in.mLayer == LAYER_Seabed && walksUnderWater) ||
        (in.mLayer == LAYER_Water &&
         (motionType == RULEUMT_Hover || motionType == RULEUMT_AmphibiousFloating || motionType == RULEUMT_Water))
      ) {
        return EUnitTickSerial::LayerChange;
      }

      work.AsksCells(position);
      const std::uint8_t terrainType = ground::TerrainTypeUnder(
        *in.mGround.heightField, in.mGround.terrainTypes, in.mGround.terrainTypeWidth, *in.mFootprint, position
      );
      return terrainType != in.mTerrainType ? EUnitTickSerial::TerrainType : EUnitTickSerial::None;
    }

    /**
     * Hands the step over as the next transform, `CUnitMotion::MoveTo`.
     */
    void MoveTo(
      STickWork& work
    )
    {
      if (work.out.mWobble.mDraws) { // how it stands is known once it has drawn its wobble
        if (!IsValidVector3f(work.transform.pos_)) {
          work.serial = EUnitTickSerial::BadPosition;
          return;
        }
        work.out.mMoves = true;
        work.out.mPending = work.transform;
        return;
      }
      NormalizeQuatInPlace(&work.transform.orient_);
      const float normDelta = platform::Abs(moho::math::Quaternionf::LengthSq(work.transform.orient_) - 1.0f);
      if (!IsValidVector3f(work.transform.pos_) || normDelta >= 0.01f) {
        work.serial = EUnitTickSerial::BadPosition;
        return;
      }
      work.out.mMoves = true;
      work.out.mPending = work.transform;
    }

    [[nodiscard]] constexpr std::uint64_t StateBit(
      const EUnitState state
    ) noexcept
    {
      return std::uint64_t{1} << static_cast<std::uint32_t>(state);
    }

    /**
     * The axes and the force of an aircraft without a target, and what moves its body by them.
     */
    [[nodiscard]] air_motion::SControl SteerFlight(
      STickWork& work,
      const air_motion::SSteering& steering
    )
    {
      const SUnitFlightInput& in = work.in.mFlight;
      SUnitFlightRecord& out = work.out.mFlight;
      const RUnitBlueprintAir& air = work.blueprint.Air;
      const auto has = [&out](const EUnitState state) {
        return (out.mStates & StateBit(state)) != 0u;
      };

      constexpr float kLoadScale = 1.0f; // nothing an aircraft carries slows it
      float turnGain = air.KTurn * kLoadScale;
      VAxes3 axes{};
      axes.vX = {1.0f, 0.0f, 0.0f};
      axes.vY = {0.0f, 1.0f, 0.0f};
      axes.vZ = {0.0f, 0.0f, 1.0f};
      moho::math::Vector3f force = steering.mDesired;
      const moho::math::Vector3f& gravity = out.mBody.mConstants->mGravity;
      const bool hovers = !air.Winged &&
        (!has(UNITSTATE_Guarding) || has(UNITSTATE_Moving) || has(UNITSTATE_Ferrying) || has(UNITSTATE_Attacking) ||
         has(UNITSTATE_Building) || has(UNITSTATE_Repairing));
      if (hovers) {
        const bool worksOnFocus = has(UNITSTATE_Building) || has(UNITSTATE_Repairing);
        if (
          !air.HoverOverAttack && in.mHasFocus &&
          (worksOnFocus || has(UNITSTATE_Reclaiming) || has(UNITSTATE_Capturing))
        ) {
          if (work.in.mCurTick > in.mCombatStateTimeoutTick) {
            work.serial = EUnitTickSerial::Circling; // it draws at random how it goes on
            return {};
          }
          const CHeightField& field = *work.in.mGround.heightField;
          air_motion::CirclingAxes(
            work.blueprint,
            out.mBody,
            in.mPreviousVelocity,
            gravity,
            out.mCurElevation,
            work.in.mCurTransform.pos_,
            worksOnFocus ? in.mFocusX : work.in.mTargetPosition.x,
            worksOnFocus ? in.mFocusZ : work.in.mTargetPosition.z,
            air.StartTurnDistance * in.mCircling.mRadiusRatio,
            in.mCircling,
            [&](const std::int32_t x, const std::int32_t z) {
            const float height = static_cast<float>(field.GetHeightAt(x, z)) * ground::kHeightWordScale;
            return air.FlyInWater == 0u && work.in.mGround.seaLevel > height ? work.in.mGround.seaLevel : height;
          },
            axes,
            force
          );
          turnGain *= air.CirclingTurnMult;
        } else {
          air_motion::HoverAxes(
            work.blueprint, out.mBody, in.mPreviousVelocity, gravity, out.mCurElevation, steering.mWhenTooSlow, axes
          );
          out.mCombatStateTimeoutTick = 0u;
        }
      } else {
        const air_motion::SWingedFacts facts{
          work.out.mFormationTopSpeed,
          in.mOwnElevation,
          out.mCurElevation,
          out.mCombatState,
          has(UNITSTATE_Guarding),
          has(UNITSTATE_MovingDown)
        };
        air_motion::WingedAxes(work.blueprint, work.in.mCurTransform.orient_, facts, steering, axes, force, turnGain);
      }
      const float damping =
        in.mTargetChaser ? 1.0f : air_motion::MovementDamping(air, work.out.mFormationTopSpeed, steering.mDesired);
      return air_motion::ControlFor(air, out.mBody, axes, force, turnGain, kLoadScale, damping, false, gravity);
    }

    /**
     * `CUnitMotion::CalcMoveAir` for an aircraft in the air that has no target and doesn't land.
     */
    void Fly(
      STickWork& work
    )
    {
      const SUnitFlightInput& in = work.in.mFlight;
      SUnitFlightRecord& out = work.out.mFlight;
      const RUnitBlueprintAir& air = work.blueprint.Air;
      const CHeightField& field = *work.in.mGround.heightField;
      const float seaLevel = work.in.mGround.seaLevel;
      const float topSpeed = work.out.mFormationTopSpeed;
      const moho::math::Vector3f position = work.transform.pos_;
      const moho::math::Vector3f& goal = work.in.mTargetPosition;

      air_motion::SSteering steering;
      steering.mHeading = air_motion::HeadingOf(work.transform.orient_);
      const float groundSpeed = std::sqrt((in.mVelocity.x * in.mVelocity.x) + (in.mVelocity.z * in.mVelocity.z));
      out.mBody.SetTransform(work.transform);

      float ground = field.GetElevation(position.x, position.z);
      if (air.FlyInWater == 0u && seaLevel > ground) {
        ground = seaLevel;
      }

      moho::math::Vector3f& desired = steering.mDesired;
      desired = {goal.x - position.x, 0.0f, goal.z - position.z};
      const float distance = std::sqrt((desired.x * desired.x) + (desired.z * desired.z));
      (void)VecSetLength(&desired, in.mAlwaysUseTopSpeed ? topSpeed : std::min(distance, topSpeed));

      const bool isFar = distance > air.StartTurnDistance;
      if (!isFar) { // also at a goal that is no number
        const auto autoLandTicks = static_cast<std::int32_t>(air.AutoLandTime * 10.0f);
        const std::int32_t since = work.motion.mPreparationTick;
        if (
          since > 0 && autoLandTicks > 0 &&
          work.in.mCurTick > static_cast<std::uint32_t>(autoLandTicks) + static_cast<std::uint32_t>(since)
        ) {
          work.serial = EUnitTickSerial::Landing; // it looks for a place to land
          return;
        }
        moho::math::Vector3f facing{0.0f, 0.0f, 0.0f};
        if (work.in.mFormation.mFormation && work.in.mUsesFormationVector) {
          facing = work.in.mFormation.mForwardVector;
        }
        if (facing != moho::math::Vector3f::ZERO) {
          out.mFormationVec = facing;
        } else if (out.mFormationVec != moho::math::Vector3f::ZERO) {
          (void)NormalizeVectorInto(&facing, out.mFormationVec);
        } else {
          facing = steering.mHeading;
        }
        steering.mWhenTooSlow = facing;
      } else {
        steering.mWhenTooSlow = desired;
        out.mStates &= ~StateBit(UNITSTATE_MovingDown);
        if ((out.mStates & StateBit(UNITSTATE_CannotFindPlaceToLand)) != 0u) {
          work.serial = EUnitTickSerial::Landing; // its command learns that it flies on
          return;
        }
      }
      out.mNewElevation = in.mOwnElevation;
      out.mStates &= ~(StateBit(UNITSTATE_MovingUp) | StateBit(UNITSTATE_MakingAttackRun));

      const float maxAirSpeed = work.in.mMoveSpeedMult * air.MaxAirspeed * 5.0f;
      air_motion::FollowGround(
        air,
        position.y,
        std::min(maxAirSpeed, distance),
        false,
        desired,
        out.mTargetElevation,
        [&](const float lookAhead) {
        const float highest = ground::HighestAround(field, position, in.mLookAheadMult * lookAhead);
        return air.FlyInWater == 0u && seaLevel > highest ? seaLevel : highest;
      }
      );
      out.mCurElevation = position.y - ground;
      desired.y = (out.mTargetElevation + out.mNewElevation) - position.y;
      if (in.mCombatState == ACS_None) {
        air_motion::SlowWhileLow(out.mNewElevation, out.mCurElevation, topSpeed, out.mBody.mVelocity, desired);
      }
      out.mSustainedTurnTicks = 0;
      out.mCombatState = ACS_None;

      (void)NormalizeVectorInto(&steering.mDirection, desired);
      const air_motion::SControl control = SteerFlight(work, steering);
      if (work.serial != EUnitTickSerial::None) {
        return;
      }
      out.mForce = control.mForce;
      out.mTorque = control.mBodyTorque;

      const bool sinks = (out.mStates & StateBit(UNITSTATE_MovingDown)) != 0u;
      if (in.mVertEvent != (sinks ? UMVE_Down : UMVE_Top)) {
        work.serial = EUnitTickSerial::VertEvent;
        return;
      }
      if (
        work.motion.mHorzEvent !=
        air_motion::HorzEventInFlight(isFar, in.mAlwaysUseTopSpeed, false, groundSpeed, topSpeed)
      ) {
        work.serial = EUnitTickSerial::HorzEvent;
        return;
      }

      out.mPreviousVelocity = out.mBody.mVelocity;
      out.mBody.IntegrateFreefallStep(control.mForce, air_motion::kStepSeconds, control.mTorque);
      BuildTransformFromSPhysBody(&work.transform, &out.mBody);
      MoveTo(work);
    }

    /**
     * The fuel and the step of an aircraft.
     */
    void AdvanceFlight(
      STickWork& work
    )
    {
      const SUnitFlightInput& in = work.in.mFlight;
      SUnitFlightRecord& out = work.out.mFlight;
      out.mBody = in.mBody;
      out.mPreviousVelocity = in.mPreviousVelocity;
      out.mForce = in.mForce;
      out.mTorque = in.mTorque;
      out.mFormationVec = work.in.mFormationVec;
      out.mStates = in.mStates;
      out.mCurElevation = in.mCurElevation;
      out.mTargetElevation = in.mTargetElevation;
      out.mNewElevation = in.mNewElevation;
      out.mFuelRatio = in.mFuelRatio;
      out.mCombatState = in.mCombatState;
      out.mCombatStateTimeoutTick = in.mCombatStateTimeoutTick;
      out.mSustainedTurnTicks = in.mSustainedTurnTicks;

      if (!(in.mFuelUseTime <= 0.0f)) {
        out.mFuelRatio = air_motion::DrainedFuel(in.mFuelRatio, in.mFuelUseTime);
        if (out.mFuelRatio == 0.0f && in.mFuelRatio > 0.0f) {
          work.serial = EUnitTickSerial::FuelEmpty;
          return;
        }
      }
      if (!work.in.mImmobile && work.out.mStunTicks == 0) {
        Fly(work);
      } else if (work.motion.mHorzEvent != kStopped) {
        work.serial = EUnitTickSerial::HorzEvent;
      }
    }

    void AdvanceMotion(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      SUnitTickRecord& out = work.out;
      SUnitMotionValues& motion = work.motion;

      if (in.mGathers || in.mClearsContacts) {
        out.mRelinksContacts = true;
        out.mLinksContacts = in.mGathers;
        out.mNotesGather = in.mGathers;
        work.contacts = in.mGathers ? in.mContactCount : 0u;
        CollideWithContacts(work);
        if (work.serial != EUnitTickSerial::None) {
          return;
        }
      }

      if (in.mHasHeadCommand) {
        motion.mPreparationTick = 0;
      } else if (motion.mPreparationTick == 0) {
        motion.mPreparationTick = static_cast<std::int32_t>(in.mCurTick);
      }

      if (in.mFlies) {
        AdvanceFlight(work);
        return;
      }

      const bool held = in.mImmobile || out.mStunTicks != 0;
      if (held) {
        out.mDropsWaypoints = true;
        work.hasWaypoint = false;
      } else if (moho::math::Vector3f::LengthSq(motion.mVelocity) > kMovingSpeedSq) {
        work.serial = GroundChangeUnder(work);
        if (work.serial != EUnitTickSerial::None) {
          return;
        }
      }

      const bool moved = MoveOnSurface(work);
      if (work.serial != EUnitTickSerial::None) {
        return;
      }
      if (!held && in.mFloats) {
        SettleOnWater(work, moved);
      } else if (!held && in.mHovers) {
        const SUnitContact* const platform =
          moved || motion.mProcessSurfaceCollision ? FindPlatform(work) : nullptr; // it was on none
        surface_motion::SHoverSway& sway = out.mSway;
        surface_motion::LeanIntoAcceleration(work.physics, motion.mAcceleration, sway.mTilt);
        out.mWobble.mDraws = in.mHover.mDrawsWobble;
        if (!out.mWobble.mDraws) {
          surface_motion::WobbleToward(work.physics, in.mHover.mWobbleTarget, sway.mWobbleOffset, sway.mWobbleVelocity);
        }
        if (!in.mTeleporting || motion.mProcessSurfaceCollision) {
          SettleOnGround(work, platform);
        }
        motion.mProcessSurfaceCollision = false;
      } else if (!held && ((moved && !in.mTeleporting) || motion.mProcessSurfaceCollision)) {
        SettleOnGround(work, FindPlatform(work));
      }

      EUnitMotionHorzEvent event = kStopped;
      if (moved) {
        event = surface_motion::HorzEventAfterStep(
          motion.mHorzEvent,
          motion.mVelocity,
          out.mFormationTopSpeed,
          in.mCurTransform.pos_,
          in.mTargetPosition,
          in.mMoveSpeedMult,
          work.physics.MaxSpeed,
          work.hasWaypoint && in.mWaypoint.mState == PPS_1
        );
      }
      if (event != motion.mHorzEvent) {
        work.serial = EUnitTickSerial::HorzEvent;
        return;
      }

      if (!held) {
        MoveTo(work);
      }
    }

    void AdvanceHealth(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      if (!(in.mMaxHealth > in.mHealth && in.mRegenRate > 0.0f)) {
        return;
      }
      const float delta = in.mRegenRate * 0.1f;
      if (delta == 0.0f) {
        return;
      }
      const float next = health_math::Adjusted(in.mHealth, in.mMaxHealth, delta);
      if (next == in.mHealth) {
        return;
      }
      const float invMaxHealth = 1.0f / in.mMaxHealth;
      if (health_math::Quarter(invMaxHealth, next) != health_math::Quarter(invMaxHealth, in.mHealth)) {
        work.serial = EUnitTickSerial::HealthStep;
        return;
      }
      work.out.mHealthChanges = true;
      work.out.mHealth = next;
    }

    void AdvanceResources(
      STickWork& work
    )
    {
      const SUnitTickInput& in = work.in;
      SUnitTickRecord& out = work.out;
      float productionRate = 1.0f;
      if (!in.mNaturalProducer && in.mHasRequest) {
        productionRate = economy_math::LimitingRate(in.mRequested, in.mGranted);
      }
      if (in.mConsumes) {
        out.mResourceConsumed = economy_math::LimitingRate(in.mRequested, in.mGranted);
        SResourcePair desired = in.mRequested;
        desired.energy *= out.mResourceConsumed;
        desired.mass *= out.mResourceConsumed;
        const SResourcePair taken = economy_math::Withdraw(out.mGranted, desired);
        out.mSpent.energy += taken.energy;
        out.mSpent.mass += taken.mass;
        out.mNotesBeatResources = true;
      }
      if (!in.mProduces) {
        return;
      }
      const SResourcePair produced = economy_math::ProducedThisTick(in.mProductionPerSecond, productionRate);
      out.mBanks = true;
      out.mBanked = produced;
      if (in.mBankedScale != 1.0f) {
        out.mBanked.energy *= in.mBankedScale;
        out.mBanked.mass *= in.mBankedScale;
      }
      out.mProduced.energy += produced.energy;
      out.mProduced.mass += produced.mass;
      out.mNotesBeatResources = true;
    }
  } // namespace

  const char* UNIT_TickSerialName(
    const EUnitTickSerial reason
  ) noexcept
  {
    static constexpr const char* kNames[] = {
      "none",
      "a switch it needs is off",
      "sync log",
      "water bodies",
      "not mobile",
      "dead",
      "being built",
      "motion type",
      "layer",
      "motion state",
      "layer transition",
      "fuel",
      "attached",
      "silo",
      "guard formation to make",
      "economy event",
      "storage",
      "pod to assist",
      "factory",
      "shooter to drop",
      "formation index",
      "formation leader to elect",
      "more contacts than it holds",
      "prop collision script",
      "random push",
      "more pushes than it holds",
      "layer change script",
      "terrain type script",
      "wrong layer",
      "motion event script",
      "health script",
      "bad position",
      "body turned to a moving target",
      "target in flight",
      "looks for a place to land",
      "comes from or goes to a carrier",
      "circles on at random",
      "climb or landing script",
      "out of fuel script",
      "new wobble at random",
      "dives or comes up",
    };
    static_assert(std::size(kNames) == static_cast<std::size_t>(EUnitTickSerial::Count));
    return reason < EUnitTickSerial::Count ? kNames[static_cast<std::size_t>(reason)] : "?";
  }

  EUnitTickSerial UNIT_ComputeTick(
    const SUnitTickInput& input,
    SUnitTickRecord& record,
    SMapBox* const asked
  )
  {
    record.mScrolls = input.mHasScroller;
    record.mScroll = input.mScroll;
    record.mMotion = input.mMotion;
    record.mDropsWaypoints = false;
    record.mResourceConsumed = 0.0f;
    record.mGranted = input.mGranted;
    record.mSpent = input.mSpent;
    record.mProduced = input.mProduced;
    record.mClearedTaskHints = input.mEmptyTaskHints;
    record.mClearsGuardedByHint = input.mGuardedByEmpty;
    record.mClearsEconomyHint = input.mEconomyEventsEmpty;
    record.mRelinksContacts = false;
    record.mLinksContacts = false;
    record.mNotesGather = false;
    record.mPushCount = 0u;
    record.mSway = input.mHover.mSway;
    record.mWobble = {};
    record.mWater = input.mWater;
    record.mWakesSteering = false;
    record.mRelinksPlatform = false;
    record.mPlatform = {};
    record.mTried = input.mCurTransform.pos_;
    record.mMoves = false;
    record.mHealthChanges = false;
    record.mHealth = input.mHealth;
    record.mNotesBeatResources = false;
    record.mBanks = false;
    record.mBanked = {};
    record.mStunTicks = input.mStunTicks > 0 ? input.mStunTicks - 1 : input.mStunTicks;

    STickWork work{input, record, *input.mBlueprint, input.mBlueprint->Physics, record.mMotion, input.mCurTransform};
    work.contacts = input.mContactCount;
    work.hasWaypoint = input.mHasWaypoint;
    work.asked = asked;

    if (input.mHasScroller) {
      SCROLL_Advance(input.mScroller, input.mCurTransform, input.mLastTransform, record.mScroll);
    }
    AdvanceFormation(work);
    AdvanceMotion(work);
    if (work.serial == EUnitTickSerial::None) {
      AdvanceHealth(work);
    }
    if (work.serial == EUnitTickSerial::None) {
      AdvanceResources(work);
    }
    return work.serial;
  }

  bool UNIT_FinishWobble(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& target,
    const SUnitWobbleRest& rest,
    surface_motion::SHoverSway& sway,
    VTransform& pending
  ) noexcept
  {
    surface_motion::WobbleToward(physics, target, sway.mWobbleOffset, sway.mWobbleVelocity);
    if (rest.mTilts) {
      COORDS_Tilt(&pending.orient_, surface_motion::SwayingNormal(rest.mSurfaceNormal, sway.mTilt, sway.mWobbleOffset));
    }
    NormalizeQuatInPlace(&pending.orient_);
    return platform::Abs(moho::math::Quaternionf::LengthSq(pending.orient_) - 1.0f) < 0.01f;
  }
} // namespace moho
