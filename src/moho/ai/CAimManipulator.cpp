// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/AniPoseBones.h"
#include "moho/core/PartSlab.h"
#include "moho/ai/CAimManipulator.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "legacy/math/X87Math.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/String.h"
#include "lua/LuaObject.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/Angle.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/ManipulatorLuaFunctionThunks.h"
#include "moho/task/CTaskEvent.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "scfa/core/reflection/Reflection.h"
#include "platform/NanSign.h"

namespace moho
{
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);
  moho::math::Quaternionf ConjugateQuat(const moho::math::Quaternionf& q) noexcept;
} // namespace moho

bool moho::dbg_Ballistics = false;
scfa::RType* moho::CAimManipulator::sType = nullptr;
moho::CScrLuaMetatableFactory<moho::CAimManipulator> moho::CScrLuaMetatableFactory<moho::CAimManipulator>::sInstance{};

namespace
{
  constexpr const char* kAimManipulatorLuaClassName = "CAimManipulator";

  constexpr const char* kCAimManipulatorSetFiringArcName = "SetFiringArc";
  constexpr const char* kCAimManipulatorSetFiringArcHelpText =
    "AimManipulator:SetFiringArc(minHeading, maxHeading, headingMaxSlew, minPitch, maxPitch, pitchMaxSlew)";

  constexpr const char* kCAimManipulatorSetResetPoseTimeName = "SetResetPoseTime";
  constexpr const char* kCAimManipulatorSetResetPoseTimeHelpText = "AimManipulator:SetResetPoseTime(resetTime)";

  constexpr const char* kCAimManipulatorOnTargetName = "OnTarget";
  constexpr const char* kCAimManipulatorOnTargetHelpText = "AimManipulator:OnTarget()";

  constexpr const char* kCAimManipulatorSetEnabledName = "SetEnabled";
  constexpr const char* kCAimManipulatorSetEnabledHelpText = "AimManipulator:SetEnabled(flag)";

  constexpr const char* kCAimManipulatorGetHeadingPitchName = "GetHeadingPitch";
  constexpr const char* kCAimManipulatorGetHeadingPitchHelpText = "AimManipulator:GetHeadingPitch()";

  constexpr const char* kCAimManipulatorSetHeadingPitchName = "SetHeadingPitch";
  constexpr const char* kCAimManipulatorSetHeadingPitchHelpText = "AimManipulator:SetHeadingPitch( heading, pitch )";

  constexpr const char* kCAimManipulatorSetAimHeadingOffsetName = "SetAimHeadingOffset";
  constexpr const char* kCAimManipulatorSetAimHeadingOffsetHelpText = "AimManipulator:SetAimHeadingOffset( offset )";

  constexpr float kDegreesToRadians = 0.017453292f;
  constexpr float kSlewScale = 0.1f;
  constexpr float kHalfScale = 0.5f;
  constexpr float kAngleNormalizationClamp = 3.1405928f;
  constexpr float kTrackingMotionEpsilon = 0.001f;
  constexpr float kFiringToleranceToRadians = 0.017453292f;

  constexpr std::uint8_t kTrackingModeHeading = 0x01;
  constexpr std::uint8_t kTrackingModePitch = 0x02;
  constexpr std::uint8_t kTrackingModeWorldSpace = 0x04;

  constexpr std::uint8_t kTrackingResultOutsideTolerance = 0x01;
  constexpr std::uint8_t kTrackingResultHeadingMotion = 0x02;

  constexpr float kAimVectorEpsilon = 0.001f;
  constexpr float kAimDistanceSqEpsilon = 0.000099999997f;
  constexpr float kLeadPolynomialA = 0.0076100002f;
  constexpr float kLeadPolynomialB = 0.16605f;
  constexpr float kAimVelocityScale = 10.0f;
  constexpr float kAimVelocityStepScale = 0.1f;
  constexpr float kAimGravityStepScale = 0.010000001f;
  constexpr float kInterceptIterationDeltaEpsilon = 0.1f;
  constexpr std::int32_t kInterceptIterationLimit = 10;
  constexpr const char* kInvalidMuzzleBoneWarningFormat =
    "Aim manipulator for unit %s uses a nonexistent muzzle bone!!!";

  [[nodiscard]] scfa::RType* CachedCAimManipulatorType()
  {
    scfa::RType* type = moho::CAimManipulator::sType;
    if (!type) {
      type = scfa::LookupRType(typeid(moho::CAimManipulator));
      moho::CAimManipulator::sType = type;
    }
    return type;
  }

  /**
   * Resolves and caches the reflected runtime type for `IAniManipulator` through `scfa::LookupRType`.
   */
  [[nodiscard]] scfa::RType* CachedIAniManipulatorType()
  {
    return scfa::CachedLookup<moho::IAniManipulator>(moho::IAniManipulator::sType);
  }

  [[nodiscard]] scfa::RRef NullOwnerRef() noexcept
  {
    return {};
  }

  [[nodiscard]] moho::CAniPoseBone* ResolveWatchBone(
    moho::CAimManipulator* const manipulator,
    const std::size_t watchIndex
  ) noexcept
  {
    if (manipulator->mWatchBones.begin() == nullptr) {
      return nullptr;
    }

    return moho::ResolvePoseBone(manipulator->mOwnerActor, manipulator->mWatchBones[watchIndex].mBoneIndex);
  }

  [[nodiscard]] std::string ToStdString(
    const fa::string& value
  )
  {
    const std::string_view view = value.view();
    return std::string(view.data(), view.size());
  }

  [[nodiscard]] const moho::math::Vector3f& InvalidAimVector() noexcept
  {
    // A function-local static: its first use may be on a sim worker (sim_ParallelPose).
    static const moho::math::Vector3f invalid = moho::math::Vector3f::NaN();
    return invalid;
  }

  [[nodiscard]] bool IsAimVectorValid(
    const moho::math::Vector3f& value
  ) noexcept
  {
    return moho::math::Vector3f::IsntNaN(value);
  }

  /**
   * Whether the target's motion still has to run this tick, so that aiming at it needs the one-tick velocity lead. A
   * manually ordered target is a recon blip; its creator unit is the one that moves.
   */
  [[nodiscard]] bool IsTargetStillToMoveThisTick(
    const moho::CAiTarget& target
  )
  {
    moho::Entity* entity = target.targetEntity.GetObjectPtr();
    if (entity == nullptr) {
      return false;
    }

    if (moho::ReconBlip* const blip = entity->IsReconBlip(); blip != nullptr) {
      moho::Unit* const creator = blip->GetCreator();
      if (creator == nullptr) {
        return false;
      }
      entity = creator;
    }

    return entity->mLastTickProcessed != entity->SimulationRef->mCurTick;
  }

  /**
   * The step `CheckTracking` turns one tracked angle by this tick, limited by the arc and the slew. Its own function so
   * that `CAimManipulator::IsPoseJobQuiet` predicts the heading step with the same arithmetic.
   */
  [[nodiscard]] float ComputeTrackingStep(
    const float desiredAngle,
    const float currentAngle,
    const float minAngleCenter,
    const float maxAngleHalfRange,
    const float maxAngleSlew
  )
  {
    float step = 0.0f;
    if (!(maxAngleHalfRange >= kAngleNormalizationClamp)) {
      float constrained = moho::NormalizeAngleSignedRadians(desiredAngle - minAngleCenter);
      // Two independent clamps, `max > x ? x : max` then `-max > x ? -max : x`,
      // so an unordered (NaN) angle takes `max`.
      if (!(maxAngleHalfRange > constrained)) {
        constrained = maxAngleHalfRange;
      }
      if (platform::Minus(maxAngleHalfRange) > constrained) {
        constrained = platform::Minus(maxAngleHalfRange);
      }
      step = (constrained + minAngleCenter) - currentAngle;
    } else {
      step = moho::NormalizeAngleSignedRadians(desiredAngle - currentAngle);
    }

    // `_copysign(slew, step)` is stored back over the same local, so the
    // heading-motion test reads the slew-limited step.
    if (platform::Abs(step) > maxAngleSlew) {
      step = platform::CopySign(maxAngleSlew, step);
    }
    return step;
  }

  /**
   * `{cos(h/2), 0, sin(h/2), 0}`, the turret quaternion `RotateHeadingBone` builds from the heading. Its own function
   * so that `CAimManipulator::EvaluatePoseStep` rebuilds it with the same instructions.
   */
  [[nodiscard]] moho::math::Quaternionf HeadingRotationFor(
    const float heading
  )
  {
    const float halfHeading = heading * kHalfScale;
    moho::math::Quaternionf rotation{};
    rotation.w = fa::cos(halfHeading);
    rotation.x = 0.0f;
    rotation.y = fa::sin(halfHeading);
    rotation.z = 0.0f;
    return rotation;
  }

  /**
   * `{cos(-p/2), sin(-p/2), 0, 0}`, the barrel quaternion `RotatePitchBone` builds from the pitch (as above).
   */
  [[nodiscard]] moho::math::Quaternionf PitchRotationFor(
    const float pitch
  )
  {
    const float halfPitch = (-pitch) * kHalfScale;
    moho::math::Quaternionf rotation{};
    rotation.w = fa::cos(halfPitch);
    rotation.x = fa::sin(halfPitch);
    rotation.y = 0.0f;
    rotation.z = 0.0f;
    return rotation;
  }

  [[nodiscard]] bool SameBits(
    const moho::math::Quaternionf& lhs,
    const moho::math::Quaternionf& rhs
  ) noexcept
  {
    return std::memcmp(&lhs, &rhs, sizeof(moho::math::Quaternionf)) == 0;
  }

