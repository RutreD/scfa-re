// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "legacy/math/X87Math.h"
#include "moho/ai/EAirCombatState.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/SPhysBody.h"
#include "moho/unit/EUnitMotionEnums.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "platform/NanSign.h"

/**
 * Added in our engine implementation (sim_UnitTicksAheadAir): the arithmetic of an aircraft's motion step on plain
 * values. `CUnitMotion` and the split tick (`UnitTickCompute.cpp`) call the same functions, so the two can't round
 * differently. Nothing here may see a unit, the sim, the grid or Lua.
 */
namespace moho::air_motion
{
  /**
   * One ulp above the float nearest 0.005, as `surface_motion::kNearStopSpeedScale` is for 0.08.
   */
  inline constexpr float kStoppingSpeedScale = 0x1.47ae16p-8f;
  inline constexpr float kFuelDrainTicksPerSecond = 10.0f;
  inline constexpr float kStepSeconds = 0.1f;

  /**
   * The direction an aircraft's nose points in, seen from above.
   */
  [[nodiscard]] inline moho::math::Vector3f HeadingOf(
    const moho::math::Quaternionf& orientation
  )
  {
    moho::math::Vector3f heading = VAxes3(orientation).vZ;
    heading.y = 0.0f;
    (void)NormalizeVectorInto(&heading, heading);
    return heading;
  }

  /**
   * How strongly the speed an aircraft has is worked against.
   */
  [[nodiscard]] inline float MovementDamping(
    const RUnitBlueprintAir& air,
    const float topSpeed,
    const moho::math::Vector3f& movement
  ) noexcept
  {
    float clampedSpeed = std::sqrt((movement.x * movement.x) + (movement.y * movement.y) + (movement.z * movement.z));
    if (clampedSpeed > topSpeed) {
      clampedSpeed = topSpeed;
    }

    float dampingDenominator = 1.0f;
    if (clampedSpeed > 1.0f) {
      dampingDenominator = clampedSpeed;
    }

    if (topSpeed <= dampingDenominator) {
      return air.KMove;
    }

    const float damping = topSpeed / dampingDenominator;
    return damping > air.KMoveDamping ? air.KMoveDamping : damping;
  }

  /**
   * The lift wings give at `wingFactor`, the share of them that points up. `ownElevation`: the height it is to keep.
   */
  [[nodiscard]] inline float WingedLift(
    const RUnitBlueprintAir& air,
    const float ownElevation,
    const float curElevation,
    const float maxLift,
    const float wingFactor
  ) noexcept
  {
    const float lift = (wingFactor - 0.5f) * air.LiftFactor;
    if (!(lift > 0.0f)) {
      const float halfElevation = ownElevation * 0.5f;
      if (halfElevation > curElevation) {
        return halfElevation - curElevation;
      }
    } else if (!(maxLift > lift)) {
      return maxLift;
    }
    return lift;
  }

  /**
   * The vectors a step steers by.
   */
  struct SSteering
  {
    moho::math::Vector3f mHeading;     // where the nose points
    moho::math::Vector3f mDesired;     // the velocity it wants
    moho::math::Vector3f mDirection;   // that one's direction
    moho::math::Vector3f mWhenTooSlow; // where to turn when it is too slow or too close to steer
  };

  /**
   * What the turn of a winged aircraft depends on besides its blueprint.
   */
  struct SWingedFacts
  {
    float mTopSpeed;
    float mOwnElevation;
    float mCurElevation;
    EAirCombatState mCombatState;
    bool mGuarding;
    bool mMovingDown;
  };

