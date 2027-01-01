// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "legacy/math/X87Math.h"
#include "moho/ai/CAiPathSpline.h"
#include "moho/entity/Coords.h"
#include "moho/entity/EntityAttributes.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/EUnitMotionEnums.h"
#include "platform/NanSign.h"

/**
 * Added in our engine implementation (sim_UnitTicksAhead): the arithmetic of a ground unit's motion step on plain
 * values. `CUnitMotion`, `Sim::DoCollisionsFor` and the split tick (`UnitTickCompute.cpp`) call the same functions, so
 * the two can't round differently. Nothing here may see a unit, the sim, the grid or Lua.
 */
namespace moho::surface_motion
{
  inline constexpr float kNearStopSpeedScale = 0.080000006f;
  inline constexpr float kSlavedArcEnterRadians = 0.017453292f;
  inline constexpr float kSlavedArcExitRadians = 0.0087266462f;
  inline constexpr float kHeadingAlignedDot = 0.99989998f;
  inline constexpr float kVelocityStopThresholdSq = 0.000001f;
  inline constexpr float kVelocityDamping = 0.80000001f;
  inline constexpr float kTickScale = 0.0099999998f;
  inline constexpr float kCollisionImpulseScale = 0.010000001f;

  [[nodiscard]] inline bool IsBinaryZero(
    const moho::math::Vector3f& value
  ) noexcept
  {
    static constexpr moho::math::Vector3f kZeroVector{};
    return std::memcmp(&value, &kZeroVector, sizeof(moho::math::Vector3f)) == 0;
  }

  [[nodiscard]] inline moho::math::Vector3f Rotated(
    const moho::math::Vector3f& vector,
    const moho::math::Quaternionf& quaternion
  ) noexcept
  {
    moho::math::Vector3f out{};
    MultQuadVec(&out, &vector, &quaternion);
    return out;
  }

  [[nodiscard]] inline bool IsSteeringAligned(
    const SteeringParams& params
  ) noexcept
  {
    float targetX = std::numeric_limits<float>::max();
    float targetZ = std::numeric_limits<float>::max();
    if (params.mDistance != 0.0f) {
      const float invDistance = 1.0f / params.mDistance;
      targetX = params.mDeltaX * invDistance;
      targetZ = params.mDeltaZ * invDistance;
    }

    const float alignment = (params.mForwardXZ.y * targetZ) + (params.mForwardXZ.x * targetX);
    // Only a dot strictly below the threshold turns, so a NaN dot counts as aligned.
    return !(kHeadingAlignedDot > alignment);
  }

  /**
   * Turns `transform` toward `destination` by at most one tick's turn; false when it already faces there.
   */
  [[nodiscard]] inline bool TurnTowardDestination(
    const RUnitBlueprintPhysics& physics,
    const float turnMult,
    VTransform& transform,
    const moho::math::Vector3f& destination,
    const bool useFacingTurnRate
  ) noexcept
  {
    const SteeringParams params = BuildSteeringParamsFromTransform(physics, turnMult, transform, destination);
    if (IsSteeringAligned(params)) {
      return false;
    }

    moho::math::Vector2f direction{};
    const float turnRate = useFacingTurnRate ? params.mTurnFacingRate : params.mTurnRate;
    (void)RotateDirectionTowardTargetLimited(
      &direction, turnRate, params.mForwardXZ.x, params.mForwardXZ.y, params.mDeltaX, params.mDeltaZ
    );
    (void)BuildHeadingQuaternionFromDirection2D(&direction, &transform.orient_);
    return true;
  }

  /**
   * `targetPosition` seen from `current`, turned by the blueprint's attack angle to the side the unit already faces.
   */
  [[nodiscard]] inline moho::math::Vector3f AtAttackAngle(
    const VTransform& current,
    const moho::math::Vector3f& targetPosition,
    const float attackAngleDegrees
  ) noexcept
  {
    const moho::math::Vector3f unitPosition = current.pos_;
    moho::math::Vector3f toTarget{
      targetPosition.x - unitPosition.x,
      targetPosition.y - unitPosition.y,
      targetPosition.z - unitPosition.z,
    };
    moho::math::Vector3f normalizedTarget{};
    (void)NormalizeVectorInto(&normalizedTarget, toTarget);

    const moho::math::Vector3f forward = moho::QuatForwardAxis(current.orient_);
    const float signedRadians = ((normalizedTarget.z * forward.x) - (forward.z * normalizedTarget.x)) > 0.0f
      ? attackAngleDegrees * kSlavedArcEnterRadians
      : attackAngleDegrees * -kSlavedArcEnterRadians;

    const moho::math::Vector3f yawAxis{0.0f, 1.0f, 0.0f};
    moho::math::Quaternionf rotation{};
    (void)EulerRollToQuat(&yawAxis, &rotation, signedRadians);
    moho::math::Vector3f rotated{};
    MultQuadVec(&rotated, &normalizedTarget, &rotation);
    return moho::math::Vector3f{
      unitPosition.x + rotated.x,
      unitPosition.y + rotated.y,
      unitPosition.z + rotated.z,
    };
  }