  [[nodiscard]] bool SameBits(
    const float lhs,
    const float rhs
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(lhs) == std::bit_cast<std::uint32_t>(rhs);
  }

  [[nodiscard]] moho::math::Vector3f ComputeUnitForwardDirection(
    const moho::Unit& unit
  ) noexcept
  {
    const moho::VTransform& transform = unit.GetTransform();
    moho::math::Vector3f direction{};
    direction.y = ((transform.orient_.y * transform.orient_.z) - (transform.orient_.w * transform.orient_.x)) * 2.0f;
    direction.x = ((transform.orient_.x * transform.orient_.z) + (transform.orient_.w * transform.orient_.y)) * 2.0f;
    direction.z =
      1.0f - (((transform.orient_.x * transform.orient_.x) + (transform.orient_.y * transform.orient_.y)) * 2.0f);
    return direction;
  }

  /**
   * Predicts one intercept point for a moving target under constant projectile
   * speed using the original polynomial lead approximation lane.
   */
  moho::math::Vector3f* PredictInterceptPointConstantSpeed(
    moho::math::Vector3f* const outIntercept,
    const moho::math::Vector3f& targetPosition,
    const moho::math::Vector3f& targetVelocity,
    const float projectileSpeed,
    const moho::math::Vector3f& muzzlePosition
  )
  {
    const float velocityMagnitude = std::sqrt(
      (targetVelocity.x * targetVelocity.x) + (targetVelocity.y * targetVelocity.y) +
      (targetVelocity.z * targetVelocity.z)
    );
    if (velocityMagnitude < kAimVectorEpsilon) {
      *outIntercept = targetPosition;
      return outIntercept;
    }

    const float distanceX = muzzlePosition.x - targetPosition.x;
    const float distanceY = muzzlePosition.y - targetPosition.y;
    const float distanceZ = muzzlePosition.z - targetPosition.z;
    const float distanceToMuzzle =
      std::sqrt(((distanceY * distanceY) + (distanceZ * distanceZ)) + (distanceX * distanceX));
    if ((distanceToMuzzle * distanceToMuzzle) < kAimDistanceSqEpsilon) {
      *outIntercept = targetPosition;
      return outIntercept;
    }

    const float invDistance = 1.0f / distanceToMuzzle;
    const float invVelocity = 1.0f / velocityMagnitude;
    const moho::math::Vector3f normalizedDistance{
      distanceX * invDistance, distanceY * invDistance, distanceZ * invDistance
    };
    const moho::math::Vector3f normalizedVelocity{
      targetVelocity.x * invVelocity,
      targetVelocity.y * invVelocity,
      targetVelocity.z * invVelocity,
    };

    // Half pi (the pi float times 0.5) minus the cosine, summed as (z +
    // x) + y -- the first-order arccos of the angle between the target's
    // heading and the line back to the muzzle.
    const float alignment = moho::kHalfPi -
      (((normalizedVelocity.z * normalizedDistance.z) + (normalizedVelocity.x * normalizedDistance.x)) +
       (normalizedVelocity.y * normalizedDistance.y));
    const float speedDelta = (velocityMagnitude * velocityMagnitude) - (projectileSpeed * projectileSpeed);
    if ((speedDelta * speedDelta) < kAimDistanceSqEpsilon) {
      *outIntercept = targetPosition;
      return outIntercept;
    }

    const float alignmentSq = alignment * alignment;
    const float interceptTerm = ((((alignmentSq * kLeadPolynomialA) - kLeadPolynomialB) * alignmentSq) + 1.0f) *
      alignment * distanceToMuzzle * velocityMagnitude;
    const float discriminant = (interceptTerm * interceptTerm) - ((speedDelta * distanceToMuzzle) * distanceToMuzzle);
    if (discriminant < 0.0f) {
      *outIntercept = targetPosition;
      return outIntercept;
    }

    const float timeToIntercept = (interceptTerm - std::sqrt(discriminant)) / speedDelta;
    outIntercept->x = targetPosition.x + (targetVelocity.x * timeToIntercept);
    outIntercept->y = targetPosition.y + (targetVelocity.y * timeToIntercept);
    outIntercept->z = targetPosition.z + (targetVelocity.z * timeToIntercept);
    return outIntercept;
  }

  /**
   * Iteratively predicts one intercept point in horizontal plane using muzzle
   * forward projected speed and target velocity lanes.
   */
  moho::math::Vector3f* PredictInterceptPointFromForwardVelocity(
    moho::math::Vector3f* const outIntercept,
    const moho::math::Quaternionf& muzzleOrientation,
    const float projectileSpeed,
    const moho::math::Vector3f& targetPosition,
    const moho::math::Vector3f& targetVelocity,
    const moho::math::Vector3f& muzzlePosition
  )
  {
    const float forwardProjection =
      (muzzleOrientation.w * muzzleOrientation.y) + (muzzleOrientation.x * muzzleOrientation.z);
    const float horizontalProjection =
      1.0f - (((muzzleOrientation.x * muzzleOrientation.x) + (muzzleOrientation.y * muzzleOrientation.y)) * 2.0f);
    const float horizontalSpeed =
      std::sqrt(
        ((forwardProjection * 2.0f) * (forwardProjection * 2.0f)) + (horizontalProjection * horizontalProjection)
      ) *
      projectileSpeed;
    // `fcomi; jbe`: anything but an ordered `speed > 0.001` (including NaN)
    // returns the target unchanged.
    if (!(horizontalSpeed > kAimVectorEpsilon)) {
      *outIntercept = targetPosition;
      return outIntercept;
    }

    const float invHorizontalSpeed = 1.0f / horizontalSpeed;
    float interceptTime = std::sqrt(
                            ((muzzlePosition.x - targetPosition.x) * (muzzlePosition.x - targetPosition.x)) +
                            ((muzzlePosition.z - targetPosition.z) * (muzzlePosition.z - targetPosition.z))
                          ) *
      invHorizontalSpeed;

    for (std::int32_t iteration = 0; iteration < kInterceptIterationLimit; ++iteration) {
      const float previousTime = interceptTime;
      const float predictedX = targetPosition.x + (targetVelocity.x * interceptTime);
      const float predictedZ = targetPosition.z + (targetVelocity.z * interceptTime);
      interceptTime = std::sqrt(
                        ((muzzlePosition.x - predictedX) * (muzzlePosition.x - predictedX)) +
                        ((muzzlePosition.z - predictedZ) * (muzzlePosition.z - predictedZ))
                      ) *
        invHorizontalSpeed;
      // `|delta| > 0.1`; a NaN delta stops the refinement.
      if (!(platform::Abs(interceptTime - previousTime) > kInterceptIterationDeltaEpsilon)) {
        break;
      }
    }

    outIntercept->x = targetPosition.x + (targetVelocity.x * interceptTime);
    outIntercept->y = targetPosition.y + (targetVelocity.y * interceptTime);
    outIntercept->z = targetPosition.z + (targetVelocity.z * interceptTime);
    return outIntercept;
  }

  /**
   * Solves high/low ballistic firing angles from start/end points, gravity,
   * and muzzle velocity.
   */
  [[nodiscard]] bool CalculateFiringPitch(
    float* const highArc,
    const moho::math::Vector3f& muzzlePosition,
    const moho::math::Vector3f& targetPosition,
    const moho::SPhysConstants& physConstants,
    const float muzzleVelocity,
    float* const lowArc
  )
  {
    const float dz = targetPosition.z - muzzlePosition.z;
    const float horizontalDistance =
      std::sqrt((dz * dz) + ((targetPosition.x - muzzlePosition.x) * (targetPosition.x - muzzlePosition.x)));
    const float pitchScalar = platform::Minus((horizontalDistance * horizontalDistance) * physConstants.mGravity.y) /
      ((muzzleVelocity * muzzleVelocity) * 2.0f);
    const float negDistance = platform::Minus(horizontalDistance);
    const float discriminant =
      (negDistance * negDistance) - ((((targetPosition.y - muzzlePosition.y) + pitchScalar) * pitchScalar) * 4.0f);
    if (discriminant < 0.0f) {
      return false;
    }

    const float discriminantRoot = std::sqrt(discriminant);
    const float denominator = pitchScalar * 2.0f;
    // `fld1; fpatan; fchs`.
    if (highArc != nullptr) {
      *highArc = -fa::atan2((discriminantRoot - negDistance) / denominator, 1.0f);
    }
    if (lowArc != nullptr) {
      *lowArc = -fa::atan2(((-negDistance) - discriminantRoot) / denominator, 1.0f);
    }

    return true;
  }

  /**
   * Builds one normalized firing direction vector from start/end points and selected ballistic pitch. DETERMINISM NOTE
   * -- the trig in this file's sim paths goes through the `fa::` x87 helpers.
   */
  moho::math::Vector3f* CalculateFiringDirection(
    moho::math::Vector3f* const outDirection,
    const moho::math::Vector3f& from,
    const moho::math::Vector3f& to,
    const float pitch
  )
  {
    outDirection->x = from.x - to.x;
    outDirection->z = from.z - to.z;
    outDirection->y = 0.0f;

    // func_VecSetLengthS with `cos(pitch)` as the length, so the scale
    // `cos / sqrt(lenSq)` and the lane products stay on the x87 stack
    // (VecSetLength skips a non-positive length, leaving the delta as is).
    (void)moho::VecSetLength(outDirection, fa::cos(pitch));

    outDirection->y = -fa::sin(pitch);
    return outDirection;
  }
} // namespace

/**
 * Initializes weak owner links, label/runtime defaults, tracking state, and
 * identity quaternions for both watched aim bones.
 */
