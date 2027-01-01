// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/AniPoseBones.h"
#include "moho/ai/CBuilderArmManipulator.h"
#include "legacy/math/X87Math.h"

#include <cstddef>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/utils/Global.h"
#include "lua/LuaObject.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/PoseJobs.h"
#include "moho/entity/Entity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/ManipulatorLuaFunctionThunks.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/Reflection.h"
#include "platform/NanSign.h"

namespace
{
  constexpr float kHalfScale = 0.5f;
  constexpr float kQuarterScale = 0.25f;
  constexpr float kPiRadians = 3.1415927f;
  constexpr float kClampAngleLimit = 3.1405928f;
  constexpr float kHeadingMotionEpsilon = 9.999999747378752e-06f;
  constexpr float kHeadingOnTargetTolerance = 0.2617993950843811f;

  constexpr std::uint8_t kTrackingModeHeading = 0x01;
  constexpr std::uint8_t kTrackingModePitch = 0x02;
  constexpr std::uint8_t kTrackingModeWorldSpace = 0x04;
  constexpr std::uint8_t kTrackingResultOutsideTolerance = 0x01;
  constexpr std::uint8_t kTrackingResultHeadingMotion = 0x02;

  // `CBuilderArmManipulatorSerializer::Deserialize`/ `Serialize`
  // (CBuilderArmManipulatorSerializer.cpp, wired via that class's ctor --
  // independently confirmed by the 2026-08-26 ArchiveSerialization audit)
  // already call `CBuilderArmManipulator:: MemberDeserialize`/`MemberSerialize`
  // directly.

  [[nodiscard]] moho::CAniPoseBone* ResolveWatchBone(
    moho::CBuilderArmManipulator* const manipulator,
    const std::size_t watchSlot
  ) noexcept
  {
    if (manipulator->mWatchBones.begin() == nullptr) {
      return nullptr;
    }

    // Watch bones live in the pose being built this frame (CAniActor::mPose).
    moho::CAniActor* const actor = manipulator->mOwnerActor;
    return moho::ResolvePoseBone(
      actor != nullptr ? actor->mPose.get() : nullptr, manipulator->mWatchBones[watchSlot].mBoneIndex
    );
  }

  /**
   * The step `UpdateTrackingAxis` turns one tracked angle by this tick, limited by the arc and the slew. Its own
   * function so that `CBuilderArmManipulator::IsPoseJobQuiet` predicts the heading step with the same arithmetic.
   */
  [[nodiscard]] float ComputeTrackingStep(
    const float desiredAngle,
    const float currentAngle,
    const float angleCenter,
    const float angleHalfArc,
    const float maxSlew
  )
  {
    float step = 0.0f;
    if (!(angleHalfArc >= kClampAngleLimit)) {
      float constrained = moho::NormalizeAngleSignedRadians(desiredAngle - angleCenter);
      // Two independent clamps, `arc > x ? x : arc` then `-arc > x ? -arc : x`,
      // so an unordered (NaN) angle takes `arc`.
      if (!(angleHalfArc > constrained)) {
        constrained = angleHalfArc;
      }
      if (platform::Minus(angleHalfArc) > constrained) {
        constrained = platform::Minus(angleHalfArc);
      }
      step = (constrained + angleCenter) - currentAngle;
    } else {
      step = moho::NormalizeAngleSignedRadians(desiredAngle - currentAngle);
    }

    // `_copysign(slew, step)` is stored back over the same local, so the
    // heading-motion test reads the slew-limited step.
    if (platform::Abs(step) > maxSlew) {
      step = platform::CopySign(maxSlew, step);
    }
    return step;
  }
} // namespace