  /**
   * Where a unit with a body-slaved weapon wants to look: at the target while it is out of the weapon's arc (with
   * hysteresis in `turning`) or `alwaysFace`, else straight ahead.
   */
  [[nodiscard]] inline moho::math::Vector3f SlavedWeaponHeading(
    const VTransform& current,
    const moho::math::Vector3f& targetPosition,
    const float slavedArcRange,
    const bool alwaysFace,
    bool& turning
  ) noexcept
  {
    const moho::math::Vector3f unitPosition = current.pos_;
    // One call for both angles: the unit's own heading must not be rounded to a float before the difference.
    const moho::math::Quaternionf& orientation = current.orient_;
    const float headingY = ((orientation.z * orientation.x) + (orientation.w * orientation.y)) * 2.0f;
    const float headingX = 1.0f - (((orientation.y * orientation.y) + (orientation.x * orientation.x)) * 2.0f);
    const float headingDelta = NormalizeAngleSignedRadians(
      fa::Atan2Difference(targetPosition.x - unitPosition.x, targetPosition.z - unitPosition.z, headingY, headingX)
    );
    const moho::math::Vector3f forward = moho::QuatForwardAxis(current.orient_);
    const float absHeadingDelta = platform::Abs(headingDelta);

    if (turning) {
      if ((slavedArcRange * kSlavedArcExitRadians) > absHeadingDelta) {
        turning = false;
      }
    } else if (absHeadingDelta > (slavedArcRange * kSlavedArcEnterRadians)) {
      turning = true;
    }

    if (turning || alwaysFace) {
      return targetPosition;
    }
    return moho::math::Vector3f{
      unitPosition.x + forward.x,
      unitPosition.y + forward.y,
      unitPosition.z + forward.z,
    };
  }

  /**
   * CalcMoveCommon's own sum order for the at-rest test.
   */
  [[nodiscard]] inline float SpeedSqYZX(
    const moho::math::Vector3f& velocity
  ) noexcept
  {
    return ((velocity.y * velocity.y) + (velocity.z * velocity.z)) + (velocity.x * velocity.x);
  }

  /**
   * One tick of braking for a unit without a waypoint.
   */
  [[nodiscard]] inline moho::math::Vector3f BrakedVelocity(
    moho::math::Vector3f currentVelocity,
    const RUnitBlueprintPhysics& physics,
    const float accelerationMult
  ) noexcept
  {
    float brake = physics.MaxBrake;
    if (brake <= 0.0f) {
      brake = physics.MaxAcceleration;
    }
    brake *= accelerationMult * kTickScale;

    const moho::math::Vector3f dampedVelocity{
      currentVelocity.x * kVelocityDamping,
      currentVelocity.y * kVelocityDamping,
      currentVelocity.z * kVelocityDamping,
    };
    currentVelocity.x = platform::Minus(currentVelocity.x);
    currentVelocity.y = platform::Minus(currentVelocity.y);
    currentVelocity.z = platform::Minus(currentVelocity.z);
    (void)VecLimitLengthTo(&currentVelocity, brake);

    return moho::math::Vector3f{
      currentVelocity.x + dampedVelocity.x,
      currentVelocity.y + dampedVelocity.y,
      currentVelocity.z + dampedVelocity.z,
    };
  }

  /**
   * Velocity and acceleration of a step from `lastPosition` to `position`.
   */
  inline void StepVelocity(
    const moho::math::Vector3f& position,
    const moho::math::Vector3f& lastPosition,
    moho::math::Vector3f& velocity,
    moho::math::Vector3f& acceleration
  ) noexcept
  {
    const moho::math::Vector3f delta{
      position.x - lastPosition.x,
      position.y - lastPosition.y,
      position.z - lastPosition.z,
    };
    acceleration = moho::math::Vector3f{
      delta.x - velocity.x,
      delta.y - velocity.y,
      delta.z - velocity.z,
    };
    velocity = delta;
  }