moho::CAimManipulator::CAimManipulator()
{
  this->mLabel.clear();
  this->mUnitWepBlueprint = nullptr;
  this->mProjBlueprint = nullptr;
  this->mEnabled = false;
  this->mMuzzleBone = 0;
  this->mIsTracking = false;
  this->mOnTarget = false;
  this->mSteepWatchBone = false;
  this->mResetPoseTime = 0;
  this->mResetTime = 0;
  this->mHeading = 0.0f;
  this->mPitch = 0.0f;
  this->mMinHeading = 0.0f;
  this->mMaxHeading = 0.0f;
  this->mHeadingMaxSlew = 0.0f;
  this->mMinPitch = 0.0f;
  this->mMaxPitch = 0.0f;
  this->mPitchMaxSlew = 0.0f;

  this->mHeadingRot.w = 1.0f;
  this->mHeadingRot.x = 0.0f;
  this->mHeadingRot.y = 0.0f;
  this->mHeadingRot.z = 0.0f;

  this->mPitchRot.w = 1.0f;
  this->mPitchRot.x = 0.0f;
  this->mPitchRot.y = 0.0f;
  this->mPitchRot.z = 0.0f;

  this->mHeadingOffset = 0.0f;
}

/**
 * Builds one aim manipulator bound to `{weapon, sim}`: constructs the `IAniManipulator` base on the weapon owner's
 * actor, head-inserts intrusive weak links to the owning unit and weapon, seeds label/arc/tracking/quaternion defaults.
 */
moho::CAimManipulator::CAimManipulator(
  UnitWeapon* const weapon,
  Sim* const sim,
  const char* const label,
  const std::uint32_t boneA,
  const std::int32_t boneB,
  const std::int32_t boneMuzzle
)
  : IAniManipulator(sim, weapon->mUnit->AniActor, 0)
  , mUnit(weapon->mUnit)
  , mWeapon(weapon)
{
  Unit* const ownerUnit = weapon->mUnit;

  // Label.
  (void)new (static_cast<void*>(&this->mLabel)) fa::string(label, std::strlen(label));

  // Field defaults (firing arc, tracking state, identity bone quaternions).
  this->mMaxHeading = 3.1415927f;
  this->mHeadingMaxSlew = 0.062831849f;
  this->mMinPitch = 15.0f;
  this->mMaxPitch = 30.0f;
  this->mPitchMaxSlew = 0.061086524f;
  this->mUnitWepBlueprint = weapon->mWeaponBlueprint;
  this->mProjBlueprint = nullptr;
  this->mEnabled = true;
  this->mHeading = 0.0f;
  this->mPitch = 0.0f;
  this->mIsTracking = false;
  this->mMinHeading = 0.0f;
  this->mOnTarget = false;
  this->mSteepWatchBone = false;
  this->mResetPoseTime = 0;
  this->mResetTime = 0;
  this->mHeadingRot.w = 1.0f;
  this->mHeadingRot.x = 0.0f;
  this->mHeadingRot.y = 0.0f;
  this->mHeadingRot.z = 0.0f;
  this->mPitchRot.w = 1.0f;
  this->mPitchRot.x = 0.0f;
  this->mPitchRot.y = 0.0f;
  this->mPitchRot.z = 0.0f;
  this->mHeadingOffset = 0.0f;

  // Materialize the Lua script object through the CAimManipulator metatable
  // factory.
  {
    LuaPlus::LuaObject scriptContext3{};
    LuaPlus::LuaObject scriptContext2{};
    LuaPlus::LuaObject scriptContext1{};
    LuaPlus::LuaObject metatableObject{};
    (void)func_CreateLuaAimManipulatorObject(&metatableObject, sim != nullptr ? sim->mLuaState : nullptr);
    this->CreateLuaObject(metatableObject, scriptContext1, scriptContext2, scriptContext3);
  }

  // Resolve the projectile physics sub-blueprint from the weapon's projectile
  // blueprint.
  if (RProjectileBlueprint* const projectileBlueprint = weapon->mProjectileBlueprint; projectileBlueprint != nullptr) {
    this->mProjBlueprint = projectileBlueprint;
  }

  // Read the owner actor skeleton (RAII shared_ptr; released at scope end).
  const std::shared_ptr<const CAniSkel> skeleton = ownerUnit->AniActor->GetSkeleton();
  const CAniSkel* const skel = skeleton.get();

  // Register the two watched aim bones, then pick the muzzle bone (muzzle, then
  // barrel, then turret in priority order).
  (void)this->AddWatchBone(static_cast<int>(boneA));
  (void)this->AddWatchBone(boneB);

  std::int32_t muzzleBone = boneMuzzle;
  if (boneMuzzle < 0) {
    muzzleBone = boneB;
    if (boneB < 0) {
      muzzleBone = static_cast<std::int32_t>(boneA);
    }
  }
  this->mMuzzleBone = muzzleBone;

  // Seed the heading arc from the turret (boneA) bone local orientation quaternion.
  const SAniSkelBone* const bonesBegin = skel != nullptr ? skel->mBones.begin() : nullptr;
  if (bonesBegin != nullptr) {
    const std::size_t boneCount = static_cast<std::size_t>(skel->mBones.end() - bonesBegin);
    if (boneA < boneCount) {
      const SAniSkelBone& bone = bonesBegin[boneA];
      const moho::math::Quaternionf& ori = bone.mBoneTransform.orient_;

      const RUnitBlueprintWeapon* const weaponBlueprint = this->mUnitWepBlueprint;
      // The unrounded `fpatan` result is `faddp`ed to the rounded
      // `HeadingArcCenter * pi/180` and rounded once on the store.
      this->mMinHeading = fa::Atan2Plus(
        ((ori.w * ori.y) + (ori.x * ori.z)) * 2.0f,
        1.0f - (((ori.x * ori.x) + (ori.y * ori.y)) * 2.0f),
        weaponBlueprint->HeadingArcCenter * kDegreesToRadians
      );
      this->mMaxHeading = weaponBlueprint->HeadingArcRange * kDegreesToRadians;

      // A steep watch-bone orientation sets the flag. With the flag set and
      // both watch bones equal, Track runs its pitch pass before heading.
      if (platform::Abs(((ori.z * ori.y) - (ori.x * ori.w)) * 2.0f) > 0.70700002f) {
        this->mSteepWatchBone = true;
      }
    }
  }

  // Clear the weapon's can-fire latch, then drop the task-event signal so a
  // freshly built manipulator is not already signalled to anything waiting on
  // it.
  weapon->SetCanFire(false);
  this->EventSetSignaled(false);
}

/**
 * Returns cached reflection type for `CAimManipulator`, resolving it from
 * RTTI on first use.
 */
scfa::RType* moho::CAimManipulator::StaticGetClass()
{
  return CachedCAimManipulatorType();
}

/**
 * Returns cached reflection type for this object view.
 */
scfa::RType* moho::CAimManipulator::GetClass() const
{
  return CachedCAimManipulatorType();
}

/**
 * Builds one reflected object reference for this manipulator instance.
 */
scfa::RRef moho::CAimManipulator::GetDerivedObjectRef()
{
  return scfa::MakeDerivedRef(this, CachedCAimManipulatorType());
}

/**
 * Clears weak owner links and label storage before running
 * `IAniManipulator` base teardown.
 */
moho::CAimManipulator::~CAimManipulator()
{
  if (UnitWeapon* const weapon = this->mWeapon.GetObjectPtr(); weapon != nullptr) {
    weapon->SetCanFire(true);
  }

  // The destructor has no store to 0x4C at all.
  this->EventSetSignaled(false);

  // `mLabel` is a real member now, so the compiler emits `~fa::string` after
  // this body. Tidying it here as well would release the storage twice.
  this->mWeapon.UnlinkFromOwnerChain();
  this->mUnit.UnlinkFromOwnerChain();

  // IAniManipulator is now a real base, so its destructor runs automatically
  // via ordinary base-destructor chaining after this body returns - calling
  // it explicitly here would destroy it twice.
}

/**
 * Executes CAimManipulator teardown and conditionally frees this object when
 * `deleteFlags & 1` is set.
 */
void moho::CAimManipulator::operator_delete(
  const std::int32_t deleteFlags
)
{
  this->~CAimManipulator();
  if ((deleteFlags & 1) != 0) {
    SCFA_PART_SLAB_FREE(this);
  }
}

/**
 * `CAnimationManipulator::ManipulatorUpdate` occupies in its own vtable. Declaring this as a fresh virtual instead of
 * an override left the slot holding `IAniManipulator::ManipulatorUpdate`.
 */