  /**
   * The axes a winged aircraft turns to, the force it wants, and what its turn adds to `turnGain`.
   */
  inline void WingedAxes(
    const RUnitBlueprint& blueprint,
    const moho::math::Quaternionf& orientation,
    const SWingedFacts& facts,
    const SSteering& steering,
    VAxes3& axes,
    moho::math::Vector3f& force,
    float& turnGain
  )
  {
    const RUnitBlueprintAir& air = blueprint.Air;
    const moho::math::Vector3f& heading = steering.mHeading;
    const moho::math::Vector3f& desired = steering.mDesired;
    const moho::math::Vector3f& direction = steering.mDirection;
    const EAirCombatState combatState = facts.mCombatState;

    // The y component of its up axis.
    const float upY = 1.0f - (((orientation.x * orientation.x) + (orientation.z * orientation.z)) * 2.0f);

    axes.vX = {1.0f, 0.0f, 0.0f};
    axes.vY = {0.0f, 1.0f, 0.0f};
    axes.vZ = {0.0f, 0.0f, 1.0f};

    const float planarSpeed = std::sqrt((desired.z * desired.z) + (desired.x * desired.x));
    const float limitedSpeed = std::min(planarSpeed, facts.mTopSpeed);
    const bool isBelowStartTurnDistance = air.StartTurnDistance > limitedSpeed;

    moho::math::Vector3f selected{};
    if (!isBelowStartTurnDistance || facts.mGuarding || combatState != ACS_None) {
      selected = direction;

      force.x = heading.x * limitedSpeed;
      force.y = heading.y * limitedSpeed;
      force.z = heading.z * limitedSpeed;

      if (combatState <= ACS_NormalTurn) {
        const float alignment = ((direction.y * heading.y) + (direction.z * heading.z)) + (direction.x * heading.x);

        float forceScale = 0.5f;
        if (alignment > 0.5f) {
          forceScale = alignment;
        }

        if (facts.mGuarding && isBelowStartTurnDistance) {
          float guardScale = 0.5f; // at least
          const float startTurnRatio = limitedSpeed / air.StartTurnDistance;
          if (startTurnRatio > guardScale) {
            guardScale = startTurnRatio;
          }

          if (guardScale <= forceScale) {
            forceScale = guardScale;
          }
        }

        force.x *= forceScale;
        force.y *= forceScale;
        force.z *= forceScale;
      }

      // Only here does the lift of the wings take the place of the vertical force.
      force.y = WingedLift(air, facts.mOwnElevation, facts.mCurElevation, desired.y, upY);
    } else {
      selected = steering.mWhenTooSlow;
    }

    moho::math::Vector3f selectedPlanar{};
    const float selectedPlanarLength = std::sqrt((selected.z * selected.z) + (selected.x * selected.x));
    if (selectedPlanarLength > 0.0f) {
      const float inverseLength = 1.0f / selectedPlanarLength;
      selectedPlanar.x = selected.x * inverseLength;
      selectedPlanar.z = selected.z * inverseLength;
    }

    const moho::math::Vector3f headingQuarterTurn = surface_motion::Rotated(heading, kQuatYawPos90);
    // Minus() keeps a multiplication: a compiler takes one by a plain -1 for a change of the sign, a NaN's too.
    const float turnSign = 0.0f > ((headingQuarterTurn.z * selected.z) + (headingQuarterTurn.y * selected.y) +
                                   (headingQuarterTurn.x * selected.x))
      ? platform::Minus(1.0f)
      : 1.0f;

    float turnDelta = fa::Atan2Difference(selectedPlanar.x, selectedPlanar.z, heading.x, heading.z);
    if (turnDelta <= 3.1415927f) {
      if (turnDelta < -3.1415927f) {
        turnDelta += 6.2831855f;
      }
    } else {
      turnDelta -= 6.2831855f;
    }

    const float maxTurnSpeed = (combatState == ACS_CombatTurn) ? air.CombatTurnSpeed : air.TurnSpeed;
    const float maxTurnDelta = maxTurnSpeed * 0.1f;
    const float minTurnDelta = platform::Minus(maxTurnDelta);
    if (!(maxTurnDelta > turnDelta)) { // a NaN takes the largest turn
      turnDelta = maxTurnDelta;
    }
    if (turnDelta < minTurnDelta) {
      turnDelta = minTurnDelta;
    }

    // Half the angle of ten times the turn.
    const float halfTurnAngle = (turnDelta * 10.0f) * 0.5f;
    const float sinHalfTurn = fa::sin(halfTurnAngle);
    const float signedZeroLane = sinHalfTurn * 0.0f;
    const moho::math::Quaternionf turnQuaternion{
      fa::cos(halfTurnAngle),
      signedZeroLane,
      sinHalfTurn,
      signedZeroLane,
    };

    // The nose is turned, not the wanted direction: that would ask for a full step past the target, and an aircraft
    // would fly past its goal and never come back. Only x and z are taken over.
    moho::math::Vector3f turned = selected;
    const moho::math::Vector3f turnVector = surface_motion::Rotated(heading, turnQuaternion);
    turned.x = turnVector.x;
    turned.z = turnVector.z;
    moho::math::Vector3f::Normalize(&turned);

    const float turnScaleLimit = isBelowStartTurnDistance ? 0.5f : 1.0f;
    float turnScale = limitedSpeed / air.StartTurnDistance;
    if (turnScale > turnScaleLimit) {
      turnScale = turnScaleLimit;
    }

    float bankFactor = air.BankFactor;
    // It banks by the wanted direction: by the turned nose small corrections would grow, and a change of height alone
    // would bank it.
    float forwardAlignment =
      (selectedPlanar.y * heading.y) + (selectedPlanar.z * heading.z) + (selectedPlanar.x * heading.x);

    if (combatState == ACS_NormalTurn) {
      const float alignmentSquared = forwardAlignment * forwardAlignment;
      const float alignmentFourth = alignmentSquared * alignmentSquared;
      forwardAlignment = alignmentFourth * alignmentFourth;
      bankFactor = air.BankFactor * 10.0f;
    }

    if (!(forwardAlignment > 0.0f)) {
      forwardAlignment = 0.0f;
    }

    const float wingBlend = 1.0f - forwardAlignment;
    const float elevationScale = facts.mMovingDown ? (facts.mCurElevation / blueprint.Physics.Elevation) : 1.0f;
    const float wingOrientationBias = ((elevationScale * wingBlend) * bankFactor) * turnScale * turnSign;
    // A dot product with the world's up axis, not a bare y.
    const float turnedUp = ((turned.z + turned.x) * 0.0f) + turned.y;
    const float wingProjectionScale = turnedUp * turnScale;

    const moho::math::Vector3f wingProjection{
      selectedPlanar.x * wingProjectionScale,
      selectedPlanar.y * wingProjectionScale,
      selectedPlanar.z * wingProjectionScale,
    };

    const moho::math::Vector3f wingAxis = surface_motion::Rotated(turned, kQuatYawPos90);
    moho::math::Vector3f wingUp{
      (wingOrientationBias * wingAxis.x) - wingProjection.x,
      (wingAxis.y * wingOrientationBias) + 1.0f - wingProjection.y, // the 1 is the world's up axis
      (wingOrientationBias * wingAxis.z) - wingProjection.z,
    };

    const float wingUpLength = std::sqrt((wingUp.z * wingUp.z) + (wingUp.y * wingUp.y) + (wingUp.x * wingUp.x));
    axes.vY = wingUpLength > 0.0f ? wingUp / wingUpLength : moho::math::Vector3f::Zero();
    axes.vZ = turned;

    if (combatState == ACS_CombatTurn) {
      turnGain += air.TightTurnMultiplier * wingBlend;
    } else if (combatState == ACS_Combat || combatState == ACS_NormalTurn) {
      turnGain += wingBlend;
    }
  }