namespace moho
{
  /**
   * Deserializes one `CBuilderArmManipulator` lane by loading `IAniManipulator` base state, goal weak-pointer lane, and
   * all builder-arm tracking parameters.
   */
  void CBuilderArmManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<IAniManipulator*>(this), owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mGoalUnit, owner);

    archive->ReadFloat(&mHeading);
    archive->ReadFloat(&mPitch);
    archive->ReadInt(&mReferenceBoneIdx);
    archive->ReadBool(&mTrackingScriptActive);
    archive->ReadFloat(&mHeadingCenter);
    archive->ReadFloat(&mHeadingHalfArc);
    archive->ReadFloat(&mHeadingMaxSlew);
    archive->ReadFloat(&mPitchCenter);
    archive->ReadFloat(&mPitchHalfArc);
    archive->ReadFloat(&mPitchMaxSlew);
    archive->ReadBool(&mOnTarget);
  }

  /**
   * Serializes one `CBuilderArmManipulator` lane by saving IAniManipulator
   * base state, goal weak-pointer lane, and all builder-arm tracking fields.
   */
  void CBuilderArmManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(scfa::RTypeOf<moho::IAniManipulator>(), this, owner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mGoalUnit, owner);

    archive->WriteFloat(mHeading);
    archive->WriteFloat(mPitch);
    archive->WriteInt(mReferenceBoneIdx);
    archive->WriteBool(mTrackingScriptActive);
    archive->WriteFloat(mHeadingCenter);
    archive->WriteFloat(mHeadingHalfArc);
    archive->WriteFloat(mHeadingMaxSlew);
    archive->WriteFloat(mPitchCenter);
    archive->WriteFloat(mPitchHalfArc);
    archive->WriteFloat(mPitchMaxSlew);
    archive->WriteBool(mOnTarget);
  }

  /**
   * Initializes one builder-arm manipulator lane with default heading/pitch
   * tracking parameters and cleared weak-target state.
   */
  CBuilderArmManipulator::CBuilderArmManipulator()
    : IAniManipulator()
    , mGoalUnit()
    , mHeading(0.0f)
    , mPitch(0.0f)
    , mTrackingScriptActive(false)
    , mHeadingCenter(0.0f)
    , mHeadingHalfArc(kPiRadians)
    , mHeadingMaxSlew(0.06283185631036758f)
    , mPitchCenter(15.0f)
    , mPitchHalfArc(30.0f)
    , mPitchMaxSlew(0.06108652427792549f)
    , mOnTarget(false)
  {
    // Binary constructor leaves the 0x90 lane untouched.
  }

  /**
   * Builds one builder-arm aim manipulator bound to `{unit, sim}`: constructs the `IAniManipulator` base on the unit's
   * actor, head-inserts the intrusive weak goal-unit link, seeds arc/tracking defaults.
   */
  CBuilderArmManipulator::CBuilderArmManipulator(
    Unit* const unit,
    Sim* const sim,
    const std::uint32_t boneA,
    const std::int32_t boneB,
    const std::int32_t boneMuzzle
  )
    : IAniManipulator(sim, unit->AniActor, 0)
    , mGoalUnit(unit)
    , mHeading(0.0f)
    , mPitch(0.0f)
    , mTrackingScriptActive(false)
    , mHeadingCenter(0.0f)
    , mHeadingHalfArc(kPiRadians)
    , mHeadingMaxSlew(0.06283185631036758f)
    , mPitchCenter(15.0f)
    , mPitchHalfArc(30.0f)
    , mPitchMaxSlew(0.06108652427792549f)
    , mOnTarget(false)
  {
    // Materialize the Lua script object through the builder-arm metatable
    // factory.
    {
      LuaPlus::LuaObject scriptContext3{};
      LuaPlus::LuaObject scriptContext2{};
      LuaPlus::LuaObject scriptContext1{};
      LuaPlus::LuaObject metatableObject{};
      (void)func_CreateLuaBuilderArmObject(&metatableObject, sim != nullptr ? sim->mLuaState : nullptr);
      static_cast<CScriptObject*>(this)->CreateLuaObject(
        metatableObject, scriptContext1, scriptContext2, scriptContext3
      );
    }

    // Read the goal unit's actor skeleton (RAII shared_ptr; released at scope end).
    Unit* const goalUnit = mGoalUnit.GetObjectPtr();
    const std::shared_ptr<const CAniSkel> skeleton = goalUnit->AniActor->GetSkeleton();
    const CAniSkel* const skel = skeleton.get();

    // Register the two watched bones, then record the reference (muzzle) bone:
    // muzzle, then boneB, then boneA in priority order.
    AddWatchBone(static_cast<int>(boneA));
    AddWatchBone(boneB);

    std::int32_t referenceBone = boneMuzzle;
    if (boneMuzzle < 0) {
      referenceBone = boneB;
      if (boneB < 0) {
        referenceBone = static_cast<std::int32_t>(boneA);
      }
    }
    mReferenceBoneIdx = referenceBone;

    // Seed the heading center from the watched (boneA) bone local orientation.
    const SAniSkelBone* const bonesBegin = skel != nullptr ? skel->mBones.begin() : nullptr;
    if (bonesBegin != nullptr) {
      const std::size_t boneCount = static_cast<std::size_t>(skel->mBones.end() - bonesBegin);
      if (boneA < boneCount) {
        const moho::math::Quaternionf& ori = bonesBegin[boneA].mBoneTransform.orient_;
        mHeadingCenter =
          fa::atan2(((ori.w * ori.y) + (ori.x * ori.z)) * 2.0f, 1.0f - (((ori.x * ori.x) + (ori.y * ori.y)) * 2.0f));
      }
    }

    // Clear the unit builder's on-target latch (IAiBuilder vtable slot 17).
    if (Unit* const targetUnit = mGoalUnit.GetObjectPtr(); targetUnit != nullptr && targetUnit->AiBuilder != nullptr) {
      targetUnit->AiBuilder->BuilderSetOnTarget(false);
    }
  }

  /**
   * Runs weak-target lane teardown and forwards destruction into
   * `IAniManipulator`.
   */
  CBuilderArmManipulator::~CBuilderArmManipulator() = default;

  /**
   * Stores heading/pitch aim-center, half-arc, and max-slew lanes from radians-domain Lua callback payload. Both
   * centres are `NormalizeAngleSignedRadians` inlined (then the +-2*pi fix-up).
   */
  void CBuilderArmManipulator::SetAimingArc(
    const float minHeading,
    const float maxHeading,
    const float headingMaxSlew,
    const float minPitch,
    const float maxPitch,
    const float pitchMaxSlew
  )
  {
    mHeadingCenter = NormalizeAngleSignedRadiansX87(fa::HalfSumX87(minHeading, maxHeading));
    mHeadingMaxSlew = headingMaxSlew;
    mHeadingHalfArc = fa::HalfAbsDifferenceX87(maxHeading, minHeading);

    mPitchCenter = NormalizeAngleSignedRadiansX87(fa::HalfSumX87(minPitch, maxPitch));
    mPitchMaxSlew = pitchMaxSlew;
    mPitchHalfArc = fa::HalfAbsDifferenceX87(maxPitch, minPitch);
  }

  /**
   * Builds normalized direction from configured reference bone position to
   * builder aim target.
   */
  moho::math::Vector3f* CBuilderArmManipulator::ComputeDirectionToReferenceBone(
    moho::math::Vector3f* const outDirection,
    const moho::math::Vector3f& targetPoint
  ) const
  {
    // Reading the fresh `mPose` aimed the arm from where the unit is this tick,
    // one tick ahead of the engine, and shifted when a builder first reports
    // on-target (replay 26935800 beat 516).
    const CAniPoseBone* const referenceBone =
      moho::ResolvePoseBone(mOwnerActor != nullptr ? mOwnerActor->mPriorPose.get() : nullptr, mReferenceBoneIdx);
    if (referenceBone == nullptr) {
      outDirection->x = 0.0f;
      outDirection->y = 0.0f;
      outDirection->z = 0.0f;
      return outDirection;
    }

    const VTransform& compositeTransform = referenceBone->GetCompositeTransform();
    const float deltaX = targetPoint.x - compositeTransform.pos_.x;
    const float deltaY = targetPoint.y - compositeTransform.pos_.y;
    const float deltaZ = targetPoint.z - compositeTransform.pos_.z;

    const float length = std::sqrt(((deltaZ * deltaZ) + (deltaX * deltaX)) + (deltaY * deltaY));
    // `fcomip; jbe`: only an ordered positive length normalizes.
    if (!(length > 0.0f)) {
      outDirection->x = 0.0f;
      outDirection->y = 0.0f;
      outDirection->z = 0.0f;
      return outDirection;
    }

    const float inverseLength = 1.0f / length;
    outDirection->x = deltaX * inverseLength;
    outDirection->y = deltaY * inverseLength;
    outDirection->z = deltaZ * inverseLength;
    return outDirection;
  }

  /**
   * Updates one heading/pitch tracking lane against one watched bone and returns tracking-state bits
   * (`outside-tolerance`, `heading-moving`).
   */
  std::uint8_t CBuilderArmManipulator::UpdateTrackingAxis(
    const moho::math::Vector3f& targetDirection,
    CAniPoseBone* const watchBone,
    const float angleCenter,
    const float angleHalfArc,
    const float maxSlew,
    const std::uint8_t trackingModeFlags
  )
  {
    const STrackAxisStep stepped =
      NextTrackingAxisStep(targetDirection, watchBone, angleCenter, angleHalfArc, maxSlew, trackingModeFlags);
    if ((trackingModeFlags & kTrackingModeHeading) != 0u) {
      mHeading = stepped.mNext;
    } else {
      mPitch = stepped.mNext;
    }
    return stepped.mResult;
  }

  /**
   * Its own function (engine refactor) so that `EvaluatePoseStep` predicts the step with the same
   * instructions.
   */
  CBuilderArmManipulator::STrackAxisStep CBuilderArmManipulator::NextTrackingAxisStep(
    const moho::math::Vector3f& targetDirection,
    const CAniPoseBone* const watchBone,
    const float angleCenter,
    const float angleHalfArc,
    const float maxSlew,
    const std::uint8_t trackingModeFlags
  ) const
  {
    // No null test on `watchBone` here: both call sites in `TrackAimDirection`
    // skip the call for a missing bone.
    moho::math::Vector3f transformedTarget = targetDirection;
    if ((trackingModeFlags & kTrackingModeWorldSpace) == 0u) {
      const VTransform& compositeTransform = watchBone->GetCompositeTransform();
      // Scalar-first conjugate: keep `.w`, negate `.x/.y/.z`. Every conjugate
      // decoded in this binary copies lane 0 verbatim and negates lanes 1-3.
      moho::math::Quaternionf inverseOrientation{};
      inverseOrientation.w = compositeTransform.orient_.w;
      inverseOrientation.x = platform::Minus(compositeTransform.orient_.x);
      inverseOrientation.y = platform::Minus(compositeTransform.orient_.y);
      inverseOrientation.z = platform::Minus(compositeTransform.orient_.z);
      MultQuadVec(&transformedTarget, &targetDirection, &inverseOrientation);
    }

    float desiredAngle = 0.0f;
    const float* currentAngleLane = nullptr;
    if ((trackingModeFlags & kTrackingModeHeading) != 0u) {
      currentAngleLane = &mHeading;
      desiredAngle = fa::atan2(transformedTarget.x, transformedTarget.z);
    } else {
      const float halfCenter = angleCenter * kHalfScale;
      // `(cos, sin, 0, 0)` in memory - a scalar-first rotation about X.
      moho::math::Quaternionf pitchBasis{};
      pitchBasis.w = fa::cos(halfCenter);
      pitchBasis.x = fa::sin(halfCenter);
      pitchBasis.y = 0.0f;
      pitchBasis.z = 0.0f;

      moho::math::Vector3f pitchSpaceTarget{};
      MultQuadVec(&pitchSpaceTarget, &transformedTarget, &pitchBasis);
      currentAngleLane = &mPitch;
      // The local `atan2(y, hypot(x, z))` that stood here returned the opposite sign,
      // mirroring the build arm's pitch.
      desiredAngle = angleCenter - moho::COORDS_Pitch(pitchSpaceTarget);
    }

    const float currentAngle = *currentAngleLane;
    const float step = ComputeTrackingStep(desiredAngle, currentAngle, angleCenter, angleHalfArc, maxSlew);

    // `NormalizeAngleSignedRadians` inlined on the x87 sum. That sum keeps the
    // extended exponent, so it differs from this float sum only when |step +
    // current| > FLT_MAX.
    const float nextAngle = NormalizeAngleSignedRadians(step + currentAngle);

    std::uint8_t trackingResult = 0u;
    if ((trackingModeFlags & kTrackingModeHeading) != 0u) {
      if (platform::Abs(step) > kHeadingMotionEpsilon) {
        trackingResult |= kTrackingResultHeadingMotion;
      }

      // An out-of-line call on `subss next, desired`.
      const float onTargetDelta = NormalizeAngleSignedRadians(nextAngle - desiredAngle);
      if (platform::Abs(onTargetDelta) > kHeadingOnTargetTolerance) {
        trackingResult |= kTrackingResultOutsideTolerance;
      }
    }

    return STrackAxisStep{nextAngle, trackingResult};
  }

  /**
   * Runs heading/pitch track steps, rotates watched bones, triggers
   * builder-tracking script callbacks, and returns on-target state.
   */
  bool CBuilderArmManipulator::TrackAimDirection(
    const moho::math::Vector3f& targetDirection,
    const std::uint8_t trackingModeFlags,
    const bool reducedSlew
  )
  {
    std::uint8_t trackingResult = 0u;

    if (CAniPoseBone* const headingBone = ResolveWatchBone(this, 0u); headingBone != nullptr) {
      float headingSlew = mHeadingMaxSlew;
      if (reducedSlew) {
        headingSlew *= kQuarterScale;
      }

      trackingResult = UpdateTrackingAxis(
        targetDirection,
        headingBone,
        mHeadingCenter,
        mHeadingHalfArc,
        headingSlew,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModeHeading)
      );

      const float halfHeading = mHeading * kHalfScale;
      moho::math::Quaternionf headingRotation{};
      headingRotation.w = fa::cos(halfHeading);
      headingRotation.x = 0.0f;
      headingRotation.y = fa::sin(halfHeading);
      headingRotation.z = 0.0f;
      headingBone->Rotate(headingRotation);
    }

    if (CAniPoseBone* const pitchBone = ResolveWatchBone(this, 1u); pitchBone != nullptr) {
      float pitchSlew = mPitchMaxSlew;
      if (reducedSlew) {
        pitchSlew *= kQuarterScale;
      }

      trackingResult |= UpdateTrackingAxis(
        targetDirection,
        pitchBone,
        mPitchCenter,
        mPitchHalfArc,
        pitchSlew,
        static_cast<std::uint8_t>(trackingModeFlags | kTrackingModePitch)
      );

      const float halfPitch = (-mPitch) * kHalfScale;
      moho::math::Quaternionf pitchRotation{};
      pitchRotation.w = fa::cos(halfPitch);
      pitchRotation.x = fa::sin(halfPitch);
      pitchRotation.y = 0.0f;
      pitchRotation.z = 0.0f;
      pitchBone->Rotate(pitchRotation);
    }

    const bool isTracking = (trackingResult & kTrackingResultHeadingMotion) != 0u;
    if (POSE_InJob()) {
      // Added in our engine implementation (sim_ParallelPose): IsPoseJobQuiet queued an update without a target as
      // one without a script call; IsPoseJobSilent one with a target only when the call would do nothing.
      if (isTracking != mTrackingScriptActive && (trackingModeFlags & kTrackingModeWorldSpace) != 0u) {
        scfa::Die("sim_ParallelPose: builder arm would call Lua inside a pose job");
      }
    } else if (isTracking) {
      if (!mTrackingScriptActive) {
        if (Unit* const unit = mGoalUnit.GetObjectPtr(); unit != nullptr) {
          unit->RunScript("OnStartBuilderTracking");
        }
      }
    } else if (mTrackingScriptActive) {
      if (Unit* const unit = mGoalUnit.GetObjectPtr(); unit != nullptr) {
        unit->RunScript("OnStopBuilderTracking");
      }
    }

    mTrackingScriptActive = isTracking;
    return (trackingResult & kTrackingResultOutsideTolerance) == 0u;
  }

  /**
   * Advances builder-arm tracking from builder aim target, updates on-target
   * state in `IAiBuilder`, and toggles task-event signaled state.
   */
  bool CBuilderArmManipulator::ManipulatorUpdate()
  {
    Unit* const unit = mGoalUnit.GetObjectPtr();
    // Added in our engine implementation (sim_ParallelPose): inside a queued pose job, the inputs
    // copied at queue time.
    const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
    if (unit == nullptr || unit->AiBuilder == nullptr || (jobInputs != nullptr ? jobInputs->mDead : unit->IsDead())) {
      return false;
    }

    const moho::math::Vector3f aimTarget =
      jobInputs != nullptr ? jobInputs->mBuilderAim : unit->AiBuilder->BuilderGetAimTarget();
    // A 12-byte memcmp against `Vector3<float>::ZERO` --
    // `moho::math::Vector3f::operator==` -- so a `-0` lane counts as a target.
    if (!(aimTarget == moho::math::Vector3f::ZERO)) {
      moho::math::Vector3f direction{};
      (void)ComputeDirectionToReferenceBone(&direction, aimTarget);
      mOnTarget = TrackAimDirection(direction, 0u, false);

      if (unit->AiBuilder != nullptr) {
        unit->AiBuilder->BuilderSetOnTarget(mOnTarget);
      }
      EventSetSignaled(mOnTarget);
      return true;
    }

    const moho::math::Vector3f forward{0.0f, 0.0f, 1.0f};
    (void)TrackAimDirection(forward, kTrackingModeWorldSpace, true);
    if (unit->AiBuilder != nullptr) {
      unit->AiBuilder->BuilderSetOnTarget(false);
    }
    mTriggered = false;
    return true;
  }

  /**
   * Follows `ManipulatorUpdate`'s branches on the sim thread before the unit's pose update is queued.
   */
  bool CBuilderArmManipulator::IsPoseJobQuiet(
    const Unit& owner
  ) const
  {
    const Unit* const unit = mGoalUnit.GetObjectPtr();
    if (unit != &owner) {
      return false;
    }
    if (unit->AiBuilder == nullptr || unit->IsDead()) {
      return true;
    }
    if (!(unit->AiBuilder->BuilderGetAimTarget() == moho::math::Vector3f::ZERO)) {
      return false;
    }

    bool isTracking = false;
    if (ResolveWatchBone(const_cast<CBuilderArmManipulator*>(this), 0u) != nullptr) {
      float headingSlew = mHeadingMaxSlew;
      headingSlew *= kQuarterScale;
      const float desiredAngle = 0.0f; // atan2(+0, 1)
      const float step = ComputeTrackingStep(desiredAngle, mHeading, mHeadingCenter, mHeadingHalfArc, headingSlew);
      isTracking = platform::Abs(step) > kHeadingMotionEpsilon;
    }
    return isTracking == mTrackingScriptActive;
  }

  bool CBuilderArmManipulator::IsPoseJobAtRest(
    const Unit& owner
  ) const
  {
    if (mGoalUnit.GetObjectPtr() != &owner || mTrackingScriptActive) {
      return false;
    }
    float headingSlew = mHeadingMaxSlew;
    headingSlew *= kQuarterScale;
    const float step = ComputeTrackingStep(0.0f, mHeading, mHeadingCenter, mHeadingHalfArc, headingSlew);
    return platform::Abs(step) <= kHeadingMotionEpsilon;
  }

  bool CBuilderArmManipulator::IsPoseJobSilent(
    const Unit& owner
  ) const
  {
    return mGoalUnit.GetObjectPtr() == &owner &&
      owner.ScriptDoesNothing(mTrackingScriptActive ? "OnStopBuilderTracking" : "OnStartBuilderTracking");
  }

  /**
   * Follows `ManipulatorUpdate`'s branches without writing anything. Without a unit, its builder, or with the unit
   * dead, the update returns before any write.
   */
  std::uint8_t CBuilderArmManipulator::EvaluatePoseStep(
    bool& outSteady
  ) const
  {
    outSteady = false;
    const Unit* const unit = mGoalUnit.GetObjectPtr();
    const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
    if (unit == nullptr || unit->AiBuilder == nullptr || (jobInputs != nullptr ? jobInputs->mDead : unit->IsDead())) {
      outSteady = true;
      return kPoseWriteNone;
    }

    const moho::math::Vector3f aimTarget =
      jobInputs != nullptr ? jobInputs->mBuilderAim : unit->AiBuilder->BuilderGetAimTarget();
    if (!(aimTarget == moho::math::Vector3f::ZERO)) {
      return kPoseWriteUnknown;
    }

    const moho::math::Vector3f forward{0.0f, 0.0f, 1.0f};
    auto* const self = const_cast<CBuilderArmManipulator*>(this);
    std::uint8_t kind = kPoseWriteNone;
    bool anglesSteady = true;
    std::uint8_t trackingResult = 0u;
    if (const CAniPoseBone* const headingBone = ResolveWatchBone(self, 0u); headingBone != nullptr) {
      float headingSlew = mHeadingMaxSlew;
      headingSlew *= kQuarterScale;
      const STrackAxisStep stepped = NextTrackingAxisStep(
        forward,
        headingBone,
        mHeadingCenter,
        mHeadingHalfArc,
        headingSlew,
        static_cast<std::uint8_t>(kTrackingModeWorldSpace | kTrackingModeHeading)
      );
      trackingResult = stepped.mResult;
      anglesSteady = std::memcmp(&stepped.mNext, &mHeading, sizeof(float)) == 0;
      kind |= kPoseWriteHeading;
    }
    if (const CAniPoseBone* const pitchBone = ResolveWatchBone(self, 1u); pitchBone != nullptr) {
      float pitchSlew = mPitchMaxSlew;
      pitchSlew *= kQuarterScale;
      const STrackAxisStep stepped = NextTrackingAxisStep(
        forward,
        pitchBone,
        mPitchCenter,
        mPitchHalfArc,
        pitchSlew,
        static_cast<std::uint8_t>(kTrackingModeWorldSpace | kTrackingModePitch)
      );
      trackingResult |= stepped.mResult;
      anglesSteady = anglesSteady && std::memcmp(&stepped.mNext, &mPitch, sizeof(float)) == 0;
      kind |= kPoseWritePitch;
    }

    const bool isTracking = (trackingResult & kTrackingResultHeadingMotion) != 0u;
    outSteady =
      anglesSteady && isTracking == mTrackingScriptActive && !unit->AiBuilder->BuilderGetOnTarget() && !mTriggered;
    return kind;
  }

  /**
   * Added in our engine implementation (sim_PoseKindFast): the branches of `EvaluatePoseStep` that decide its
   * result, without the tracking steps that only decide `outSteady`.
   */
  std::uint8_t CBuilderArmManipulator::PoseWriteKind() const
  {
    const Unit* const unit = mGoalUnit.GetObjectPtr();
    const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
    if (unit == nullptr || unit->AiBuilder == nullptr || (jobInputs != nullptr ? jobInputs->mDead : unit->IsDead())) {
      return kPoseWriteNone;
    }

    const moho::math::Vector3f aimTarget =
      jobInputs != nullptr ? jobInputs->mBuilderAim : unit->AiBuilder->BuilderGetAimTarget();
    if (!(aimTarget == moho::math::Vector3f::ZERO)) {
      return kPoseWriteUnknown;
    }

    auto* const self = const_cast<CBuilderArmManipulator*>(this);
    std::uint8_t kind = kPoseWriteNone;
    if (ResolveWatchBone(self, 0u) != nullptr) {
      kind |= kPoseWriteHeading;
    }
    if (ResolveWatchBone(self, 1u) != nullptr) {
      kind |= kPoseWritePitch;
    }
    return kind;
  }
} // namespace moho

namespace moho
{
  struct CBuilderArmManipulatorSerializer : scfa::SerSaveLoadHelper<CBuilderArmManipulator>
  {};
} // namespace moho

namespace
{
  moho::CBuilderArmManipulatorSerializer gCBuilderArmManipulatorSerializer;
} // namespace