bool moho::CAimManipulator::ManipulatorUpdate()
{
  Unit* const unit = this->mUnit.GetObjectPtr();
  if (unit == nullptr) {
    return false;
  }

  // Added in our engine implementation (sim_ParallelPose): inside a queued pose job, the inputs
  // copied at queue time.
  const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
  if (jobInputs != nullptr ? jobInputs->mBeingBuilt : unit->IsBeingBuilt()) {
    return false;
  }

  const bool aimsStraightOnDisable =
    this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->AimsStraightOnDisable != 0u;
  if (!this->mEnabled && !aimsStraightOnDisable) {
    return false;
  }

  UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  const bool dead = jobInputs != nullptr ? jobInputs->mDead : unit->IsDead();
  const bool stunned = jobInputs != nullptr ? jobInputs->mStunned : unit->mUnitVarDat.mStunTicks != 0;
  if (weapon == nullptr || dead || stunned) {
    this->mOnTarget = false;
    if (CAniPoseBone* const watchBone0 = ResolveWatchBone(this, 0u); watchBone0 != nullptr) {
      watchBone0->Rotate(this->mHeadingRot);
    }
    if (CAniPoseBone* const watchBone1 = ResolveWatchBone(this, 1u); watchBone1 != nullptr) {
      watchBone1->Rotate(this->mPitchRot);
    }
    this->EventSetSignaled(false);
    return false;
  }

  weapon->SetAimReachable(true);
  weapon->SetAimingAt(InvalidAimVector());

  const bool shouldTrackTarget = this->mEnabled || !aimsStraightOnDisable;
  CAiTarget* const target = &weapon->mTarget;
  // Added in our engine implementation (sim_ParallelPose): a queued aim reads the target as copied
  // at queue time, and never has a live one (IsPoseJobQuiet).
  const SPoseJobAim* const jobAim = jobInputs != nullptr ? POSE_JobAimFor(this) : nullptr;
  const bool targetSet = jobAim != nullptr ? jobAim->mTargetSet : target->targetType != EAiTargetType::AITARGET_None;
  if (targetSet && shouldTrackTarget) {
    if (jobAim != nullptr || !target->HasTarget()) {
      this->mOnTarget = false;
      RotateHeadingBone(true);
      RotatePitchBone(true);
    } else {
      if (this->mResetPoseTime <= 0) {
        std::int32_t resetTime = 1;
        if (weapon->mWeaponBlueprint != nullptr) {
          // `mulss` by 10.0f -- `frndint` bumped by one when the input is above
          // the rounded value, i.e. a float ceil -- clamped to at least one
          // tick. Not round-to-nearest.
          resetTime = fa::CeilToIntX87(weapon->mWeaponBlueprint->TargetCheckInterval * 10.0f);
          if (resetTime < 1) {
            resetTime = 1;
          }
        }
        this->mResetTime = resetTime;
      } else {
        this->mResetTime = this->mResetPoseTime;
      }

      moho::math::Vector3f aimDirection{};
      (void)Aim(&aimDirection, target);
      if (!IsAimVectorValid(aimDirection)) {
        weapon->SetAimReachable(false);
        this->mOnTarget = false;
        RotateHeadingBone(true);
        RotatePitchBone(true);
      } else {
        this->mOnTarget = Track(aimDirection, 0u);
        weapon->SetAimingAt(aimDirection);
      }
    }
  } else {
    if (this->mResetTime <= 0) {
      const moho::math::Vector3f forwardDirection{0.0f, 0.0f, 1.0f};
      (void)Track(forwardDirection, kTrackingModeWorldSpace);
    } else {
      --this->mResetTime;
      RotateHeadingBone(true);
      RotatePitchBone(true);
    }
    this->mOnTarget = false;
  }

  bool isWeaponLabelMatch = false;
  if (weapon != nullptr) {
    isWeaponLabelMatch = (_stricmp(weapon->mLabel.c_str(), this->mLabel.c_str()) == 0);
  }

  if (isWeaponLabelMatch) {
    weapon->SetCanFire(this->mOnTarget);
  }

  if (this->mOnTarget) {
    this->EventSetSignaled(true);
    return false;
  }

  this->EventSetSignaled(false);

  return false;
}

/**
 * Follows `ManipulatorUpdate`'s branches on the sim thread before the unit's pose update is queued.
 */
bool moho::CAimManipulator::IsPoseJobQuiet(
  const Unit& owner,
  bool& outTargetSet
) const
{
  outTargetSet = false;
  const Unit* const unit = this->mUnit.GetObjectPtr();
  if (unit != &owner) {
    return false;
  }
  if (unit->IsBeingBuilt()) {
    return true;
  }

  const bool aimsStraightOnDisable =
    this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->AimsStraightOnDisable != 0u;
  if (!this->mEnabled && !aimsStraightOnDisable) {
    return true;
  }

  const UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  if (weapon == nullptr || unit->IsDead() || unit->mUnitVarDat.mStunTicks != 0) {
    return true;
  }

  outTargetSet = weapon->mTarget.targetType != EAiTargetType::AITARGET_None;
  if (outTargetSet && (this->mEnabled || !aimsStraightOnDisable)) {
    return !weapon->mTarget.HasTarget();
  }
  if (this->mResetTime > 0) {
    return true;
  }

  // `Track(forward, kTrackingModeWorldSpace)`: both of its paths take the heading from watch bone 0.
  bool headingMotion = false;
  if (ResolveWatchBone(const_cast<CAimManipulator*>(this), 0u) != nullptr) {
    // atan2(+0, 1) is +0; adding it keeps the sum's rules for a negative zero and a NaN.
    const float desiredAngle = this->mHeadingOffset + 0.0f;
    const float step =
      ComputeTrackingStep(desiredAngle, this->mHeading, this->mMinHeading, this->mMaxHeading, this->mHeadingMaxSlew);
    headingMotion = platform::Abs(step) > kTrackingMotionEpsilon;
  }
  return headingMotion == this->mIsTracking;
}

bool moho::CAimManipulator::IsPoseJobAtRest(
  const Unit& owner
) const
{
  if (this->mUnit.GetObjectPtr() != &owner || this->mIsTracking || this->mResetTime > 0) {
    return false;
  }
  const UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  if (weapon != nullptr && weapon->mTarget.targetType != EAiTargetType::AITARGET_None) {
    return false;
  }
  const float step = ComputeTrackingStep(
    this->mHeadingOffset + 0.0f, this->mHeading, this->mMinHeading, this->mMaxHeading, this->mHeadingMaxSlew
  );
  return platform::Abs(step) <= kTrackingMotionEpsilon;
}

/**
 * Follows `ManipulatorUpdate`'s branches without writing anything. Returns what the update writes into the pose:
 * nothing (no unit, being built).
 */
std::uint8_t moho::CAimManipulator::EvaluatePoseStep(
  bool& outSteady
) const
{
  outSteady = false;
  const Unit* const unit = this->mUnit.GetObjectPtr();
  if (unit == nullptr) {
    outSteady = true;
    return kPoseWriteNone;
  }

  const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
  if (jobInputs != nullptr ? jobInputs->mBeingBuilt : unit->IsBeingBuilt()) {
    outSteady = true;
    return kPoseWriteNone;
  }

  const bool aimsStraightOnDisable =
    this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->AimsStraightOnDisable != 0u;
  if (!this->mEnabled && !aimsStraightOnDisable) {
    outSteady = true;
    return kPoseWriteNone;
  }

  const UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  const bool dead = jobInputs != nullptr ? jobInputs->mDead : unit->IsDead();
  const bool stunned = jobInputs != nullptr ? jobInputs->mStunned : unit->mUnitVarDat.mStunTicks != 0;
  if (weapon == nullptr || dead || stunned) {
    // mOnTarget = false; the two stored quaternions; EventSetSignaled(false).
    outSteady = !this->mOnTarget && !this->mTriggered;
    return kPoseWriteHeadingPitch;
  }

  // SetAimReachable(true), SetAimingAt(invalid) on every path below; the can-fire latch gets mOnTarget, false
  // on the paths taken here, when the labels match (a set latch counts as a change without comparing them).
  const moho::math::Vector3f& invalid = InvalidAimVector();
  const bool weaponSteady = weapon->mAimReachable == 1u &&
    std::memcmp(&weapon->mAimingAt, &invalid, sizeof(moho::math::Vector3f)) == 0 && weapon->mCanFire == 0u;
  const bool selfSteady = weaponSteady && !this->mOnTarget && !this->mTriggered;

  const bool shouldTrackTarget = this->mEnabled || !aimsStraightOnDisable;
  const SPoseJobAim* const jobAim = jobInputs != nullptr ? POSE_JobAimFor(this) : nullptr;
  const bool targetSet =
    jobAim != nullptr ? jobAim->mTargetSet : weapon->mTarget.targetType != EAiTargetType::AITARGET_None;
  if (targetSet && shouldTrackTarget) {
    if (jobAim != nullptr || !weapon->mTarget.HasTarget()) {
      outSteady = selfSteady && RotationsMatchAngles();
      return kPoseWriteHeadingPitch;
    }
    return kPoseWriteUnknown;
  }

  if (this->mResetTime > 0) {
    return kPoseWriteHeadingPitch; // the countdown changes
  }

  const moho::math::Vector3f forwardDirection{0.0f, 0.0f, 1.0f};
  bool shared = false;
  const bool trackSteady = TrackWouldHold(forwardDirection, kTrackingModeWorldSpace, shared);
  outSteady = selfSteady && trackSteady;
  return shared ? kPoseWritePitchHeading : kPoseWriteHeadingPitch;
}

/**
 * Added in our engine implementation (sim_PoseKindFast): the branches of `EvaluatePoseStep` that decide its result,
 * without the tests that only decide `outSteady` (the tracking step of `TrackWouldHold`, the rotation rebuilds).
 */