  /**
   * The axes an aircraft that hovers turns to: it leans into its change of speed and faces `facing`.
   */
  inline void HoverAxes(
    const RUnitBlueprint& blueprint,
    const SPhysBody& body,
    const moho::math::Vector3f& previousVelocity,
    const moho::math::Vector3f& gravity,
    const float curElevation,
    const moho::math::Vector3f& facing,
    VAxes3& axes
  ) noexcept
  {
    const RUnitBlueprintAir& air = blueprint.Air;
    moho::math::Vector3f velocityDelta{
      body.mVelocity.x - previousVelocity.x,
      body.mVelocity.y - previousVelocity.y,
      body.mVelocity.z - previousVelocity.z,
    };

    if (air.BankForward == 0u) {
      const float forwardX =
        ((body.mOrientation.x * body.mOrientation.z) + (body.mOrientation.w * body.mOrientation.y)) * 2.0f;
      const float forwardY =
        ((body.mOrientation.y * body.mOrientation.z) - (body.mOrientation.w * body.mOrientation.x)) * 2.0f;
      const float forwardZ =
        1.0f - (((body.mOrientation.x * body.mOrientation.x) + (body.mOrientation.y * body.mOrientation.y)) * 2.0f);

      // both the squared length and projection in z, y, x order.
      const float forwardLengthSq = (forwardZ * forwardZ) + (forwardY * forwardY) + (forwardX * forwardX);
      if (forwardLengthSq > 0.0f) {
        const float projectionScale =
          ((forwardZ * velocityDelta.z) + (forwardY * velocityDelta.y) + (forwardX * velocityDelta.x)) /
          forwardLengthSq;
        velocityDelta.x -= forwardX * projectionScale;
        velocityDelta.y -= forwardY * projectionScale;
        velocityDelta.z -= forwardZ * projectionScale;
      }
    }

    float elevationRatio = curElevation / blueprint.Physics.Elevation;
    if (elevationRatio > 1.0f) {
      elevationRatio = 1.0f;
    }

    const float bankScale = air.BankFactor * elevationRatio;
    axes.vY.x = (velocityDelta.x * bankScale) - (gravity.x * 0.1f);
    axes.vY.y = (velocityDelta.y * bankScale) - (gravity.y * 0.1f);
    axes.vY.z = (velocityDelta.z * bankScale) - (gravity.z * 0.1f);
    axes.vZ = facing;
  }