  /**
   * The push back a unit gives itself when its step ends where it doesn't fit.
   */
  [[nodiscard]] inline moho::math::Vector3f BlockedStepImpulse(
    const moho::math::Vector3f& originalPosition,
    const moho::math::Vector3f& blockedPosition,
    const float topSpeed
  )
  {
    moho::math::Vector3f impulse{
      originalPosition.x - blockedPosition.x,
      0.0f,
      originalPosition.z - blockedPosition.z,
    };
    (void)VecSetLength(&impulse, topSpeed * kCollisionImpulseScale);
    return impulse;
  }

  /**
   * An impulse on a unit that isn't airborne: half the old velocity stays.
   */
  inline void BlendImpulse(
    moho::math::Vector3f& velocity,
    moho::math::Vector3f& acceleration,
    const moho::math::Vector3f& impulse
  ) noexcept
  {
    velocity.x = impulse.x + (velocity.x * 0.5f);
    velocity.y = impulse.y + (velocity.y * 0.5f);
    velocity.z = impulse.z + (velocity.z * 0.5f);

    acceleration.x = impulse.x + (acceleration.x * 0.5f);
    acceleration.y = impulse.y + (acceleration.y * 0.5f);
    acceleration.z = impulse.z + (acceleration.z * 0.5f);
  }

  /**
   * A pushed ground unit moves at no more than a fifth of its top speed.
   */
  inline void LimitPushedSpeed(
    moho::math::Vector3f& velocity,
    moho::math::Vector3f& acceleration,
    const float topSpeed
  )
  {
    constexpr float kSurfaceImpulseSpeedScale = 0.2f;
    const float maxSurfaceSpeed = topSpeed * kSurfaceImpulseSpeedScale;

    const float speed = std::sqrt((velocity.x * velocity.x) + (velocity.y * velocity.y) + (velocity.z * velocity.z));
    if (speed > maxSurfaceSpeed) {
      (void)VecSetLength(&velocity, maxSurfaceSpeed);
      acceleration = velocity;
    }
  }

  /**
   * The part of a collision push that comes from how fast the owner drives into the contact.
   */
  [[nodiscard]] inline float ApproachSpeed(
    const moho::math::Vector3f& ownerVelocity,
    const float maxSpeed
  ) noexcept
  {
    constexpr float kMaxSpeedFactor = 0.1f;
    const float ownerSpeed = std::sqrt(
      (ownerVelocity.x * ownerVelocity.x) + (ownerVelocity.y * ownerVelocity.y) + (ownerVelocity.z * ownerVelocity.z)
    );
    const float maxSpeedShare = maxSpeed * kMaxSpeedFactor;
    return (maxSpeedShare > ownerSpeed) ? ownerSpeed : maxSpeedShare;
  }

  /**
   * `max(halfMaxFootprint, penetration) + approachSpeed`, with `halfMaxFootprint = 0.5 * max(sizeX, sizeZ)`.
   */
  [[nodiscard]] inline float PushMagnitude(
    const RUnitBlueprint& ownerBlueprint,
    const float penetrationDepth,
    const float approachSpeed
  ) noexcept
  {
    constexpr float kHalfExtentScale = 0.5f;
    float maxFootprintDim = ownerBlueprint.mSizeX;
    if (ownerBlueprint.mSizeZ > maxFootprintDim) {
      maxFootprintDim = ownerBlueprint.mSizeZ;
    }
    // Written so that a NaN depth, which the shallow-contact gate lets through, survives.
    const float halfFootprint = maxFootprintDim * kHalfExtentScale;
    float pushMagnitude = penetrationDepth;
    if (halfFootprint > pushMagnitude) {
      pushMagnitude = halfFootprint;
    }
    pushMagnitude += approachSpeed;
    return pushMagnitude;
  }

  [[nodiscard]] inline moho::math::Vector3f OwnerPushImpulse(
    const moho::math::Vector3f& pushDir,
    const float pushMagnitude,
    const float ownerShare
  ) noexcept
  {
    return moho::math::Vector3f{
      (pushDir.x * pushMagnitude) * ownerShare,
      (pushDir.y * pushMagnitude) * ownerShare,
      (pushDir.z * pushMagnitude) * ownerShare,
    };
  }