std::uint8_t moho::CAimManipulator::PoseWriteKind() const
{
  const Unit* const unit = this->mUnit.GetObjectPtr();
  if (unit == nullptr) {
    return kPoseWriteNone;
  }

  const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
  if (jobInputs != nullptr ? jobInputs->mBeingBuilt : unit->IsBeingBuilt()) {
    return kPoseWriteNone;
  }

  const bool aimsStraightOnDisable =
    this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->AimsStraightOnDisable != 0u;
  if (!this->mEnabled && !aimsStraightOnDisable) {
    return kPoseWriteNone;
  }

  const UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  const bool dead = jobInputs != nullptr ? jobInputs->mDead : unit->IsDead();
  const bool stunned = jobInputs != nullptr ? jobInputs->mStunned : unit->mUnitVarDat.mStunTicks != 0;
  if (weapon == nullptr || dead || stunned) {
    return kPoseWriteHeadingPitch;
  }

  const bool shouldTrackTarget = this->mEnabled || !aimsStraightOnDisable;
  const SPoseJobAim* const jobAim = jobInputs != nullptr ? POSE_JobAimFor(this) : nullptr;
  const bool targetSet =
    jobAim != nullptr ? jobAim->mTargetSet : weapon->mTarget.targetType != EAiTargetType::AITARGET_None;
  if (targetSet && shouldTrackTarget) {
    if (jobAim != nullptr || !weapon->mTarget.HasTarget()) {
      return kPoseWriteHeadingPitch;
    }
    return kPoseWriteUnknown;
  }

  if (this->mResetTime > 0) {
    return kPoseWriteHeadingPitch;
  }

  const bool shared = this->mWatchBones.begin() != nullptr &&
    this->mWatchBones[1].mBoneIndex == this->mWatchBones[0].mBoneIndex && this->mSteepWatchBone;
  return shared ? kPoseWritePitchHeading : kPoseWriteHeadingPitch;
}

/**
 * Added in our engine implementation (sim_PoseSteadySkip): `RotateHeadingBone(true)` and `RotatePitchBone(true)` would
 * store the quaternions they hold now (each only when its watch bone resolves, as there).
 */
bool moho::CAimManipulator::RotationsMatchAngles() const
{
  auto* const self = const_cast<CAimManipulator*>(this);
  if (ResolveWatchBone(self, 0u) != nullptr && !SameBits(HeadingRotationFor(this->mHeading), this->mHeadingRot)) {
    return false;
  }
  return ResolveWatchBone(self, 1u) == nullptr || SameBits(PitchRotationFor(this->mPitch), this->mPitchRot);
}

/**
 * Added in our engine implementation (sim_PoseSteadySkip): `Track(targetDirection, trackingModeFlags)` would leave the
 * angles, the quaternions and mIsTracking as they are; `outShared` is its shared-bone branch.
 */
bool moho::CAimManipulator::TrackWouldHold(
  const moho::math::Vector3f& targetDirection,
  const std::uint8_t trackingModeFlags,
  bool& outShared
) const
{
  outShared = false;
  if ((trackingModeFlags & kTrackingModeWorldSpace) == 0u || this->mWeapon.GetObjectPtr() == nullptr) {
    return false;
  }

  auto* const self = const_cast<CAimManipulator*>(this);
  bool headingMotion = false;
  const bool useSharedBoneTracking = this->mWatchBones.begin() != nullptr &&
    this->mWatchBones[1].mBoneIndex == this->mWatchBones[0].mBoneIndex && this->mSteepWatchBone;
  outShared = useSharedBoneTracking;

  const auto holds = [&](const CAniPoseBone* const bone, const std::uint8_t mode) {
    const bool heading = (mode & kTrackingModeHeading) != 0u;
    const STrackedAngle tracked = heading ? ComputeTrackedAngle(
                                              targetDirection,
                                              bone,
                                              this->mMinHeading,
                                              this->mMaxHeading,
                                              this->mHeadingMaxSlew,
                                              static_cast<std::uint8_t>(trackingModeFlags | mode)
                                            )
                                          : ComputeTrackedAngle(
                                              targetDirection,
                                              bone,
                                              this->mMinPitch,
                                              this->mMaxPitch,
                                              this->mPitchMaxSlew,
                                              static_cast<std::uint8_t>(trackingModeFlags | mode)
                                            );
    if (heading && platform::Abs(tracked.mStep) > kTrackingMotionEpsilon) {
      headingMotion = true;
    }
    return SameBits(tracked.mNext, heading ? this->mHeading : this->mPitch);
  };

  if (useSharedBoneTracking) {
    if (const CAniPoseBone* const sharedBone = ResolveWatchBone(self, 0u); sharedBone != nullptr) {
      if (!holds(sharedBone, kTrackingModePitch) || !holds(sharedBone, kTrackingModeHeading)) {
        return false;
      }
    }
  } else {
    if (const CAniPoseBone* const headingBone = ResolveWatchBone(self, 0u); headingBone != nullptr) {
      if (!holds(headingBone, kTrackingModeHeading)) {
        return false;
      }
    }
    if (const CAniPoseBone* const pitchBone = ResolveWatchBone(self, 1u); pitchBone != nullptr) {
      if (!holds(pitchBone, kTrackingModePitch)) {
        return false;
      }
    }
  }

  // The angles hold, so RotateHeadingBone(true) / RotatePitchBone(true) after each check rebuild the quaternions
  // from the angles they hold now.
  return headingMotion == this->mIsTracking && RotationsMatchAngles();
}

/**
 * Computes one muzzle-relative aiming direction for the current target using
 * lead prediction and optional ballistic correction paths.
 */
moho::math::Vector3f* moho::CAimManipulator::Aim(
  moho::math::Vector3f* const outDirection,
  CAiTarget* const target
)
{
  UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  RUnitBlueprintWeapon* const weaponBlueprint = (weapon != nullptr) ? weapon->mWeaponBlueprint : nullptr;

  moho::math::Vector3f aimDirection = InvalidAimVector();

  CAniPoseBone* muzzleBone = nullptr;
  if (this->mOwnerActor != nullptr && this->mOwnerActor->mPriorPose.get() != nullptr) {
    CAniPose* const priorPose = this->mOwnerActor->mPriorPose.get();
    CAniPoseBone* const boneBegin = priorPose->mBones.begin();
    CAniPoseBone* const boneEnd = priorPose->mBones.end();
    if (boneBegin != nullptr && boneEnd != nullptr && boneBegin < boneEnd && this->mMuzzleBone >= 0) {
      const std::ptrdiff_t boneCount = boneEnd - boneBegin;
      if (this->mMuzzleBone < boneCount) {
        muzzleBone = &boneBegin[this->mMuzzleBone];
      }
    }
  }

  Unit* const unit = this->mUnit.GetObjectPtr();
  if (muzzleBone == nullptr) {
    const RUnitBlueprint* const unitBlueprint = (unit != nullptr) ? unit->GetBlueprint() : nullptr;
    const char* const unitBlueprintId = (unitBlueprint != nullptr) ? unitBlueprint->mBlueprintId.c_str() : "<null>";
    scfa::Warnf(kInvalidMuzzleBoneWarningFormat, unitBlueprintId);

    if (unit != nullptr) {
      aimDirection = ComputeUnitForwardDirection(*unit);
    }
    *outDirection = aimDirection;
    return outDirection;
  }

  const VTransform& muzzleTransform = muzzleBone->GetCompositeTransform();
  moho::math::Quaternionf muzzleOrientation = muzzleTransform.orient_;
  moho::math::Vector3f muzzlePosition = muzzleTransform.pos_;
  if (unit != nullptr && unit->IsMobile()) {
    // The same virtual the target velocity uses below -- so this is
    // `Unit::GetVelocity` (the
    // motion velocity for ground units), not the base position-delta
    // `Entity::GetVelocity`.
    const moho::math::Vector3f unitVelocity = unit->GetVelocity();
    muzzlePosition.x += unitVelocity.x;
    muzzlePosition.y += unitVelocity.y;
    muzzlePosition.z += unitVelocity.z;
  }

  moho::math::Vector3f targetVelocity{0.0f, 0.0f, 0.0f};
  if (target != nullptr) {
    if (Entity* const targetEntity = target->targetEntity.GetObjectPtr(); targetEntity != nullptr) {
      targetVelocity = targetEntity->GetVelocity();
    }
  }

  moho::math::Vector3f targetPosition{0.0f, 0.0f, 0.0f};
  if (target != nullptr) {
    targetPosition = target->GetTargetPosGun(false);
  }

  // FAF FA-Binary-Patches #143 (Fix weapons aim one tick ahead): the one-tick
  // velocity lead is only added while the target has not moved yet this tick.
  // A target whose motion already ran this tick (one constructed before the
  // shooter, so earlier in the entity list) is already where the lead would
  // put it, and leading it again aimed a tick ahead of it.
  moho::math::Vector3f predictedImpact = targetPosition;
  if (
    target != nullptr && (!SCFA_IsSimFixActive(EScfaSimFix::AimLeadOncePerTick) || IsTargetStillToMoveThisTick(*target))
  ) {
    predictedImpact.x += targetVelocity.x;
    predictedImpact.y += targetVelocity.y;
    predictedImpact.z += targetVelocity.z;
  }

  const float horizontalDistance = std::sqrt(
    ((muzzlePosition.x - predictedImpact.x) * (muzzlePosition.x - predictedImpact.x)) +
    ((muzzlePosition.z - predictedImpact.z) * (muzzlePosition.z - predictedImpact.z))
  );

  float projectileSpeed = 0.0f;
  if (weaponBlueprint != nullptr) {
    if (weaponBlueprint->MuzzleVelocityReduceDistance > horizontalDistance) {
      projectileSpeed =
        std::sqrt(horizontalDistance / weaponBlueprint->MuzzleVelocityReduceDistance) * weaponBlueprint->MuzzleVelocity;
    } else {
      projectileSpeed = weaponBlueprint->MuzzleVelocity;
    }
  }

  if (
    weaponBlueprint != nullptr && weaponBlueprint->LeadTarget != 0u && target != nullptr &&
    target->targetType == EAiTargetType::AITARGET_Entity
  ) {
    const moho::math::Vector3f scaledTargetVelocity{
      targetVelocity.x * kAimVelocityScale,
      targetVelocity.y * kAimVelocityScale,
      targetVelocity.z * kAimVelocityScale,
    };
    const RProjectileBlueprintPhysics* const projPhys =
      this->mProjBlueprint != nullptr ? &this->mProjBlueprint->Physics : nullptr;
    if (projPhys != nullptr && projPhys->TrackTarget != 0u) {
      (void)PredictInterceptPointConstantSpeed(
        &predictedImpact, predictedImpact, scaledTargetVelocity, projPhys->MaxSpeed, muzzlePosition
      );
    } else if (projPhys != nullptr && projPhys->UseGravity != 0u) {
      (void)PredictInterceptPointFromForwardVelocity(
        &predictedImpact, muzzleOrientation, projectileSpeed, predictedImpact, scaledTargetVelocity, muzzlePosition
      );
    } else {
      (void)PredictInterceptPointConstantSpeed(
        &predictedImpact, predictedImpact, scaledTargetVelocity, projectileSpeed, muzzlePosition
      );
    }
  }

  const RProjectileBlueprintPhysics* const projPhys =
    this->mProjBlueprint != nullptr ? &this->mProjBlueprint->Physics : nullptr;
  if (projPhys != nullptr && projPhys->TrackTarget == 0u && projPhys->UseGravity != 0u) {
    Sim* const sim = this->mOwnerSim;
    float highArc = 0.0f;
    float lowArc = 0.0f;
    if (
      sim != nullptr && sim->mPhysConstants != nullptr &&
      CalculateFiringPitch(&highArc, muzzlePosition, predictedImpact, *sim->mPhysConstants, projectileSpeed, &lowArc)
    ) {
      const float selectedArc =
        (this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->BallisticArc == RULEUBA_HighArc) ? highArc
                                                                                                         : lowArc;
      (void)CalculateFiringDirection(&aimDirection, predictedImpact, muzzlePosition, selectedArc);

      if (dbg_Ballistics && sim->CheatsEnabled()) {
        if (CDebugCanvas* const debugCanvas = sim->GetDebugCanvas(); debugCanvas != nullptr) {
          const moho::math::Quaternionf aimOrientation = COORDS_Orient(aimDirection);
          debugCanvas->AddWireCoords(muzzlePosition, aimOrientation, 2.0f);
          const moho::math::Quaternionf identityOrientation = moho::math::Quaternionf::Identity();
          debugCanvas->AddWireCoords(predictedImpact, identityOrientation, 2.0f);

          const moho::math::Vector3f gravityStep{
            sim->mPhysConstants->mGravity.x * kAimGravityStepScale,
            sim->mPhysConstants->mGravity.y * kAimGravityStepScale,
            sim->mPhysConstants->mGravity.z * kAimGravityStepScale,
          };
          const float velocityStep = projectileSpeed * kAimVelocityStepScale;
          debugCanvas->AddParabolaClosedForm(
            predictedImpact, muzzlePosition, platform::Minus(highArc), velocityStep, gravityStep.y
          );
          debugCanvas->AddParabolaClosedForm(
            predictedImpact, muzzlePosition, platform::Minus(lowArc), velocityStep, gravityStep.y
          );

          const moho::math::Vector3f steppedVelocity{
            aimDirection.x * velocityStep,
            aimDirection.y * velocityStep,
            aimDirection.z * velocityStep,
          };
          debugCanvas->AddParabolaStepped(steppedVelocity, muzzlePosition, predictedImpact, gravityStep);
        }
      }
    }
  } else {
    moho::math::Vector3f directionToTarget{
      predictedImpact.x - muzzlePosition.x,
      predictedImpact.y - muzzlePosition.y,
      predictedImpact.z - muzzlePosition.z,
    };
    // `NormalizeVectorInto` -- zero only when the length is not positive, with
    // no 1e-6 epsilon.
    (void)NormalizeVectorInto(&aimDirection, directionToTarget);
  }

  *outDirection = aimDirection;
  return outDirection;
}