  /**
   * How an aircraft circles, drawn anew at random when its time for it is over.
   */
  struct SCircling
  {
    float mElevationOffset;
    float mRadiusRatio;
    bool mFlipped;
  };

  /**
   * The axes and the velocity of an aircraft at `position` that circles `centerX`, `centerZ` at `radius`.
   * `elevationAt(x, z)`: the surface at a corner of the map's cells.
   */
  template <class ElevationAt>
  void CirclingAxes(
    const RUnitBlueprint& blueprint,
    const SPhysBody& body,
    const moho::math::Vector3f& previousVelocity,
    const moho::math::Vector3f& gravity,
    const float curElevation,
    const moho::math::Vector3f& position,
    const float centerX,
    const float centerZ,
    const float radius,
    const SCircling& circling,
    const ElevationAt& elevationAt,
    VAxes3& axes,
    moho::math::Vector3f& velocity
  )
  {
    const RUnitBlueprintAir& air = blueprint.Air;
    moho::math::Vector3f toTarget{centerX - position.x, 0.0f, centerZ - position.z};
    if (
      ((centerZ - position.z) * (centerZ - position.z)) + ((centerX - position.x) * (centerX - position.x)) < 0.000001f
    ) {
      toTarget = moho::math::Vector3f{1.0f, 0.0f, 0.0f};
    }
    moho::math::Vector3f::Normalize(&toTarget);

    moho::math::Vector3f tangentDirection{};
    MultQuadVec(&tangentDirection, &toTarget, circling.mFlipped ? &kQuatYawNeg90 : &kQuatYawPos90);

    moho::math::Vector3f steerOffset{
      (tangentDirection.x * air.MinAirspeed) + position.x - centerX,
      (tangentDirection.y * air.MinAirspeed) + position.y - position.y,
      (tangentDirection.z * air.MinAirspeed) + position.z - centerZ
    };
    (void)VecSetLength(&steerOffset, radius);

    const float aimX = steerOffset.x + centerX;
    const float aimZ = steerOffset.z + centerZ;
    const float elevation = elevationAt(fa::RoundToInt(aimX), fa::RoundToInt(aimZ));

    velocity.z = aimZ - position.z;
    velocity.x = aimX - position.x;
    velocity.y = (blueprint.Physics.AttackElevation + circling.mElevationOffset + elevation) - position.y;

    const float desiredLength =
      std::sqrt((velocity.z * velocity.z) + (velocity.y * velocity.y) + (velocity.x * velocity.x));
    const float desiredSpeed = (air.MaxAirspeed > desiredLength) ? desiredLength : air.MaxAirspeed;
    (void)VecSetLength(&velocity, desiredSpeed);

    HoverAxes(blueprint, body, previousVelocity, gravity, curElevation, toTarget, axes);
  }

  /**
   * What moves an aircraft's body for one step.
   */
  struct SControl
  {
    moho::math::Vector3f mForce;
    moho::math::Vector3f mTorque;     // in the world, scaled by the body's inertia
    moho::math::Vector3f mBodyTorque; // in the body's own axes, not scaled
  };