  [[nodiscard]] inline moho::math::Vector3f ContactPushImpulse(
    const moho::math::Vector3f& pushDir,
    const float pushMagnitude,
    const float candidateShare
  ) noexcept
  {
    return moho::math::Vector3f{
      (platform::Minus(pushDir.x) * pushMagnitude) * candidateShare,
      (platform::Minus(pushDir.y) * pushMagnitude) * candidateShare,
      (platform::Minus(pushDir.z) * pushMagnitude) * candidateShare,
    };
  }

  /**
   * Whether a unit's motion type may stay on `layer`; a unit on a wrong layer loses health.
   */
  [[nodiscard]] inline bool IsLayerValidFor(
    const ELayer layer,
    const ERuleBPUnitMovementType motionType
  ) noexcept
  {
    switch (layer) {
    case LAYER_Land:
      return motionType == RULEUMT_Land || motionType == RULEUMT_AmphibiousFloating ||
        motionType == RULEUMT_Amphibious || motionType == RULEUMT_Biped || motionType == RULEUMT_Hover;
    case LAYER_Seabed:
      return motionType == RULEUMT_Amphibious;
    case LAYER_Sub:
      return motionType == RULEUMT_SurfacingSub;
    case LAYER_Water:
      return motionType == RULEUMT_Water || motionType == RULEUMT_AmphibiousFloating ||
        motionType == RULEUMT_SurfacingSub || motionType == RULEUMT_Hover;
    default:
      return true;
    }
  }

  /**
   * The horizontal motion event a unit's step ends with.
   */
  [[nodiscard]] inline EUnitMotionHorzEvent HorzEventAfterStep(
    const EUnitMotionHorzEvent previousEvent,
    const moho::math::Vector3f& velocity,
    const float topSpeed,
    const moho::math::Vector3f& position,
    const moho::math::Vector3f& targetPosition,
    const float moveSpeedMult,
    const float maxSpeed,
    const bool hasPendingStopWaypoint
  ) noexcept
  {
    constexpr EUnitMotionHorzEvent kCruising = static_cast<EUnitMotionHorzEvent>(0);
    constexpr EUnitMotionHorzEvent kTopSpeed = static_cast<EUnitMotionHorzEvent>(1);
    constexpr EUnitMotionHorzEvent kStopping = static_cast<EUnitMotionHorzEvent>(2);
    constexpr EUnitMotionHorzEvent kStopped = static_cast<EUnitMotionHorzEvent>(3);
    const float speed = std::sqrt(((velocity.z * velocity.z) + (velocity.y * velocity.y)) + (velocity.x * velocity.x));

    if (speed > topSpeed * kNearStopSpeedScale) {
      return kTopSpeed;
    }

    const float deltaX = targetPosition.x - position.x;
    const float deltaZ = targetPosition.z - position.z;
    const float targetDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
    const bool isNearTarget = (moveSpeedMult * maxSpeed) > targetDistance;
    if (previousEvent != kStopped && (isNearTarget || hasPendingStopWaypoint)) {
      return kStopping;
    }
    return kCruising;
  }

  /**
   * Height of a raised platform's deck over the ground at `samplePoint`, zero off its decks.
   */
  [[nodiscard]] inline float RaisedPlatformHeight(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& unitPosition,
    const moho::math::Vector3f& samplePoint
  ) noexcept
  {
    const float sampleX = samplePoint.x;
    const float sampleZ = samplePoint.z;

    for (const RUnitBlueprintRaisedPlatform& platform : physics.RaisedPlatforms) {
      const float x0 = platform.Vertex0X + unitPosition.x;
      const float x1 = platform.Vertex1X + unitPosition.x;
      const float x3 = platform.Vertex3X + unitPosition.x;

      const float z0 = platform.Vertex0Z + unitPosition.z;
      const float z2 = platform.Vertex2Z + unitPosition.z;
      const float z3 = platform.Vertex3Z + unitPosition.z;

      // Four rejections, so a NaN counts as inside.
      if (!(sampleX > x3) && !(x0 > sampleX) && !(sampleZ > z3) && !(z0 > sampleZ)) {
        const float zBlend = (sampleZ - z0) / (z2 - z0);
        const float yOnLeftEdge = ((platform.Vertex2Y - platform.Vertex0Y) * zBlend) + platform.Vertex0Y;
        const float yOnRightEdge = ((platform.Vertex3Y - platform.Vertex1Y) * zBlend) + platform.Vertex1Y;
        const float xBlend = (sampleX - x0) / (x1 - x0);
        return ((yOnRightEdge - yOnLeftEdge) * xBlend) + yOnLeftEdge;
      }
    }

    return 0.0f;
  }