moho::CScrLuaMetatableFactory<moho::CAimManipulator>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

moho::CScrLuaMetatableFactory<moho::CAimManipulator>& moho::CScrLuaMetatableFactory<moho::CAimManipulator>::Instance()
{
  return sInstance;
}

/**
 * Creates the `CAimManipulator` Lua metatable through
 * `SCR_CreateSimpleMetatable`.
 */
LuaPlus::LuaObject moho::CScrLuaMetatableFactory<moho::CAimManipulator>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorSetFiringArcL`.
 */
int moho::cfunc_CAimManipulatorSetFiringArc(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorSetFiringArcL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:SetFiringArc(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorSetFiringArc_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorSetFiringArcName,
    &moho::cfunc_CAimManipulatorSetFiringArc,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorSetFiringArcHelpText
  );
  return &binder;
}

/**
 * Reads six angle/slew values from Lua, converts to radians/runtime units,
 * and applies them through `CAimManipulator::SetFiringArc`.
 */
int moho::cfunc_CAimManipulatorSetFiringArcL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 7, kCAimManipulatorSetFiringArcHelpText);

  const LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = SCR_FromLua_CAimManipulator(manipulatorObject, state);

  CAimFiringArc radiansArc{};
  float* const radiansLanes[6] = {
    &radiansArc.mMinHeading,
    &radiansArc.mMaxHeading,
    &radiansArc.mHeadingMaxSlew,
    &radiansArc.mMinPitch,
    &radiansArc.mMaxPitch,
    &radiansArc.mPitchMaxSlew,
  };

  for (int stackIndex = 2; stackIndex <= 7; ++stackIndex) {
    const LuaPlus::LuaStackObject valueArg(state, stackIndex);
    if (lua_type(rawState, stackIndex) != LUA_TNUMBER) {
      const LuaPlus::LuaObject valueObject(valueArg);
      valueObject.TypeError("number");
    }

    *radiansLanes[stackIndex - 2] = static_cast<float>(lua_tonumber(rawState, stackIndex)) * kDegreesToRadians;
  }

  CAimFiringArc runtimeArc{};
  runtimeArc.mMinHeading = radiansArc.mMinHeading;
  runtimeArc.mMaxHeading = radiansArc.mMaxHeading;
  runtimeArc.mHeadingMaxSlew = radiansArc.mHeadingMaxSlew * kSlewScale;
  runtimeArc.mMinPitch = radiansArc.mMinPitch;
  runtimeArc.mMaxPitch = radiansArc.mMaxPitch;
  runtimeArc.mPitchMaxSlew = radiansArc.mPitchMaxSlew * kSlewScale;

  manipulator->SetFiringArc(runtimeArc);
  return 0;
}

/**
 * Stores centered heading/pitch arc lanes and corresponding half-range extents for runtime aiming. Both centres are
 * `NormalizeAngleSignedRadians` inlined (then the +-2*pi fix-up).
 */
void moho::CAimManipulator::SetFiringArc(
  const CAimFiringArc arc
)
{
  this->mMinHeading = NormalizeAngleSignedRadiansX87(fa::HalfSumX87(arc.mMinHeading, arc.mMaxHeading));
  this->mHeadingMaxSlew = arc.mHeadingMaxSlew;
  this->mMaxHeading = fa::HalfAbsDifferenceX87(arc.mMaxHeading, arc.mMinHeading);

  this->mMinPitch = NormalizeAngleSignedRadiansX87(fa::HalfSumX87(arc.mMinPitch, arc.mMaxPitch));
  this->mPitchMaxSlew = arc.mPitchMaxSlew;
  this->mMaxPitch = fa::HalfAbsDifferenceX87(arc.mMaxPitch, arc.mMinPitch);
}

/**
 * Computes one heading/pitch tracking step against one watched pose bone, clamps slew and arc lanes, and returns
 * tracking-state bit flags. Rotates via `moho::MultQuadVec`, not `moho::math::MultiplyQuaternionVector`.
 */
std::uint8_t moho::CAimManipulator::CheckTracking(
  const moho::math::Vector3f& targetDirection,
  CAniPoseBone* const watchBone,
  const float minAngleCenter,
  const float maxAngleHalfRange,
  const float maxAngleSlew,
  const float tolerance,
  const std::uint8_t trackingModeFlags
)
{
  if (watchBone == nullptr) {
    return 0u;
  }

  const STrackedAngle tracked =
    ComputeTrackedAngle(targetDirection, watchBone, minAngleCenter, maxAngleHalfRange, maxAngleSlew, trackingModeFlags);
  const float desiredAngle = tracked.mDesired;
  const float step = tracked.mStep;
  const float nextAngle = tracked.mNext;
  *((trackingModeFlags & kTrackingModeHeading) != 0u ? &this->mHeading : &this->mPitch) = nextAngle;

  std::uint8_t trackingResult = 0u;
  if ((trackingModeFlags & kTrackingModeHeading) != 0u && platform::Abs(step) > kTrackingMotionEpsilon) {
    trackingResult |= kTrackingResultHeadingMotion;
  }

  const bool skipToleranceForPitchOnly = ((trackingModeFlags & kTrackingModePitch) != 0u) &&
    this->mUnitWepBlueprint != nullptr && this->mUnitWepBlueprint->YawOnlyOnTarget != 0u;

  if (!skipToleranceForPitchOnly) {
    const float toleranceDelta = NormalizeAngleSignedRadians(nextAngle - desiredAngle);
    if (platform::Abs(toleranceDelta) > tolerance) {
      trackingResult |= kTrackingResultOutsideTolerance;
    }
  }

  return trackingResult;
}

/**
 * The angle arithmetic of `CheckTracking`, on its own and const, so that `EvaluatePoseStep` predicts
 * the step with the same instructions (engine refactor).
 */
moho::CAimManipulator::STrackedAngle moho::CAimManipulator::ComputeTrackedAngle(
  const moho::math::Vector3f& targetDirection,
  const CAniPoseBone* const watchBone,
  const float minAngleCenter,
  const float maxAngleHalfRange,
  const float maxAngleSlew,
  const std::uint8_t trackingModeFlags
) const
{
  moho::math::Vector3f transformedTarget = targetDirection;

  if ((trackingModeFlags & kTrackingModeWorldSpace) == 0u) {
    const VTransform& compositeTransform = watchBone->GetCompositeTransform();
    const moho::math::Quaternionf inverseOrientation = ConjugateQuat(compositeTransform.orient_);

    const moho::math::Vector3f sourceTarget = targetDirection;
    MultQuadVec(&transformedTarget, &sourceTarget, &inverseOrientation);
  }

  float desiredAngle = 0.0f;
  const float* currentAngleLane = nullptr;
  if ((trackingModeFlags & kTrackingModeHeading) != 0u) {
    currentAngleLane = &this->mHeading;
    // The offset is added to the unrounded `fpatan`.
    desiredAngle = fa::Atan2Plus(transformedTarget.x, transformedTarget.z, this->mHeadingOffset);
  } else {
    const float halfCenter = minAngleCenter * kHalfScale;
    // Scalar-first, so this is a rotation about X.
    moho::math::Quaternionf pitchBasis{};
    pitchBasis.w = fa::cos(halfCenter);
    pitchBasis.x = fa::sin(halfCenter);
    pitchBasis.y = 0.0f;
    pitchBasis.z = 0.0f;

    moho::math::Vector3f pitchSpaceTarget{};
    MultQuadVec(&pitchSpaceTarget, &transformedTarget, &pitchBasis);
    currentAngleLane = &this->mPitch;
    // A local `atan2(y, hypot(x, z))` re-implementation stood here and returned
    // `+asin(y/|v|)` instead, so every gun mirrored its pitch: aiming at a target
    // below the muzzle elevated the barrel by the same angle, and the shot left along
    // the reflected direction. `CBuilderArmManipulator` carried the same duplicate.
    desiredAngle = minAngleCenter - moho::COORDS_Pitch(pitchSpaceTarget);
  }

  const float currentAngle = *currentAngleLane;
  const float step = ComputeTrackingStep(desiredAngle, currentAngle, minAngleCenter, maxAngleHalfRange, maxAngleSlew);

  // `NormalizeAngleSignedRadians` inlined on the x87 sum. That sum keeps the
  // extended exponent, so it differs from this float sum only when |step +
  // current| > FLT_MAX.
  const float nextAngle = NormalizeAngleSignedRadians(step + currentAngle);
  return STrackedAngle{desiredAngle, step, nextAngle};
}

/**
 * Turns watched bone 0 -- the turret -- to the tracked heading, about the Y
 * axis.
 */
void moho::CAimManipulator::RotateHeadingBone(
  const bool recomputeFromAngle
)
{
  CAniPoseBone* const watchBone = ResolveWatchBone(this, 0u);
  if (watchBone == nullptr) {
    return;
  }

  if (recomputeFromAngle) {
    this->mHeadingRot = HeadingRotationFor(this->mHeading);
  }

  watchBone->Rotate(this->mHeadingRot);
}

/**
 * Turns watched bone 1 -- the barrel -- to the tracked pitch, about the X axis, negating `mPitch` because the bone's X
 * axis runs opposite to the sign convention the pitch lane is tracked in.
 */
void moho::CAimManipulator::RotatePitchBone(
  const bool recomputeFromAngle
)
{
  CAniPoseBone* const watchBone = ResolveWatchBone(this, 1u);
  if (watchBone == nullptr) {
    return;
  }

  if (recomputeFromAngle) {
    this->mPitchRot = PitchRotationFor(this->mPitch);
  }

  watchBone->Rotate(this->mPitchRot);
}

/**
 * Updates heading/pitch tracking lanes for one target direction and sends
 * start/stop tracking script callbacks on tracking state transitions.
 */
bool moho::CAimManipulator::Track(
  const moho::math::Vector3f& targetDirection,
  const std::uint8_t trackingModeFlags
)
{
  UnitWeapon* const weapon = this->mWeapon.GetObjectPtr();
  if (weapon == nullptr) {
    return false;
  }

  float firingTolerance = weapon->mAttributes.mFiringTolerance;
  if (firingTolerance < 0.0f && weapon->mAttributes.mBlueprint != nullptr) {
    firingTolerance = weapon->mAttributes.mBlueprint->FiringTolerance;
  }
  const float toleranceRadians = firingTolerance * kFiringToleranceToRadians;

  std::uint8_t trackingResult = 0u;
  const bool useSharedBoneTracking = this->mWatchBones.begin() != nullptr &&
    this->mWatchBones[1].mBoneIndex == this->mWatchBones[0].mBoneIndex && this->mSteepWatchBone;

  if (useSharedBoneTracking) {
    if (CAniPoseBone* const sharedBone = ResolveWatchBone(this, 0u); sharedBone != nullptr) {
      const std::uint8_t pitchResult = CheckTracking(
        targetDirection,
        sharedBone,
        this->mMinPitch,
        this->mMaxPitch,
        this->mPitchMaxSlew,
        toleranceRadians,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModePitch)
      );
      RotatePitchBone(true);

      const std::uint8_t headingResult = CheckTracking(
        targetDirection,
        sharedBone,
        this->mMinHeading,
        this->mMaxHeading,
        this->mHeadingMaxSlew,
        toleranceRadians,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModeHeading)
      );
      RotateHeadingBone(true);
      trackingResult = static_cast<std::uint8_t>(pitchResult | headingResult);
    }
  } else {
    if (CAniPoseBone* const headingBone = ResolveWatchBone(this, 0u); headingBone != nullptr) {
      trackingResult |= CheckTracking(
        targetDirection,
        headingBone,
        this->mMinHeading,
        this->mMaxHeading,
        this->mHeadingMaxSlew,
        toleranceRadians,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModeHeading)
      );
      RotateHeadingBone(true);
    }

    if (CAniPoseBone* const pitchBone = ResolveWatchBone(this, 1u); pitchBone != nullptr) {
      trackingResult |= CheckTracking(
        targetDirection,
        pitchBone,
        this->mMinPitch,
        this->mMaxPitch,
        this->mPitchMaxSlew,
        toleranceRadians,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModePitch)
      );
      RotatePitchBone(true);
    }
  }

  const bool onTarget = (trackingResult & kTrackingResultOutsideTolerance) == 0u;
  const bool shouldBeTracking = (trackingResult & kTrackingResultHeadingMotion) != 0u;
  if (shouldBeTracking != this->mIsTracking && POSE_InJob()) {
    // Added in our engine implementation (sim_ParallelPose): IsPoseJobQuiet queued this update as one
    // without a script call.
    scfa::Die("sim_ParallelPose: aim manipulator '%s' would call Lua inside a pose job", this->mLabel.c_str());
  }
  if (shouldBeTracking) {
    if (!this->mIsTracking) {
      weapon->CallString("OnStartTracking", ToStdString(this->mLabel));
      this->mIsTracking = true;
    }
  } else if (this->mIsTracking) {
    weapon->CallString("OnStopTracking", ToStdString(this->mLabel));
    this->mIsTracking = false;
  }

  return onTarget;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorSetResetPoseTimeL`.
 */