  /**
   * The force and torque that turn `body` to `axes` and give it `steeringForce`. `docking`: close above a carrier.
   */
  [[nodiscard]] inline SControl ControlFor(
    const RUnitBlueprintAir& air,
    const SPhysBody& body,
    VAxes3 axes,
    const moho::math::Vector3f& steeringForce,
    const float turnGain,
    const float loadScale,
    const float movementDamping,
    const bool docking,
    const moho::math::Vector3f& gravity
  )
  {
    const float rollGain = air.KRoll * loadScale;
    const float liftGain = air.KLift * loadScale;

    axes.OrthoNormalize();

    moho::math::Quaternionf desiredOrientation{};
    MatrixColumnsToQuatCanonical(&axes.vX, &desiredOrientation);

    const moho::math::Quaternionf conjugateOrientation = ConjugateQuat(body.mOrientation);
    moho::math::Quaternionf relativeOrientation{};
    relativeOrientation.w =
      ((conjugateOrientation.w * desiredOrientation.w - conjugateOrientation.x * desiredOrientation.x) -
       conjugateOrientation.y * desiredOrientation.y) -
      conjugateOrientation.z * desiredOrientation.z;
    relativeOrientation.x =
      ((conjugateOrientation.x * desiredOrientation.w + conjugateOrientation.w * desiredOrientation.x) +
       conjugateOrientation.y * desiredOrientation.z) -
      conjugateOrientation.z * desiredOrientation.y;
    relativeOrientation.y =
      ((conjugateOrientation.y * desiredOrientation.w + conjugateOrientation.w * desiredOrientation.y) +
       conjugateOrientation.z * desiredOrientation.x) -
      conjugateOrientation.x * desiredOrientation.z;
    relativeOrientation.z =
      ((conjugateOrientation.z * desiredOrientation.w + conjugateOrientation.w * desiredOrientation.z) +
       conjugateOrientation.x * desiredOrientation.y) -
      conjugateOrientation.y * desiredOrientation.x;
    if (relativeOrientation.w < 0.0f) { // the shorter way round
      relativeOrientation = -relativeOrientation;
    }

    moho::math::Vector3f rotationAxis{};
    float rotationAngle = 0.0f;
    QuatToAxisAndAngle(relativeOrientation, &rotationAxis, &rotationAngle);
    const moho::math::Vector3f rotationError{
      rotationAxis.x * rotationAngle, rotationAxis.y * rotationAngle, rotationAxis.z * rotationAngle
    };

    const moho::math::Vector3f velocityError{
      platform::Minus(body.mVelocity.x), platform::Minus(body.mVelocity.y), platform::Minus(body.mVelocity.z)
    };

    const moho::math::Vector3f bodyLocalImpulse = surface_motion::Rotated(body.mWorldImpulse, conjugateOrientation);
    const moho::math::Vector3f dampingTerm{
      platform::Minus(body.mInvInertiaTensor.x * bodyLocalImpulse.x),
      platform::Minus(body.mInvInertiaTensor.y * bodyLocalImpulse.y),
      platform::Minus(body.mInvInertiaTensor.z * bodyLocalImpulse.z)
    };

    constexpr float kDockLiftVelocityScale = 1.25f;
    constexpr float kDockVelocityScale = 2.0f;
    float accelX;
    float accelY;
    float accelZ;
    if (docking) {
      accelY = ((velocityError.y * kDockLiftVelocityScale) + steeringForce.y) * liftGain;
      accelX = ((velocityError.x * kDockVelocityScale) + steeringForce.x) * air.KMove;
      accelZ = ((velocityError.z * kDockVelocityScale) + steeringForce.z) * air.KMove;
    } else {
      accelX = (steeringForce.x * air.KMove) + (velocityError.x * movementDamping);
      accelY = (air.KLiftDamping * velocityError.y) + (steeringForce.y * liftGain);
      accelZ = (steeringForce.z * air.KMove) + (velocityError.z * movementDamping);
    }

    const float mass = body.mMass;
    SControl control;
    control.mForce = {(accelX - gravity.x) * mass, (accelY - gravity.y) * mass, (accelZ - gravity.z) * mass};
    control.mBodyTorque = {
      (dampingTerm.x * air.KTurnDamping) + (rotationError.x * turnGain),
      (dampingTerm.y * air.KTurnDamping) + (rotationError.y * turnGain),
      (dampingTerm.z * air.KRollDamping) + (rotationError.z * rollGain)
    };
    const moho::math::Vector3f scaled{
      control.mBodyTorque.x / body.mInvInertiaTensor.x,
      control.mBodyTorque.y / body.mInvInertiaTensor.y,
      control.mBodyTorque.z / body.mInvInertiaTensor.z
    };
    control.mTorque = surface_motion::Rotated(scaled, body.mOrientation);
    return control;
  }