  /**
   * A platform's distance as the raised-platform search compares it.
   */
  [[nodiscard]] inline float PlatformDistanceSq(
    const moho::math::Vector3f& ownerPosition,
    const moho::math::Vector3f& platformPosition
  ) noexcept
  {
    const float deltaX = ownerPosition.x - platformPosition.x;
    const float deltaY = ownerPosition.y - platformPosition.y;
    const float deltaZ = ownerPosition.z - platformPosition.z;
    return ((deltaX * deltaX) + (deltaZ * deltaZ)) + (deltaY * deltaY);
  }

  /**
   * Puts `snapped` on the ground under its four corners and gives the ground's normal. `sample(point)` is the surface
   * at a corner, `center()` the bare terrain under the middle.
   */
  template <class Sample, class Center>
  inline void FitToGround(
    const RUnitBlueprint& blueprint,
    VTransform& snapped,
    moho::math::Vector3f& surfaceNormal,
    const Sample& sample,
    const Center& center
  )
  {
    const float halfSizeX = blueprint.mSizeX * 0.5f;
    const float halfSizeZ = blueprint.mSizeZ * 0.5f;
    const float minusSizeX = platform::Minus(halfSizeX);
    const float minusSizeZ = platform::Minus(halfSizeZ);

    moho::math::Vector3f frontRight = snapped.pos_ + Rotated({halfSizeX, 0.0f, halfSizeZ}, snapped.orient_);
    moho::math::Vector3f frontLeft = snapped.pos_ + Rotated({minusSizeX, 0.0f, halfSizeZ}, snapped.orient_);
    moho::math::Vector3f backLeft = snapped.pos_ + Rotated({minusSizeX, 0.0f, minusSizeZ}, snapped.orient_);
    moho::math::Vector3f backRight = snapped.pos_ + Rotated({halfSizeX, 0.0f, minusSizeZ}, snapped.orient_);

    frontRight.y = sample(frontRight);
    frontLeft.y = sample(frontLeft);
    backLeft.y = sample(backLeft);
    backRight.y = sample(backRight);

    // A forward-order sum rounds differently and lands the rest Y one ULP off on
    // sloped ground.
    snapped.pos_.y = (((backRight.y + backLeft.y) + frontLeft.y) + frontRight.y) * 0.25f;

    if (blueprint.Physics.StandUpright != 0u) {
      surfaceNormal = {0.0f, 1.0f, 0.0f};
    } else {
      const float deltaDiagonalY0 = backRight.y - frontLeft.y;
      const float deltaDiagonalY1 = backLeft.y - frontRight.y;
      surfaceNormal.x =
        (deltaDiagonalY0 * (backLeft.z - frontRight.z)) - ((backRight.z - frontLeft.z) * deltaDiagonalY1);
      surfaceNormal.y = ((backRight.z - frontLeft.z) * (backLeft.x - frontRight.x)) -
        ((backLeft.z - frontRight.z) * (backRight.x - frontLeft.x));
      surfaceNormal.z =
        (deltaDiagonalY1 * (backRight.x - frontLeft.x)) - (deltaDiagonalY0 * (backLeft.x - frontRight.x));
    }

    if (blueprint.Physics.StandUpright != 0u || blueprint.Physics.SinkLower != 0u) {
      const float centerElevation = center();

      // The argument order decides which operand a tie or a NaN keeps.
      float minElevation = std::min(backRight.y, backLeft.y);
      minElevation = std::min(minElevation, std::min(frontLeft.y, frontRight.y));
      minElevation = std::min(centerElevation, minElevation);

      float maxElevation = std::max(backLeft.y, backRight.y);
      maxElevation = std::max(std::max(frontRight.y, frontLeft.y), maxElevation);
      maxElevation = std::max(maxElevation, centerElevation);

      snapped.pos_.y -= (maxElevation - minElevation) * 0.25f;
    }
  }