int moho::cfunc_CAimManipulatorSetResetPoseTime(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorSetResetPoseTimeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:SetResetPoseTime(resetTime)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorSetResetPoseTime_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorSetResetPoseTimeName,
    &moho::cfunc_CAimManipulatorSetResetPoseTime,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorSetResetPoseTimeHelpText
  );
  return &binder;
}

/**
 * Resolves one `CAimManipulator*` and stores reset-pose time in simulation
 * ticks (`seconds * 10`).
 */
int moho::cfunc_CAimManipulatorSetResetPoseTimeL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kCAimManipulatorSetResetPoseTimeHelpText);

  const LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = SCR_FromLua_CAimManipulator(manipulatorObject, state);

  const LuaPlus::LuaStackObject resetTimeArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    resetTimeArg.TypeError("number");
  }

  // `fmul` by the 10.0f constant under 24-bit precision control (a float
  // product), then `_ftol2` truncation. A double product truncates 0.3 * 10 to
  // 2 where the engine gets 3.
  manipulator->SetResetPoseTime(fa::TruncateToInt(static_cast<float>(lua_tonumber(rawState, 2)) * 10.0f));
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorOnTargetL`.
 */
int moho::cfunc_CAimManipulatorOnTarget(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorOnTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:OnTarget()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorOnTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorOnTargetName,
    &moho::cfunc_CAimManipulatorOnTarget,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorOnTargetHelpText
  );
  return &binder;
}

/**
 * Resolves one `CAimManipulator*` and returns its on-target flag to Lua.
 */
int moho::cfunc_CAimManipulatorOnTargetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCAimManipulatorOnTargetHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = moho::SCR_FromLua_CAimManipulator(manipObject, state);

  lua_pushboolean(rawState, manipulator->OnTarget() ? 1 : 0);
  lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorSetEnabledL`.
 */
int moho::cfunc_CAimManipulatorSetEnabled(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorSetEnabledL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:SetEnabled(flag)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorSetEnabled_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorSetEnabledName,
    &moho::cfunc_CAimManipulatorSetEnabled,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorSetEnabledHelpText
  );
  return &binder;
}

/**
 * Resolves one `CAimManipulator*`, writes enabled state, and clears the
 * on-target latch.
 */