  /**
   * Slows an aircraft in front of higher ground, and moves `targetElevation`, the ground it keeps its height above,
   * toward the highest ahead. `highestAhead(distance)` gives that.
   */
  template <class HighestAhead>
  void FollowGround(
    const RUnitBlueprintAir& air,
    const float y,
    const float lookAheadSpeed,
    const bool landing,
    moho::math::Vector3f& desiredVelocity,
    float& targetElevation,
    const HighestAhead& highestAhead
  )
  {
    const float ahead = highestAhead(lookAheadSpeed);
    const float liftClearance = std::max(ahead - y, 0.0f);

    if (liftClearance > air.LiftFactor && lookAheadSpeed > 1.0f) {
      const float halfSpeed = lookAheadSpeed * 0.5f;
      const float nearer = highestAhead(halfSpeed) * 1.5f;
      const float nearerClearance = std::max(nearer - y, 0.0f);
      const float shrink = std::max(0.2f, (halfSpeed - nearerClearance) / halfSpeed);
      desiredVelocity.x *= shrink * shrink;
      desiredVelocity.z *= shrink * shrink;
    }

    float band = air.LiftFactor * 0.1f;
    if (targetElevation > ahead && !landing) {
      band *= 0.5f;
    }
    const float upperBound = std::min(targetElevation + band, ahead);
    const float lowerBound = targetElevation - band;
    targetElevation = std::max(lowerBound, upperBound);
  }

  /**
   * Slows a climbing aircraft that is still low, so that it gains height first.
   */
  inline void SlowWhileLow(
    const float newElevation,
    const float curElevation,
    const float topSpeed,
    const moho::math::Vector3f& bodyVelocity,
    moho::math::Vector3f& desiredVelocity
  ) noexcept
  {
    if (newElevation > 0.0f && curElevation < newElevation * 0.5f) {
      const float bodySpeed = moho::math::Vector3f::Length(bodyVelocity);
      if (topSpeed * surface_motion::kNearStopSpeedScale > bodySpeed) {
        const float ratio = std::min(curElevation / newElevation, 1.0f);
        desiredVelocity.x *= ratio;
        desiredVelocity.z *= ratio;
      }
    }
  }

  /**
   * The motion event of an aircraft that flies on at `groundSpeed`; `isFar`: it is not close to its goal.
   */
  [[nodiscard]] inline EUnitMotionHorzEvent HorzEventInFlight(
    const bool isFar,
    const bool alwaysTopSpeed,
    const bool fights,
    const float groundSpeed,
    const float topSpeed
  ) noexcept
  {
    constexpr auto kCruising = static_cast<EUnitMotionHorzEvent>(0);
    constexpr auto kTopSpeed = static_cast<EUnitMotionHorzEvent>(1);
    constexpr auto kStopping = static_cast<EUnitMotionHorzEvent>(2);
    constexpr auto kStopped = static_cast<EUnitMotionHorzEvent>(3);
    if (isFar || alwaysTopSpeed) {
      return groundSpeed > topSpeed * surface_motion::kNearStopSpeedScale ? kTopSpeed : kCruising;
    }
    if (fights) {
      return kCruising;
    }
    return topSpeed * kStoppingSpeedScale > groundSpeed ? kStopped : kStopping;
  }

  /**
   * The fuel left after one more tick in the air.
   */
  [[nodiscard]] inline float DrainedFuel(
    const float fuelRatio,
    const float fuelUseTime
  ) noexcept
  {
    const float drainPerTick = 1.0f / (fuelUseTime * kFuelDrainTicksPerSecond);
    return std::max(fuelRatio - drainPerTick, 0.0f);
  }
} // namespace moho::air_motion