  /**
   * A hovering unit draws a new point to wobble around in every tick that is a multiple of this.
   */
  inline constexpr std::uint32_t kHoverWobbleReRollPeriodTicks = 5u;

  /**
   * How a hovering hull sways on the normal of the surface under it.
   */
  struct SHoverSway
  {
    moho::math::Vector3f mTilt; // it leans into its acceleration
    moho::math::Vector3f mWobbleOffset;
    moho::math::Vector3f mWobbleVelocity;
  };

  /**
   * Leans into the acceleration: 80 % of the last lean is kept, and the acceleration is read ten ticks ahead. The y of
   * the lean is driven to zero, so the hull pitches and rolls but never bobs.
   */
  inline void LeanIntoAcceleration(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& acceleration,
    moho::math::Vector3f& tilt
  ) noexcept
  {
    constexpr float kRetain = 0.80000001f;
    constexpr float kBlend = 0.2f;
    constexpr float kLeadTicks = 10.0f;
    const float bankPerAcceleration = physics.BankingSlope / physics.MaxAcceleration;
    const moho::math::Vector3f bankTarget{
      acceleration.x * kLeadTicks * bankPerAcceleration,
      bankPerAcceleration * 0.0f,
      acceleration.z * kLeadTicks * bankPerAcceleration
    };
    tilt.x = (tilt.x * kRetain) + (bankTarget.x * kBlend);
    tilt.y = (tilt.y * kRetain) + (bankTarget.y * kBlend);
    tilt.z = (tilt.z * kRetain) + (bankTarget.z * kBlend);
  }

  /**
   * One tick of the wobble toward `target`: acceleration and speed are limited, and a little is damped away.
   */
  inline void WobbleToward(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& target,
    moho::math::Vector3f& offset,
    moho::math::Vector3f& velocity
  ) noexcept
  {
    constexpr float kAccelFraction = 0.1f;
    constexpr float kRetain = 0.98000002f;
    moho::math::Vector3f acceleration{target.x - offset.x, target.y - offset.y, target.z - offset.z};
    (void)VecLimitLengthTo(&acceleration, physics.WobbleSpeed * kAccelFraction);

    velocity.x += acceleration.x;
    velocity.y += acceleration.y;
    velocity.z += acceleration.z;
    (void)VecLimitLengthTo(&velocity, physics.WobbleSpeed);

    offset.x = (offset.x * kRetain) + velocity.x;
    offset.y = (offset.y * kRetain) + velocity.y;
    offset.z = (offset.z * kRetain) + velocity.z;
  }

  /**
   * `normal` with the sway on it. The tilt is added first: summing the two offsets first rounds differently.
   */
  [[nodiscard]] inline moho::math::Vector3f SwayingNormal(
    const moho::math::Vector3f& normal,
    const moho::math::Vector3f& tilt,
    const moho::math::Vector3f& wobble
  ) noexcept
  {
    return {(tilt.x + normal.x) + wobble.x, (tilt.y + normal.y) + wobble.y, (tilt.z + normal.z) + wobble.z};
  }

  /**
   * How a hull on the water rolls: by recoil, and by how it dives or comes up.
   */
  struct SWaterRoll
  {
    moho::math::Vector3f mTilt;
    moho::math::Vector3f mRecoil; // how fast the tilt goes on
    moho::math::Vector3f mDive;
  };

  /**
   * Advances `roll` by one tick, with `diveTarget` what the dive part goes toward, and gives the hull's up axis.
   */
  [[nodiscard]] inline moho::math::Vector3f RollOnWater(
    const RUnitBlueprintPhysics& physics,
    const moho::math::Vector3f& diveTarget,
    SWaterRoll& roll
  ) noexcept
  {
    constexpr float kRetention = 0.75f;
    constexpr float kBlend = 0.25f;
    roll.mTilt.y = 0.0f;
    roll.mRecoil.y = 0.0f;

    const float damping = 1.0f - physics.RollDamping;
    roll.mRecoil.x *= damping;
    roll.mRecoil.y *= damping;
    roll.mRecoil.z *= damping;

    roll.mTilt.x += roll.mRecoil.x;
    roll.mTilt.y += roll.mRecoil.y;
    roll.mTilt.z += roll.mRecoil.z;

    const float stability = physics.RollStability;
    roll.mRecoil.x -= roll.mTilt.x * stability;
    roll.mRecoil.y -= roll.mTilt.y * stability;
    roll.mRecoil.z -= roll.mTilt.z * stability;

    roll.mDive.x = (diveTarget.x * kBlend) + (roll.mDive.x * kRetention);
    roll.mDive.y = (diveTarget.y * kBlend) + (roll.mDive.y * kRetention);
    roll.mDive.z = (diveTarget.z * kBlend) + (roll.mDive.z * kRetention);

    moho::math::Vector3f up{};
    up.x = roll.mDive.x + roll.mTilt.x;
    up.y = roll.mDive.y + (roll.mTilt.y + 1.0f);
    up.z = roll.mDive.z + roll.mTilt.z;
    moho::math::Vector3f::Normalize(&up);
    return up;
  }