int moho::cfunc_CAimManipulatorSetEnabledL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCAimManipulatorSetEnabledHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = moho::SCR_FromLua_CAimManipulator(manipObject, state);

  const LuaPlus::LuaStackObject enabledArg(state, 2);
  manipulator->SetEnabled(enabledArg.GetBoolean());
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorGetHeadingPitchL`.
 */
int moho::cfunc_CAimManipulatorGetHeadingPitch(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorGetHeadingPitchL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:GetHeadingPitch()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorGetHeadingPitch_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorGetHeadingPitchName,
    &moho::cfunc_CAimManipulatorGetHeadingPitch,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorGetHeadingPitchHelpText
  );
  return &binder;
}

/**
 * Resolves one `CAimManipulator*` and pushes heading/pitch to Lua.
 */
int moho::cfunc_CAimManipulatorGetHeadingPitchL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCAimManipulatorGetHeadingPitchHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = moho::SCR_FromLua_CAimManipulator(manipObject, state);

  lua_pushnumber(rawState, manipulator->GetHeading());
  lua_gettop(rawState);
  lua_pushnumber(rawState, manipulator->GetPitch());
  lua_gettop(rawState);
  return 2;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorSetHeadingPitchL`.
 */
int moho::cfunc_CAimManipulatorSetHeadingPitch(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorSetHeadingPitchL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:SetHeadingPitch(heading, pitch)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorSetHeadingPitch_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorSetHeadingPitchName,
    &moho::cfunc_CAimManipulatorSetHeadingPitch,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorSetHeadingPitchHelpText
  );
  return &binder;
}

/**
 * Validates Lua args `(self, heading, pitch)`, resolves one
 * `CAimManipulator*`, and writes heading/pitch lanes.
 */
int moho::cfunc_CAimManipulatorSetHeadingPitchL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kCAimManipulatorSetHeadingPitchHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = moho::SCR_FromLua_CAimManipulator(manipObject, state);

  const LuaPlus::LuaStackObject pitchArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    pitchArg.TypeError("number");
  }
  const float pitch = static_cast<float>(lua_tonumber(rawState, 3));

  const LuaPlus::LuaStackObject headingArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    headingArg.TypeError("number");
  }
  const float heading = static_cast<float>(lua_tonumber(rawState, 2));

  manipulator->SetHeadingPitch(heading, pitch);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAimManipulatorSetAimHeadingOffsetL`.
 */
int moho::cfunc_CAimManipulatorSetAimHeadingOffset(
  lua_State* const luaContext
)
{
  return cfunc_CAimManipulatorSetAimHeadingOffsetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAimManipulator:SetAimHeadingOffset(offset)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kCAimManipulatorSetAimHeadingOffsetName,
    &moho::cfunc_CAimManipulatorSetAimHeadingOffset,
    &CScrLuaMetatableFactory<CAimManipulator>::Instance(),
    kAimManipulatorLuaClassName,
    kCAimManipulatorSetAimHeadingOffsetHelpText
  );
  return &binder;
}

/**
 * Resolves one `CAimManipulator*` and stores heading-offset radians.
 */
int moho::cfunc_CAimManipulatorSetAimHeadingOffsetL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kCAimManipulatorSetAimHeadingOffsetHelpText);

  const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
  CAimManipulator* const manipulator = moho::SCR_FromLua_CAimManipulator(manipObject, state);

  const LuaPlus::LuaStackObject headingOffsetArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    headingOffsetArg.TypeError("number");
  }

  const float headingOffsetDegrees = static_cast<float>(lua_tonumber(rawState, 2));
  manipulator->SetAimHeadingOffset(headingOffsetDegrees);
  return 0;
}

/**
 * Loads serialized `CAimManipulator` member lanes from archive state.
 */
void moho::CAimManipulator::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (static_cast<const void*>(this) == nullptr || archive == nullptr) {
    return;
  }

  const scfa::RRef ownerRef = NullOwnerRef();

  archive->Read(CachedIAniManipulatorType(), this, ownerRef);
  archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mUnit, ownerRef);
  archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::UnitWeapon>>(), &mWeapon, ownerRef);
  archive->ReadString(&mLabel);

  archive->ReadPointer(&mUnitWepBlueprint, &ownerRef);

  const bool exact = gSimExactArchive.load(std::memory_order_relaxed);
  if (UnitWeapon* const weapon = mWeapon.GetObjectPtr(); weapon != nullptr) {
    RProjectileBlueprint* projectileBlueprint = weapon->mProjectileBlueprint;
    archive->ReadPointer(&projectileBlueprint, &ownerRef);
    if (projectileBlueprint != nullptr && !exact) {
      mProjBlueprint = projectileBlueprint;
    }
  }

  archive->ReadBool(&mEnabled);
  archive->ReadFloat(&mHeading);
  archive->ReadFloat(&mPitch);
  archive->ReadInt(&mMuzzleBone);
  archive->ReadBool(&mIsTracking);
  archive->ReadFloat(&mMinHeading);
  archive->ReadFloat(&mMaxHeading);
  archive->ReadFloat(&mHeadingMaxSlew);
  archive->ReadFloat(&mMinPitch);
  archive->ReadFloat(&mMaxPitch);
  archive->ReadFloat(&mPitchMaxSlew);
  archive->ReadBool(&mOnTarget);
  archive->ReadBool(&mSteepWatchBone);
  archive->ReadInt(&mResetPoseTime);
  archive->ReadInt(&mResetTime);
  archive->Read(scfa::RTypeOf<moho::math::Quaternionf>(), &mHeadingRot, ownerRef);
  archive->Read(scfa::RTypeOf<moho::math::Quaternionf>(), &mPitchRot, ownerRef);
  archive->ReadFloat(&mHeadingOffset);

  // Added in our engine implementation (keyframes): `MemberSerialize`'s
  // exact-mode tail.
  if (exact) {
    RProjectileBlueprint* cachedBlueprint = nullptr;
    archive->ReadPointer(&cachedBlueprint, &ownerRef);
    mProjBlueprint = cachedBlueprint;
  }
}

/**
 * Saves serialized `CAimManipulator` member lanes into archive state.
 */
void moho::CAimManipulator::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (static_cast<const void*>(this) == nullptr || archive == nullptr) {
    return;
  }

  const scfa::RRef ownerRef = NullOwnerRef();

  // Name that aliasing once here instead of casting per site.
  CAimManipulator* const self = const_cast<CAimManipulator*>(this);

  archive->Write(CachedIAniManipulatorType(), this, ownerRef);
  archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mUnit, ownerRef);
  archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::UnitWeapon>>(), &mWeapon, ownerRef);
  archive->WriteString(&self->mLabel);

  archive->WritePointer<moho::RUnitBlueprintWeapon>(mUnitWepBlueprint, scfa::TrackedPointerState::Unowned, ownerRef);

  const bool exact = gSimExactArchive.load(std::memory_order_relaxed);
  if (UnitWeapon* const weapon = mWeapon.GetObjectPtr(); weapon != nullptr) {
    RProjectileBlueprint* const projectileBlueprint = weapon->mProjectileBlueprint;
    archive->WritePointer<moho::RProjectileBlueprint>(
      projectileBlueprint, scfa::TrackedPointerState::Unowned, ownerRef
    );
    if (projectileBlueprint != nullptr && !exact) {
      self->mProjBlueprint = projectileBlueprint;
    }
  }

  archive->WriteBool(mEnabled);
  archive->WriteFloat(mHeading);
  archive->WriteFloat(mPitch);
  archive->WriteInt(mMuzzleBone);
  archive->WriteBool(mIsTracking);
  archive->WriteFloat(mMinHeading);
  archive->WriteFloat(mMaxHeading);
  archive->WriteFloat(mHeadingMaxSlew);
  archive->WriteFloat(mMinPitch);
  archive->WriteFloat(mMaxPitch);
  archive->WriteFloat(mPitchMaxSlew);
  archive->WriteBool(mOnTarget);
  archive->WriteBool(mSteepWatchBone);
  archive->WriteInt(mResetPoseTime);
  archive->WriteInt(mResetTime);
  archive->Write(scfa::RTypeOf<moho::math::Quaternionf>(), &mHeadingRot, ownerRef);
  archive->Write(scfa::RTypeOf<moho::math::Quaternionf>(), &mPitchRot, ownerRef);
  archive->WriteFloat(mHeadingOffset);

  // Added in our engine implementation (keyframes): the cached physics as it is, which may
  // be null or an older projectile blueprint than the weapon's current one.
  if (exact) {
    RProjectileBlueprint* const cachedBlueprint = mProjBlueprint;
    archive->WritePointer<moho::RProjectileBlueprint>(cachedBlueprint, scfa::TrackedPointerState::Unowned, ownerRef);
  }
}

namespace scfa
{

} // namespace scfa

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CAimManipulatorLuaFuncDefBootstrap
  {
    CAimManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CAimManipulatorSetFiringArc_LuaFuncDef();
      (void)::moho::func_CAimManipulatorSetResetPoseTime_LuaFuncDef();
      (void)::moho::func_CAimManipulatorOnTarget_LuaFuncDef();
      (void)::moho::func_CAimManipulatorSetEnabled_LuaFuncDef();
      (void)::moho::func_CAimManipulatorGetHeadingPitch_LuaFuncDef();
      (void)::moho::func_CAimManipulatorSetHeadingPitch_LuaFuncDef();
      (void)::moho::func_CAimManipulatorSetAimHeadingOffset_LuaFuncDef();
    }
  };

  const CAimManipulatorLuaFuncDefBootstrap gCAimManipulatorLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  struct CAimManipulatorSerializer : scfa::SerSaveLoadHelper<CAimManipulator>
  {};
} // namespace moho

namespace
{
  moho::CAimManipulatorSerializer gCAimManipulatorSerializer;
} // namespace