  /**
   * The height of a hull over ground at `terrain` with the deck of a raised platform at `deck`, and how far under the
   * surface it is (`depth`, negative), which the ground may limit.
   */
  [[nodiscard]] inline float HeightInWater(
    const float terrain,
    const float deck,
    float surface,
    float& depth
  ) noexcept
  {
    constexpr float kOverGround = 0.25f;
    if (deck > terrain) {
      surface += deck - terrain;
    }

    float height = terrain + kOverGround;
    const float submerged = surface + depth;
    if (submerged > height) {
      height = submerged;
    }
    if (depth < 0.0f) {
      const float clamped = (height > surface) ? surface : height;
      depth = clamped - surface;
      return clamped;
    }
    return height;
  }

  /**
   * Turns a hovering unit on a waypoint: always, also by a fraction of a degree, unlike `TurnTowardDestination`.
   */
  inline void TurnOnWaypoint(
    const RUnitBlueprintPhysics& physics,
    const float turnMult,
    VTransform& transform,
    const CPathPoint& waypoint,
    const moho::math::Vector3f& desiredTarget
  ) noexcept
  {
    moho::math::Vector3f target = desiredTarget;
    if (IsBinaryZero(target)) {
      target = moho::math::Vector3f{
        waypoint.mPosition.x + waypoint.mDirection.x,
        waypoint.mPosition.y + waypoint.mDirection.y,
        waypoint.mPosition.z + waypoint.mDirection.z,
      };
    }
    const SteeringParams params = BuildSteeringParamsFromTransform(physics, turnMult, transform, target);
    moho::math::Vector2f direction{};
    (void)RotateDirectionTowardTargetLimited(
      &direction, params.mTurnFacingRate, params.mForwardXZ.x, params.mForwardXZ.y, params.mDeltaX, params.mDeltaZ
    );
    (void)BuildHeadingQuaternionFromDirection2D(&direction, &transform.orient_);
  }

  /**
   * The integer priority a formation slot's weight gives its unit.
   */
  [[nodiscard]] inline std::int32_t FormationPriority(
    const float weight
  ) noexcept
  {
    if (weight <= 0.0f) {
      return 1;
    }
    const std::int32_t priority = 10 * static_cast<std::int32_t>(weight);
    return priority > 1 ? priority : 1;
  }

  /**
   * How much faster or slower than its group a unit drives, by how far it is behind or ahead.
   */
  [[nodiscard]] inline float FormationSpeedScale(
    const bool canFly,
    const float distToTarget,
    const float avgDistToTarget
  ) noexcept
  {
    const float distFactor = canFly ? 1.5f : 4.0f;
    float delta = (distToTarget - avgDistToTarget) * distFactor;
    if (!(20.0f > delta)) {
      delta = 20.0f;
    }
    if (delta < -5.0f) {
      delta = -5.0f;
    }
    return (delta * 0.1f) + 1.0f;
  }

  /**
   * A unit's top speed once its formation has had its say (`formationSpeed` <= 0: none).
   */
  [[nodiscard]] inline float LimitedTopSpeed(
    float topSpeed,
    const float formationSpeed,
    const float speedScale
  ) noexcept
  {
    float clampedFormationSpeed = topSpeed;
    if (formationSpeed > 0.0f) {
      clampedFormationSpeed = (formationSpeed > topSpeed) ? topSpeed : formationSpeed;
    }

    const float scaledSpeed = speedScale * clampedFormationSpeed;
    // A NaN takes the scaled value.
    if (!(scaledSpeed > topSpeed)) {
      topSpeed = scaledSpeed;
    }
    return topSpeed;
  }
} // namespace moho::surface_motion
