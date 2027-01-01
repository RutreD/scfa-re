// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/CUnitMotion.h"
#include "moho/misc/EconomyRequestRelease.h"
#include "moho/sim/SimArchiveMode.h"
#include "legacy/math/X87Math.h"

#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiSteeringImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/ai/IAiTransport.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/ai/CAiPathSpline.h"
#include "moho/entity/Entity.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SPhysBody.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "moho/sim/SimWaterEvents.h"
#include "moho/unit/AirMotionMath.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/MotionPrepass.h"
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/math/Segment3.h"
#include "moho/math/Box3.h"
#include "moho/misc/DiagnosticBudget.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/SimSharedField.h"
#include "moho/unit/UnitTickAhead.h"
#include "moho/unit/UnitTickStamps.h"
#include "platform/NanSign.h"

namespace moho
{
  bool sim_MoveFitLazy = true;
  TConVar<bool> gTConVar_sim_MoveFitLazy(
    "sim_MoveFitLazy",
    "A land or water unit's motion tests whether it fits where it stands only when its move reaches the collision "
    "test, not on every tick it stands still (same sim).",
    &sim_MoveFitLazy
  );
  bool sim_MoveFitLazyCheck = false;
  TConVar<bool> gTConVar_sim_MoveFitLazyCheck(
    "sim_MoveFitLazyCheck",
    "With sim_MoveFitLazy: also make the fit test at the start of the move and log MOVEFITLAZY mismatch lines when "
    "the two differ.",
    &sim_MoveFitLazyCheck
  );

#if SCFA_ARCH_64BIT
  bool sim_MotionSleep = true;
  TConVar<bool> gTConVar_sim_MotionSleep(
    "sim_MotionSleep",
    "64-bit: the motion step of a ground or naval unit at rest (no speed, no waypoint, no turn, no pending collision, "
    "fuel, layer change, dive or event) makes only the writes the full step makes for it (same sim).",
    &sim_MotionSleep
  );
  bool sim_MotionSleepCheck = false;
  TConVar<bool> gTConVar_sim_MotionSleepCheck(
    "sim_MotionSleepCheck",
    "Check mode for sim_MotionSleep: a unit at rest runs the full motion step and logs MOTIONSLEEP-CHECK when the "
    "step wrote anything the short step would not have.",
    &sim_MotionSleepCheck
  );
  namespace
  {
    /**
     * Set while the check mode runs the full step, so that step does not take the short one.
     */
    thread_local bool tMotionSleepFullStep = false;
  } // namespace
#endif

  namespace
  {
    constexpr float kStopLookAheadDistance = 100.0f;
    constexpr float kAtTargetBaseTolerance = 0.25f;
    constexpr float kNonWingedSpeedScale = 0.25f;
    constexpr float kRecoilImpulseBlendFactor = 0.1f;
    constexpr float kFuelTickScale = 0.1f;
    constexpr float kFuelRefuelDoneThreshold = 0.99f;
    constexpr float kRollHackAxisScale = 4.0f;
    constexpr float kCommonMoveVelocityStopThresholdSq = surface_motion::kVelocityStopThresholdSq;
    constexpr float kCommonMoveTickScale = surface_motion::kTickScale;
    constexpr float kLayerTransitionTickScale = 10.0f;
    constexpr float kHeightWordScale = 0.0078125f;
    constexpr float kAirTargetMinimumElevationScale = 0.5f;
    constexpr float kMoveToQuatUnitTolerance = 0.01f;
    constexpr EUnitMotionState kUnitMotionStateNone = static_cast<EUnitMotionState>(0);
    constexpr EUnitMotionState kUnitMotionStateAttached = static_cast<EUnitMotionState>(1);
    constexpr EUnitMotionState kUnitMotionStateBallistic = static_cast<EUnitMotionState>(2);
    constexpr EUnitMotionState kUnitMotionStateCrashed = static_cast<EUnitMotionState>(3);
    constexpr EUnitMotionHorzEvent kUnitMotionHorzEventStopped = static_cast<EUnitMotionHorzEvent>(3);

    /**
     * Uniform sample in `[lower, upper)` drawn straight from the simulation's Mersenne twister, as CalcMoveHover
     * inlines it under 24-bit x87 precision: `fild` the word (+2^32 when it loads negative).
     */
    [[nodiscard]] float RandomInRange(
      moho::CMersenneTwister& twister,
      const float lower,
      const float upper
    ) noexcept
    {
      constexpr float kInvTwoTo32 = 2.3283064365386963e-10f;
      return lower + fa::MulTwisterWord(upper - lower, twister.NextUInt32()) * kInvTwoTo32;
    }

    /**
     * Water surface used on maps that have no water at all: far enough below any
     * real terrain that nothing is ever classified as submerged.
     * Ticks of current velocity the water-exit transition endpoint is led by.
     */
    constexpr float kLayerExitLeadTicks = 10.0f;

    constexpr EUnitMotionCarrierEvent kUnitMotionCarrierEventRelativeHeight = static_cast<EUnitMotionCarrierEvent>(1);
    constexpr const char* kUnitMotionScriptStateNames[] = {
      "None",
      "Attached",
      "Ballistic",
      "Crashed",
      "ArmyPool",
    };
    constexpr const char* kUnitMotionScriptHorzEventNames[] = {
      "Cruise",
      "TopSpeed",
      "Stopping",
      "Stopped",
      "Top",
      "Bottom",
      "Up",
      "Down",
    };
    constexpr const char* kUnitMotionScriptVertEventNames[] = {
      "Top",
      "Bottom",
      "Up",
      "Down",
      "Hover",
    };
    /**
     * The turn table's only readers are the callback paths FAF patched out of
     * SetMotionTurnEvent and CalcMoveAir, so it has no source counterpart.
     */
    constexpr std::size_t kUnitMotionScriptStateNameCount =
      sizeof(kUnitMotionScriptStateNames) / sizeof(kUnitMotionScriptStateNames[0]);
    constexpr std::size_t kUnitMotionScriptHorzEventNameCount =
      sizeof(kUnitMotionScriptHorzEventNames) / sizeof(kUnitMotionScriptHorzEventNames[0]);
    constexpr std::size_t kUnitMotionScriptVertEventNameCount =
      sizeof(kUnitMotionScriptVertEventNames) / sizeof(kUnitMotionScriptVertEventNames[0]);
    constexpr std::uint64_t kVerticalMotionStateMask = (1ull << static_cast<std::uint32_t>(UNITSTATE_MovingDown)) |
      (1ull << static_cast<std::uint32_t>(UNITSTATE_MovingUp));

    /**
     * Builds one oriented bounding box centred on `transform.pos_`, whose axes are the orthonormal basis expanded from
     * `transform.orient_` and whose per-axis extents are `halfExtents`.
     */
    moho::math::Box3f* BuildOrientedBoxFromTransform(
      const VTransform& transform,
      moho::math::Box3f* const outBox,
      const moho::math::Vector3f& halfExtents
    ) noexcept
    {
      const VAxes3 axes{transform.orient_};
      // VAxes3 is three contiguous orthonormal Vector3f axes (vX,vY,vZ), so
      // &axes.vX is the Box3 axis array and &halfExtents.x the extent array,
      // matching the `Box3(center, const Vector3* axis, const Real* extent)` ctor.
      *outBox = moho::math::Box3f(transform.pos_, &axes.vX, &halfExtents.x);
      return outBox;
    }

    /**
     * Projects one vector onto one axis vector and returns the projected
     * component; returns zero when the axis has zero length.
     */
    [[nodiscard]] moho::math::Vector3f ProjectVectorOntoAxis(
      const moho::math::Vector3f& axis,
      const moho::math::Vector3f& vector
    ) noexcept
    {
      const float axisLengthSquared = (axis.x * axis.x) + (axis.y * axis.y) + (axis.z * axis.z);
      if (!(axisLengthSquared > 0.0f)) {
        return {};
      }

      const float scale = (((vector.y * axis.y) + (vector.z * axis.z)) + (vector.x * axis.x)) / axisLengthSquared;
      return moho::math::Vector3f{axis.x * scale, axis.y * scale, axis.z * scale};
    }

    /**
     * Applies one world-space impulse into body linear velocity using inverse mass scaling. A zero mass does not scale
     * the impulse by `FLT_MAX`: the inlined `VecScaleByReciprocalOrSetMax` replaces all three lanes with `FLT_MAX`.
     */
    void ApplyImpulseToBodyVelocity(
      SPhysBody& body,
      const moho::math::Vector3f& impulse
    ) noexcept
    {
      moho::math::Vector3f velocityDelta = impulse;
      (void)VecScaleByReciprocalOrSetMax(&velocityDelta, body.mMass);

      body.mVelocity.x += velocityDelta.x;
      body.mVelocity.y += velocityDelta.y;
      body.mVelocity.z += velocityDelta.z;
    }

    [[nodiscard]] float ClampBallisticAngularRange(
      const float inverseInertiaAxis
    ) noexcept
    {
      constexpr float kBallisticAngularRangeScale = 0.2f;
      constexpr float kBallisticAngularRangeMax = 2.0f;
      const float range = inverseInertiaAxis * kBallisticAngularRangeScale;
      return (range > kBallisticAngularRangeMax) ? kBallisticAngularRangeMax : range;
    }

    /**
     * Samples one 32-bit MT lane and returns the high half of
     * `range * random`, preserving VC8 multiply-high range scaling behavior.
     */
    [[nodiscard]] std::uint32_t ScaleRandomUInt32ToRange(
      const std::uint32_t range,
      CRandomStream& randomStream
    ) noexcept
    {
      const std::uint32_t randomValue = randomStream.twister.NextUInt32();
      return static_cast<std::uint32_t>((static_cast<std::uint64_t>(range) * randomValue) >> 32u);
    }

    [[nodiscard]] int RandomUniformIntRange(
      const int minValue,
      const int maxValue,
      CRandomStream& randomStream
    ) noexcept
    {
      const std::uint64_t range = static_cast<std::uint32_t>(maxValue - minValue);
      return minValue + static_cast<int>(ScaleRandomUInt32ToRange(static_cast<std::uint32_t>(range), randomStream));
    }

    [[nodiscard]] const char* UnitMotionStateToScriptString(
      const EUnitMotionState state
    ) noexcept
    {
      const auto stateIndex = std::to_underlying(state);
      if (stateIndex < 0) {
        return "";
      }

      const auto stateOffset = static_cast<std::size_t>(stateIndex);
      if (stateOffset >= kUnitMotionScriptStateNameCount) {
        return "";
      }
      return kUnitMotionScriptStateNames[stateOffset];
    }

    [[nodiscard]] const char* UnitMotionHorzEventToScriptString(
      const EUnitMotionHorzEvent event
    ) noexcept
    {
      const auto eventIndex = std::to_underlying(event);
      if (eventIndex < 0) {
        return "";
      }

      const auto eventOffset = static_cast<std::size_t>(eventIndex);
      if (eventOffset >= kUnitMotionScriptHorzEventNameCount) {
        return "";
      }
      return kUnitMotionScriptHorzEventNames[eventOffset];
    }

    [[nodiscard]] const char* UnitMotionVertEventToScriptString(
      const EUnitMotionVertEvent event
    ) noexcept
    {
      const auto eventIndex = std::to_underlying(event);
      if (eventIndex < 0) {
        return "";
      }

      const auto eventOffset = static_cast<std::size_t>(eventIndex);
      if (eventOffset >= kUnitMotionScriptVertEventNameCount) {
        return "";
      }
      return kUnitMotionScriptVertEventNames[eventOffset];
    }

    using surface_motion::AtAttackAngle;
    using surface_motion::IsSteeringAligned;
    using surface_motion::TurnTowardDestination;

    [[nodiscard]] bool IsVector3fBinaryZero(
      const moho::math::Vector3f& value
    ) noexcept
    {
      return surface_motion::IsBinaryZero(value);
    }

    [[nodiscard]] bool HasQueuedHeadCommand(
      const CUnitCommandQueue* const commandQueue
    ) noexcept
    {
      if (!commandQueue) {
        return false;
      }

      const WeakPtr<CUnitCommand>* const begin = commandQueue->mCommandVec.begin();
      const WeakPtr<CUnitCommand>* const end = commandQueue->mCommandVec.end();
      return begin != nullptr && begin != end && begin->HasValue();
    }

    /**
     * Samples terrain elevation under a snap point, optionally clamping to the map water floor for hover-path callers,
     * then adds the unit's `DistanceToOccupiedRect` adjustment when an owning unit is supplied.
     */
    [[nodiscard]] float SampleSnapElevation(
      Unit* const unit,
      moho::math::Vector3f& samplePoint,
      const STIMap& map,
      const bool includeWaterFloor
    ) noexcept
    {
      const CHeightField* const heightField = map.GetHeightField();
      float sampledElevation = heightField ? heightField->GetElevation(samplePoint.x, samplePoint.z) : samplePoint.y;

      // Added in our engine implementation (water bodies): the level at the
      // sample point.
      const float waterElevation = map.GetWaterElevationAt(samplePoint.x, samplePoint.z);
      if (includeWaterFloor && waterElevation > sampledElevation) {
        sampledElevation = waterElevation;
      }

      if (unit != nullptr) {
        sampledElevation += unit->DistanceToOccupiedRect(&samplePoint);
      }

      return sampledElevation;
    }

    template <class TObject>
    [[nodiscard]] scfa::RType* ResolveCachedType()
    {
      static scfa::RType* sType = nullptr;
      if (!sType) {
        sType = scfa::LookupRType(typeid(TObject));
      }
      SCFA_ASSERT(sType != nullptr);
      return sType;
    }

    [[nodiscard]] scfa::RRef NullOwnerRef() noexcept
    {
      return scfa::RRef{};
    }

    template <class TObject>
    [[nodiscard]] TObject* UpcastTrackedPointer(
      const scfa::TrackedPointerInfo& tracked,
      const char* const fallbackName
    )
    {
      scfa::RRef source{};
      source.mObj = tracked.object;
      source.mType = tracked.type;

      const scfa::RRef upcast = scfa::REF_UpcastPtr(source, ResolveCachedType<TObject>());
      if (upcast.mObj) {
        return static_cast<TObject*>(upcast.mObj);
      }

      const char* const expectedName =
        ResolveCachedType<TObject>() ? ResolveCachedType<TObject>()->GetName() : fallbackName;
      const char* const actualName = tracked.type ? tracked.type->GetName() : "null";
      const fa::string message = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expectedName ? expectedName : fallbackName,
        actualName ? actualName : "null"
      );
      throw scfa::SerializationError(message.c_str());
    }

    template <class TObject>
    [[nodiscard]] TObject* ReadPointerUnowned(
      scfa::ReadArchive& archive,
      const scfa::RRef& ownerRef,
      const char* const fallbackName
    )
    {
      const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(&archive, ownerRef);
      if (!tracked.object) {
        return nullptr;
      }

      return UpcastTrackedPointer<TObject>(tracked, fallbackName);
    }

    template <class TObject>
    [[nodiscard]] TObject* ReadPointerOwned(
      scfa::ReadArchive& archive,
      const scfa::RRef& ownerRef,
      const char* const fallbackName
    )
    {
      scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(&archive, ownerRef);
      if (!tracked.object) {
        return nullptr;
      }

      if (tracked.state != scfa::TrackedPointerState::Unowned) {
        throw scfa::SerializationError("Ownership clash while loading an archive");
      }

      TObject* const object = UpcastTrackedPointer<TObject>(tracked, fallbackName);
      tracked.state = scfa::TrackedPointerState::Owned;
      return object;
    }

    template <class TObject>
    [[nodiscard]] scfa::RRef MakeTrackedRef(
      TObject* const object
    )
    {
      scfa::RRef out{};
      if (!object) {
        return out;
      }

      scfa::RType* const staticType = ResolveCachedType<TObject>();
      scfa::RType* dynamicType = staticType;
      if constexpr (std::is_polymorphic_v<TObject>) {
        try {
          if (scfa::RType* const resolved = scfa::LookupRType(typeid(*object)); resolved != nullptr) {
            dynamicType = resolved;
          }
        } catch (const std::exception&) {
          dynamicType = staticType;
        } catch (...) {
          dynamicType = staticType;
        }
      }

      std::int32_t baseOffset = 0;
      if (dynamicType && staticType && dynamicType->IsDerivedFrom(staticType, &baseOffset)) {
        out.mObj = scfa::CompleteObject(object, baseOffset);
        out.mType = dynamicType;
        return out;
      }

      out.mObj = object;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    template <class TObject>
    void ReadTypedValue(
      scfa::ReadArchive& archive,
      TObject& object,
      const scfa::RRef& ownerRef
    )
    {
      archive.Read(ResolveCachedType<TObject>(), &object, ownerRef);
    }

    template <class TObject>
    void WriteTypedValue(
      scfa::WriteArchive& archive,
      const TObject& object,
      const scfa::RRef& ownerRef
    )
    {
      archive.Write(ResolveCachedType<TObject>(), &object, ownerRef);
    }

    [[nodiscard]] bool IsRefuelVertEvent(
      const EUnitMotionVertEvent event
    ) noexcept
    {
      return event == UMVE_Bottom || event == UMVE_Hover;
    }

    void ReplaceEconomyRequestPointer(
      CEconRequest*& request,
      CEconRequest* const replacement
    ) noexcept
    {
      DestroyEconomyRequestPointer(request);
      request = replacement;
    }

    [[nodiscard]] CEconRequest* CreateEconomyRequest(
      const SEconValue& requested,
      CEconomy* const economy
    )
    {
      auto* const request = new CEconRequest{};
      request->mRequested = requested;
      request->mGranted.energy = 0.0f;
      request->mGranted.mass = 0.0f;

      if (economy != nullptr) {
        request->mNode.ListLinkBefore(&economy->mConsumptionData);
      }
      return request;
    }

    void ClearMaintenanceCost(
      Unit* const unit
    ) noexcept
    {
      unit->mUnitVarDat.mMaintainenceCost.ENERGY = 0.0f;
      unit->mUnitVarDat.mMaintainenceCost.MASS = 0.0f;
    }
  } // namespace

  /**
   * Initializes default runtime motion state, transform lanes, and inline
   * raised-platform weak-pointer vector storage.
   */
  CUnitMotion::CUnitMotion()
    : mUnit(nullptr)
    , mNextWaypoint(nullptr)
    , mFollowingWaypoint(nullptr)
    , mFuelUseTime(0.0f)
    , mStopRequested(false)
    , mSlavedWeaponHint(0u)
    , mTargetPosition{}
    , mFormationVec{}
    , mPos{}
    , mVelocity{}
    , mAcceleration{}
    , mCurElevation(0.0f)
    , mTargetElevation(0.0f)
    , mNewElevation(0.0f)
    , mSubElevation(0.0f)
    , mDivingSpeed(0.0f)
    , mHeight(std::numeric_limits<float>::infinity())
    , mDiveRoll{}
    , mLayer(LAYER_None)
    , mMotionState(kUnitMotionStateNone)
    , mHorzEvent(kUnitMotionHorzEventStopped)
    , mVertEvent(UMVE_Top)
    , mTurnEvent(static_cast<EUnitMotionTurnEvent>(0))
    , mCarrierEvent(static_cast<EUnitMotionCarrierEvent>(0))
    , mAlwaysUseTopSpeed(false)
    , mIsBeingPushed(false)
    , mInStateTransition(false)
    , mCirclingDirFlipped(false)
    , mProcessSurfaceCollision(true)
    , mTurningToSlavedTarget(false)
    , mCirclingElevationOffset(0.0f)
    , mCirclingRadiusRatio(1.0f)
    , mRandomElevation(0.0f)
    , mCombatState(static_cast<EAirCombatState>(0))
    , mCombatStateTimeoutTick(0u)
    , mSustainedTurnTicks(0)
    , mPreparationTick(0)
    , mUnusedSaveWord(0)
    , mPreviousVelocity{}
    , mBodyTiltOffset{}
    , mRecoilImpulse{}
    , mWobbleOffset{}
    , mWobbleVelocity{}
    , mWobbleTarget{}
    , mForce{}
    , mTorque{}
    , mRaisedPlatformUnit{}
    , mLayerTransitionTicks(0.0f)
    , mLastTrans{}
    , mCurTrans{}
    , mReservation{}
    , mHasDoneCallback(false)
    , mEconomyRequest(nullptr)
    , mRepairConsumption{}
  {
    mLastTrans.orient_.w = 1.0f;
    mLastTrans.orient_.x = 0.0f;
    mLastTrans.orient_.y = 0.0f;
    mLastTrans.orient_.z = 0.0f;

    mCurTrans.orient_.w = 1.0f;
    mCurTrans.orient_.x = 0.0f;
    mCurTrans.orient_.y = 0.0f;
    mCurTrans.orient_.z = 0.0f;

    // Arm the candidate lane on its own inline window: an empty vector.
    mRaisedPlatformCandidates.RebindInlineNoFree();
  }

  /**
   * The gameplay constructor, used by `Unit`'s own gameplay constructor for any blueprint with a real motion type.
   * Starts from the same defaults as the deserialization constructor, then binds the unit.
   */
  CUnitMotion::CUnitMotion(
    Unit* const unit
  )
    : CUnitMotion()
  {
    mUnit = unit;
    mFollowingWaypoint = nullptr;
    mTargetPosition = unit->GetPosition();

    // Facing: the world-space forward axis of the spawn orientation, i.e. (0,0,1)
    // rotated by the quaternion.
    const VTransform& spawnTransform = unit->GetTransform();
    const float qx = spawnTransform.orient_.X();
    const float qy = spawnTransform.orient_.Y();
    const float qz = spawnTransform.orient_.Z();
    const float qw = spawnTransform.orient_.W();
    mFormationVec.x = ((qx * qz) + (qw * qy)) * 2.0f;
    mFormationVec.y = ((qy * qz) - (qw * qx)) * 2.0f;
    mFormationVec.z = 1.0f - (((qx * qx) + (qy * qy)) * 2.0f);

    // Physics body: mass is the blueprint's density over its bounding volume,
    // and the stored tensor is the reciprocal of mass-scaled inertia.
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    SPhysBody* const physBody = unit->GetPhysBody();
    const float mass = blueprint->mAverageDensity * blueprint->mSizeZ * blueprint->mSizeY * blueprint->mSizeX;
    physBody->mMass = mass;
    physBody->mInvInertiaTensor.x = 1.0f / (blueprint->mInertiaTensorX * mass);
    physBody->mInvInertiaTensor.y = 1.0f / (blueprint->mInertiaTensorY * physBody->mMass);
    physBody->mInvInertiaTensor.z = 1.0f / (blueprint->mInertiaTensorZ * physBody->mMass);

    physBody->mOrientation = spawnTransform.orient_;
    moho::math::Vector3f rotatedCollisionOffset{};
    (void)MultQuadVec(&rotatedCollisionOffset, &physBody->mCollisionOffset, &spawnTransform.orient_);
    physBody->mPos.x = rotatedCollisionOffset.x + spawnTransform.pos_.x;
    physBody->mPos.y = rotatedCollisionOffset.y + spawnTransform.pos_.y;
    physBody->mPos.z = rotatedCollisionOffset.z + spawnTransform.pos_.z;

    mFuelUseTime = blueprint->Physics.FuelUseTime;
    if (mFuelUseTime > 0.0f) {
      mUnit->VarDat().mFuelRatio = 1.0f;
    }

    mNextWaypoint = nullptr;
    mPos = unit->GetPosition();
    mCurTrans = unit->GetTransform();
    mLastTrans = mCurTrans;
    mPreviousVelocity = moho::math::Vector3f{};
    mVelocity = moho::math::Vector3f{};

    // Only aircraft keep a facing vector at rest; everything else starts unset.
    if (!unit->GetBlueprint()->Air.CanFly) {
      mFormationVec = moho::math::Vector3f{};
    }

    const STIMap* const map = mUnit->SimulationRef->mMapData;
    float surfaceElevation = map->mHeightField.get()->GetElevation(mPos.x, mPos.z);
    const float waterElevation =
      map->GetWaterElevationAt(mPos.x, mPos.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    mTargetElevation = surfaceElevation;

    if (mUnit->mVarDat.mLayerMask == LAYER_Sub) {
      mSubElevation = std::as_const(*mUnit).GetAttributes().spawnElevationOffset;
      SetMotionVertEvent(UMVE_Bottom);
    }

    // Aircraft - but not pods, which dock rather than cruise - get a random
    // offset inside +/- the RandomElevationOffset con-var so a group of them
    // does not stack at one altitude.
    if (mUnit->mIsAir && !mUnit->IsInCategory("POD")) {
      const float elevationOffset = ReadSimConVar(mUnit->SimulationRef, gSimConVar_RandomElevationOffset);
      mRandomElevation = mUnit->SimulationRef->mRngState->FRand(platform::Minus(elevationOffset), elevationOffset);
    }
  }

  /**
   * Allocates one `CUnitMotion`, default-constructs it, and returns it as an
   * unowned reflected construct result.
   */
  void CUnitMotion::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CUnitMotion()), 0u);
  }

  /**
   * Releases owned economy-request registration and raised-platform weak
   * pointer runtime storage.
   */
  CUnitMotion::~CUnitMotion()
  {
    DestroyEconomyRequestPointer(mEconomyRequest);
    mRaisedPlatformCandidates.ResetStorageToInline();

    DestroyEconomyRequestPointer(mEconomyRequest);
  }

  void CUnitMotion::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef = NullOwnerRef();
    mUnit = ReadPointerUnowned<Unit>(*archive, ownerRef, "Unit");
    mNextWaypoint = ReadPointerUnowned<CPathPoint>(*archive, ownerRef, "CPathPoint");
    mFollowingWaypoint = ReadPointerUnowned<CPathPoint>(*archive, ownerRef, "CPathPoint");

    archive->ReadFloat(&mFuelUseTime);
    archive->ReadBool(&mStopRequested);

    ReadTypedValue(*archive, mTargetPosition, ownerRef);
    ReadTypedValue(*archive, mFormationVec, ownerRef);
    ReadTypedValue(*archive, mPos, ownerRef);
    ReadTypedValue(*archive, mVelocity, ownerRef);
    ReadTypedValue(*archive, mAcceleration, ownerRef);

    archive->ReadFloat(&mCurElevation);
    archive->ReadFloat(&mTargetElevation);
    archive->ReadFloat(&mNewElevation);
    archive->ReadFloat(&mSubElevation);
    archive->ReadFloat(&mDivingSpeed);
    archive->ReadFloat(&mHeight);

    ReadTypedValue(*archive, mDiveRoll, ownerRef);
    ReadTypedValue(*archive, mLayer, ownerRef);
    ReadTypedValue(*archive, mMotionState, ownerRef);
    ReadTypedValue(*archive, mHorzEvent, ownerRef);
    ReadTypedValue(*archive, mVertEvent, ownerRef);
    ReadTypedValue(*archive, mTurnEvent, ownerRef);
    ReadTypedValue(*archive, mCarrierEvent, ownerRef);

    archive->ReadBool(&mAlwaysUseTopSpeed);
    archive->ReadBool(&mIsBeingPushed);
    archive->ReadBool(&mInStateTransition);
    archive->ReadBool(&mCirclingDirFlipped);
    archive->ReadBool(&mProcessSurfaceCollision);
    archive->ReadBool(&mTurningToSlavedTarget);

    archive->ReadFloat(&mCirclingElevationOffset);
    archive->ReadFloat(&mCirclingRadiusRatio);
    archive->ReadFloat(&mRandomElevation);

    ReadTypedValue(*archive, mCombatState, ownerRef);

    archive->ReadUInt(&mCombatStateTimeoutTick);
    archive->ReadInt(&mSustainedTurnTicks);
    archive->ReadInt(&mPreparationTick);
    archive->ReadInt(&mUnusedSaveWord);

    ReadTypedValue(*archive, mPreviousVelocity, ownerRef);
    ReadTypedValue(*archive, mBodyTiltOffset, ownerRef);
    ReadTypedValue(*archive, mRecoilImpulse, ownerRef);
    ReadTypedValue(*archive, mWobbleOffset, ownerRef);
    ReadTypedValue(*archive, mWobbleVelocity, ownerRef);
    ReadTypedValue(*archive, mWobbleTarget, ownerRef);
    ReadTypedValue(*archive, mForce, ownerRef);
    ReadTypedValue(*archive, mTorque, ownerRef);
    ReadTypedValue(*archive, mRaisedPlatformUnit, ownerRef);

    archive->ReadFloat(&mLayerTransitionTicks);

    ReadTypedValue(*archive, mLastTrans, ownerRef);
    ReadTypedValue(*archive, mCurTrans, ownerRef);
    ReadTypedValue(*archive, mReservation, ownerRef);

    archive->ReadBool(&mHasDoneCallback);

    CEconRequest* const loadedRequest = ReadPointerOwned<CEconRequest>(*archive, ownerRef, "CEconRequest");
    ReplaceEconomyRequestPointer(mEconomyRequest, loadedRequest);

    ReadTypedValue(*archive, mRepairConsumption, ownerRef);

    // Added in our engine implementation (replay keyframes): rebuilt only while moving, and read by
    // the first move after a stop, so a keyframe of a unit at rest has to keep it.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->Read(scfa::LookupRType(typeid(scfa::fastvector<WeakPtr<Entity>>)), &mRaisedPlatformCandidates, ownerRef);
    }
  }

  void CUnitMotion::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef = NullOwnerRef();
    scfa::WriteRawPointer(archive, MakeTrackedRef(mUnit), scfa::TrackedPointerState::Unowned, ownerRef);
    scfa::WriteRawPointer(archive, MakeTrackedRef(mNextWaypoint), scfa::TrackedPointerState::Unowned, ownerRef);
    scfa::WriteRawPointer(archive, MakeTrackedRef(mFollowingWaypoint), scfa::TrackedPointerState::Unowned, ownerRef);

    archive->WriteFloat(mFuelUseTime);
    archive->WriteBool(mStopRequested);

    WriteTypedValue(*archive, mTargetPosition, ownerRef);
    WriteTypedValue(*archive, mFormationVec, ownerRef);
    WriteTypedValue(*archive, mPos, ownerRef);
    WriteTypedValue(*archive, mVelocity, ownerRef);
    WriteTypedValue(*archive, mAcceleration, ownerRef);

    archive->WriteFloat(mCurElevation);
    archive->WriteFloat(mTargetElevation);
    archive->WriteFloat(mNewElevation);
    archive->WriteFloat(mSubElevation);
    archive->WriteFloat(mDivingSpeed);
    archive->WriteFloat(mHeight);

    WriteTypedValue(*archive, mDiveRoll, ownerRef);
    WriteTypedValue(*archive, mLayer, ownerRef);
    WriteTypedValue(*archive, mMotionState, ownerRef);
    WriteTypedValue(*archive, mHorzEvent, ownerRef);
    WriteTypedValue(*archive, mVertEvent, ownerRef);
    WriteTypedValue(*archive, mTurnEvent, ownerRef);
    WriteTypedValue(*archive, mCarrierEvent, ownerRef);

    archive->WriteBool(mAlwaysUseTopSpeed);
    archive->WriteBool(mIsBeingPushed);
    archive->WriteBool(mInStateTransition);
    archive->WriteBool(mCirclingDirFlipped);
    archive->WriteBool(mProcessSurfaceCollision);
    archive->WriteBool(mTurningToSlavedTarget);

    archive->WriteFloat(mCirclingElevationOffset);
    archive->WriteFloat(mCirclingRadiusRatio);
    archive->WriteFloat(mRandomElevation);

    WriteTypedValue(*archive, mCombatState, ownerRef);

    archive->WriteUInt(mCombatStateTimeoutTick);
    archive->WriteInt(mSustainedTurnTicks);
    archive->WriteInt(mPreparationTick);
    archive->WriteInt(mUnusedSaveWord);

    WriteTypedValue(*archive, mPreviousVelocity, ownerRef);
    WriteTypedValue(*archive, mBodyTiltOffset, ownerRef);
    WriteTypedValue(*archive, mRecoilImpulse, ownerRef);
    WriteTypedValue(*archive, mWobbleOffset, ownerRef);
    WriteTypedValue(*archive, mWobbleVelocity, ownerRef);
    WriteTypedValue(*archive, mWobbleTarget, ownerRef);
    WriteTypedValue(*archive, mForce, ownerRef);
    WriteTypedValue(*archive, mTorque, ownerRef);
    WriteTypedValue(*archive, mRaisedPlatformUnit, ownerRef);

    archive->WriteFloat(mLayerTransitionTicks);

    WriteTypedValue(*archive, mLastTrans, ownerRef);
    WriteTypedValue(*archive, mCurTrans, ownerRef);
    WriteTypedValue(*archive, mReservation, ownerRef);

    archive->WriteBool(mHasDoneCallback);
    scfa::WriteRawPointer(archive, MakeTrackedRef(mEconomyRequest), scfa::TrackedPointerState::Owned, ownerRef);

    WriteTypedValue(*archive, mRepairConsumption, ownerRef);

    // Added in our engine implementation (replay keyframes): see
    // MemberDeserialize.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->Write(
        scfa::LookupRType(typeid(scfa::fastvector<WeakPtr<Entity>>)), &mRaisedPlatformCandidates, ownerRef
      );
    }
  }

  /**
   * Samples map elevation at one target point and clamps upward to water level
   * when water is enabled.
   */
  void CUnitMotion::ReCalcCurTargetElevation(
    const moho::math::Vector3f& targetPosition
  )
  {
    STIMap* const mapData = mUnit->SimulationRef->mMapData;
    const CHeightField* const heightField = mapData->GetHeightField();

    float targetElevation = 0.0f;
    if (heightField != nullptr) {
      targetElevation = heightField->GetElevation(targetPosition.x, targetPosition.z);
    }

    const float targetWaterElevation =
      mapData->GetWaterElevationAt(targetPosition.x, targetPosition.z); // Added in our engine implementation
    if (targetWaterElevation > targetElevation) {
      targetElevation = targetWaterElevation;
    }

    mTargetElevation = targetElevation;
  }

  /**
   * Arms stop mode, optionally retargets to a hold position, and clears active
   * path waypoint pointers/state.
   */
  void CUnitMotion::Stop(
    const moho::math::Vector3f* const holdPosition
  )
  {
    Unit* const unit = mUnit;
    mStopRequested = 1;

    if (
      unit->mIsAir && !unit->IsUnitState(UNITSTATE_TransportUnloading) &&
      !unit->IsUnitState(UNITSTATE_TransportLoading) && !unit->IsUnitState(UNITSTATE_Ferrying)
    ) {
      mLayer = LAYER_Air;
    }

    if (holdPosition) {
      mTargetPosition = *holdPosition;
    } else if (mAlwaysUseTopSpeed == 0u) {
      mTargetPosition = unit->GetPosition();
    } else {
      moho::math::Vector3f normalizedVelocity{};
      (void)NormalizeVectorInto(&normalizedVelocity, mVelocity);
      mTargetPosition = unit->GetPosition() + (normalizedVelocity * kStopLookAheadDistance);
    }

    mUnusedSaveWord = 0;
    mNextWaypoint = nullptr;
    mFollowingWaypoint = nullptr;
  }

  /**
   * Copies and normalizes one requested facing vector into formation-facing.
   */
  void CUnitMotion::SetFacing(
    const moho::math::Vector3f& facing
  )
  {
    mFormationVec = facing;
    moho::math::Vector3f::Normalize(&mFormationVec);
  }

  /**
   * Sets target position with a zero steering vector and no forced layer.
   */
  void CUnitMotion::SetTarget(
    const moho::math::Vector3f& target
  )
  {
    const moho::math::Vector3f zeroSteeringVector{};
    SetTarget(target, zeroSteeringVector, LAYER_None);
  }

  /**
   * Writes target/steering state, clamps target inside map bounds, clears vertical transition unit-state bits for air
   * blueprints, and resets local reservation rect ownership.
   */
  void CUnitMotion::SetTarget(
    const moho::math::Vector3f& target,
    const moho::math::Vector3f& steeringVector,
    const ELayer layer
  )
  {
    mStopRequested = 0;
    mTargetPosition = target;

    Unit* const unit = mUnit;
    Sim* const sim = unit->SimulationRef;
    STIMap* const mapData = sim ? sim->mMapData : nullptr;

    std::int32_t minX = 0;
    std::int32_t minZ = 0;
    std::int32_t maxX = 0;
    std::int32_t maxZ = 0;
    if (unit->ArmyRef && unit->ArmyRef->UseWholeMap()) {
      const CHeightField* const heightField = mapData ? mapData->GetHeightField() : nullptr;
      maxX = heightField ? (heightField->width - 1) : 0;
      maxZ = heightField ? (heightField->height - 1) : 0;
    } else if (mapData) {
      minX = mapData->mPlayableRect.x0;
      minZ = mapData->mPlayableRect.z0;
      maxX = mapData->mPlayableRect.x1;
      maxZ = mapData->mPlayableRect.z1;
    }

    mTargetPosition.x = std::clamp(mTargetPosition.x, static_cast<float>(minX), static_cast<float>(maxX));
    mTargetPosition.z = std::clamp(mTargetPosition.z, static_cast<float>(minZ), static_cast<float>(maxZ));

    if (layer != LAYER_None) {
      mLayer = layer;
    }

    if (!HasQueuedHeadCommand(unit->CommandQueue) && sim) {
      mPreparationTick = static_cast<std::int32_t>(sim->mCurTick);
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint && blueprint->Air.CanFly != 0u) {
      SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~kVerticalMotionStateMask);
    }

    moho::math::Vector3f normalizedSteeringVector = steeringVector;
    if (
      IsVector3fBinaryZero(normalizedSteeringVector) ||
      moho::math::Vector3f::Normalize(&normalizedSteeringVector) == 0.0f
    ) {
      if (blueprint && blueprint->Air.CanFly != 0u) {
        const moho::math::Vector3f currentPosition = unit->GetPosition();
        const float deltaX = target.x - currentPosition.x;
        const float deltaZ = target.z - currentPosition.z;
        const float planarDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
        if (planarDistance > blueprint->Air.StartTurnDistance) {
          if (planarDistance == 0.0f) {
            const float maxFloat = std::numeric_limits<float>::max();
            mFormationVec.x = maxFloat;
            mFormationVec.y = maxFloat;
            mFormationVec.z = maxFloat;
          } else {
            const float inverseDistance = 1.0f / planarDistance;
            mFormationVec.x = deltaX * inverseDistance;
            mFormationVec.y = 0.0f;
            mFormationVec.z = deltaZ * inverseDistance;
          }
        }
      } else {
        mFormationVec = steeringVector;
      }
    } else {
      mFormationVec = normalizedSteeringVector;
    }

    if (
      unit->mReservedOgridRect.x0 == mReservationMinX && unit->mReservedOgridRect.z0 == mReservationMinZ &&
      unit->mReservedOgridRect.x1 == mReservationMaxX && unit->mReservedOgridRect.z1 == mReservationMaxZ
    ) {
      unit->FreeOgridRect();
    }

    mReservationMinX = 0;
    mReservationMinZ = 0;
    mReservationMaxX = 0;
    mReservationMaxZ = 0;
  }

  /**
   * Applies sub<->water vertical-transition side effects and writes one new
   * target layer lane.
   */
  void CUnitMotion::SetNewTargetLayer(
    const ELayer newLayer
  )
  {
    Unit* const unit = mUnit;
    const ELayer oldLayer = unit->mVarDat.mLayerMask;

    if (oldLayer == LAYER_Sub) {
      if (newLayer == LAYER_Water) {
        SIM_SharedWrite(
          unit->mUnitVarDat.mUnitStates,
          unit->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_MovingUp))
        );

        const EUnitMotionVertEvent previousEvent = mVertEvent;
        if (previousEvent != UMVE_Up) {
          const char* oldEventName = UnitMotionVertEventToScriptString(previousEvent);
          const char* newEventName = UnitMotionVertEventToScriptString(UMVE_Up);
          mVertEvent = UMVE_Up;
          unit->CallbackStr("OnMotionVertEventChange", &newEventName, &oldEventName);
          mLayer = LAYER_Water;
          return;
        }
      }
    } else if (oldLayer == LAYER_Water && newLayer == LAYER_Sub) {
      SIM_SharedWrite(
        unit->mUnitVarDat.mUnitStates,
        unit->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_MovingDown))
      );
      SetMotionVertEvent(UMVE_Down);
    }

    mLayer = newLayer;
  }

  /**
   * Normalizes one pending orientation quaternion, warns on invalid move
   * payload lanes, writes pending transform, and emits one sim move log line.
   */
  void CUnitMotion::MoveTo(
    VTransform& transform,
    const float timeStep
  )
  {
    NormalizeQuatInPlace(&transform.orient_);

    const float pendingVelocityScale = 1.0f / timeStep;
    const float orientationNormDelta = platform::Abs(moho::math::Quaternionf::LengthSq(transform.orient_) - 1.0f);
    if (!IsValidVector3f(transform.pos_) || orientationNormDelta >= kMoveToQuatUnitTolerance) {
      scfa::Logf("Unit %s is trying to go to a nonexistent position", mUnit->GetBlueprint()->mBlueprintId.c_str());
    }

    Entity& entity = *static_cast<Entity*>(mUnit);
    entity.SetPendingTransform(transform, pendingVelocityScale);
    mUnit->SimulationRef->Logf("  MoveTo(<%7.2f,%7.2f,%7.2f>)\n", transform.pos_.x, transform.pos_.y, transform.pos_.z);
  }

  /**
   * Writes immediate transform warp through owning unit/entity lanes, updates current target/elevation collision paths,
   * and forces land-collision processing when the owner is on land layer.
   */
  void CUnitMotion::Warp(
    const VTransform& transform
  )
  {
    if (mUnit == nullptr) {
      return;
    }

    Entity& entity = *static_cast<Entity*>(mUnit);
    entity.SetPendingTransform(transform, 1.0f);
    entity.AdvanceCoords();
    entity.AdvanceCoords();

    const moho::math::Vector3f zeroSteering{};
    SetTarget(transform.pos_, zeroSteering, LAYER_None);
    ReCalcCurTargetElevation(transform.pos_);
    // Binary calls ProcessSurfaceCollisionFromLastMove here, immediately
    // resolving surface collisions against the newly warped position and
    // rebuilding the raised-platform candidate list.
    ProcessSurfaceCollisionFromLastMove();

    if (mUnit->mVarDat.mLayerMask == LAYER_Land) {
      mProcessSurfaceCollision = true;
    }
  }

  /**
   * Resolves owner physics-body state and overwrites velocity/orientation lanes.
   */
  void CUnitMotion::SetImmediateVelocity(
    const moho::math::Vector3f& velocity,
    const moho::math::Quaternionf& orientation
  )
  {
    Entity& entity = *static_cast<Entity*>(mUnit);
    SPhysBody* const body = entity.GetPhysBody(false);
    if (body == nullptr) {
      return;
    }

    body->mVelocity = velocity;
    body->mOrientation = orientation;
  }

  /**
   * Projects requested recoil impulse onto current unit forward lane and adds
   * a damped residual into `mRecoilImpulse`.
   */
  void CUnitMotion::AddRecoilImpulse(
    const moho::math::Vector3f& impulse
  )
  {
    if (mUnit == nullptr) {
      return;
    }

    // The unit's `mVarDat.mCurTransform`, whose orientation leads the transform.
    const moho::math::Quaternionf& orientation = mUnit->mVarDat.mCurTransform.orient_;

    moho::math::Vector3f forward{};
    forward.x = ((orientation.x * orientation.z) + (orientation.w * orientation.y)) * 2.0f;
    forward.y = ((orientation.y * orientation.z) - (orientation.w * orientation.x)) * 2.0f;
    forward.z = 1.0f - (((orientation.x * orientation.x) + (orientation.y * orientation.y)) * 2.0f);

    const moho::math::Vector3f alignedImpulse = ProjectVectorOntoAxis(forward, impulse);

    mRecoilImpulse.x += (impulse.x - alignedImpulse.x) * kRecoilImpulseBlendFactor;
    mRecoilImpulse.y += (impulse.y - alignedImpulse.y) * kRecoilImpulseBlendFactor;
    mRecoilImpulse.z += (impulse.z - alignedImpulse.z) * kRecoilImpulseBlendFactor;
  }

  /**
   * Applies one impulse into owner motion lanes; airborne units update body velocity directly, while non-air units
   * blend steering state and can force one ballistic transition with randomized angular impulse.
   */
  void CUnitMotion::AddImpulse(
    const moho::math::Vector3f& impulse,
    const bool transitionToBallistic
  )
  {
    Unit* const unit = mUnit;
    if (unit->IsDead() || unit->IsBeingBuilt()) {
      return;
    }

    SPhysBody* const body = static_cast<Entity*>(unit)->GetPhysBody(false);
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint->Physics.MotionType == RULEUMT_Air) {
      ApplyImpulseToBodyVelocity(*body, impulse);
      return;
    }

    if (IsMoving()) {
      mInStateTransition = true;
    }

    surface_motion::BlendImpulse(mVelocity, mAcceleration, impulse);

    if (transitionToBallistic) {
      CRandomStream* const random = unit->SimulationRef->mRngState;
      body->SetTransform(unit->GetTransform());

      const float xRange = ClampBallisticAngularRange(body->mInvInertiaTensor.x);
      const float yRange = ClampBallisticAngularRange(body->mInvInertiaTensor.y);
      const float zRange = ClampBallisticAngularRange(body->mInvInertiaTensor.z);

      const moho::math::Vector3f localAngularImpulse{
        random->FRand(platform::Minus(xRange), xRange) / body->mInvInertiaTensor.x,
        random->FRand(platform::Minus(yRange), yRange) / body->mInvInertiaTensor.y,
        random->FRand(platform::Minus(zRange), zRange) / body->mInvInertiaTensor.z,
      };

      MultQuadVec(&mTorque, &localAngularImpulse, &body->mOrientation);

      unit->SetCurrentLayer(LAYER_Air);
      SetMotionState(kUnitMotionStateBallistic);

      ApplyImpulseToBodyVelocity(*body, impulse);

      VTransform pendingTransform(unit->GetTransform());
      const moho::math::Vector3f& currentPosition = unit->GetPosition();
      constexpr float kPendingTransformVelocityScale = 0.1f;

      pendingTransform.pos_.x = currentPosition.x + (mVelocity.x * kPendingTransformVelocityScale);
      pendingTransform.pos_.y = currentPosition.y + (mVelocity.y * kPendingTransformVelocityScale);
      pendingTransform.pos_.z = currentPosition.z + (mVelocity.z * kPendingTransformVelocityScale);

      unit->SetPendingTransform(pendingTransform, 1.0f);
      unit->AdvanceCoords();

      mProcessSurfaceCollision = false;
      mIsBeingPushed = true;
      AI_WakeSteering(unit);
      return;
    }

    surface_motion::LimitPushedSpeed(mVelocity, mAcceleration, unit->mInfoCache.mFormationTopSpeed);

    mProcessSurfaceCollision = true;
    mIsBeingPushed = true;
    AI_WakeSteering(unit);
  }

  /**
   * Updates horizontal-motion event lane, emits callback, and refreshes intel
   * when entering the stopped event.
   */
  void CUnitMotion::SetMotionHorzEvent(
    const EUnitMotionHorzEvent event
  )
  {
    const EUnitMotionHorzEvent previousEvent = mHorzEvent;
    if (previousEvent == event) {
      return;
    }

    const char* oldEventName = UnitMotionHorzEventToScriptString(previousEvent);
    const char* newEventName = UnitMotionHorzEventToScriptString(event);
    mHorzEvent = event;

    mUnit->CallbackStr("OnMotionHorzEventChange", &newEventName, &oldEventName);
    if (mHorzEvent == kUnitMotionHorzEventStopped) {
      Entity& entity = *static_cast<Entity*>(mUnit);
      entity.UpdateIntel();
    }
  }

  /**
   * Updates vertical-motion event lane and emits change callback text.
   */
  void CUnitMotion::SetMotionVertEvent(
    const EUnitMotionVertEvent event
  )
  {
    const EUnitMotionVertEvent previousEvent = mVertEvent;
    if (previousEvent == event) {
      return;
    }

    const char* oldEventName = UnitMotionVertEventToScriptString(previousEvent);
    const char* newEventName = UnitMotionVertEventToScriptString(event);
    mVertEvent = event;
    mUnit->CallbackStr("OnMotionVertEventChange", &newEventName, &oldEventName);
  }

  /**
   * Stores the new turn event and, when it actually changed, reports it to the unit's script as
   * `OnMotionTurnEventChange(new, old)`.
   */
  void CUnitMotion::SetMotionTurnEvent(
    const EUnitMotionTurnEvent event
  )
  {
    (void)event;
  }

  /**
   * Updates motion-state lane and emits `OnMotionStateChange` callback text.
   */
  void CUnitMotion::SetMotionState(
    const EUnitMotionState state
  )
  {
    const EUnitMotionState previousState = mMotionState;
    if (previousState == state) {
      return;
    }

    const char* oldStateName = UnitMotionStateToScriptString(previousState);
    const char* newStateName = UnitMotionStateToScriptString(state);
    mMotionState = state;
    mUnit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
  }

  /**
   * Switches motion state to attached and normalizes horizontal/vertical event
   * lanes to stopped/top with callback side effects.
   */
  void CUnitMotion::NotifyAttached(
    const SEntAttachInfo& attachInfo
  )
  {
    (void)attachInfo;

    constexpr EUnitMotionState kUnitMotionStateAttached = static_cast<EUnitMotionState>(1);
    constexpr EUnitMotionVertEvent kUnitMotionVertEventTop = static_cast<EUnitMotionVertEvent>(1);

    SetMotionState(kUnitMotionStateAttached);
    SetMotionHorzEvent(kUnitMotionHorzEventStopped);
    SetMotionVertEvent(kUnitMotionVertEventTop);
  }

  /**
   * Computes one detach-forward impulse from parent orientation, retargets unit motion, updates motion/layer script
   * callbacks, and re-enables surface collision processing.
   */
  void CUnitMotion::NotifyDetached(
    Entity* const detachedFromEntity,
    const bool skipBallistic
  )
  {
    const moho::math::Vector3f detachForward = moho::QuatForwardAxis(detachedFromEntity->mVarDat.mCurTransform.orient_);

    Unit* const unit = mUnit;
    const moho::math::Vector3f unitPosition = unit->GetPosition();

    const moho::math::Vector3f newTarget{
      unitPosition.x - detachForward.x,
      unitPosition.y - detachForward.y,
      unitPosition.z - detachForward.z,
    };

    const moho::math::Vector3f zeroSteering{};
    SetTarget(newTarget, zeroSteering, LAYER_None);

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint && blueprint->Air.CanFly == 0u && !skipBallistic) {
      const EUnitMotionState previousState = mMotionState;
      if (previousState != kUnitMotionStateBallistic) {
        const char* newStateName = UnitMotionStateToScriptString(kUnitMotionStateBallistic);
        const char* oldStateName = UnitMotionStateToScriptString(previousState);
        mMotionState = kUnitMotionStateBallistic;
        unit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
      }
    } else {
      const EUnitMotionState previousState = mMotionState;
      if (previousState != kUnitMotionStateNone) {
        const char* newStateName = UnitMotionStateToScriptString(kUnitMotionStateNone);
        const char* oldStateName = UnitMotionStateToScriptString(previousState);
        mMotionState = kUnitMotionStateNone;
        unit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
      }

      if (skipBallistic) {
        mProcessSurfaceCollision = true;
        return;
      }
    }

    const ELayer oldLayer = unit->mVarDat.mLayerMask;
    unit->mVarDat.mLayerMask = LAYER_Air;
    if (oldLayer != LAYER_Air) {
      UNIT_NoteSeenInput(*unit);
      const char* newLayerName = Entity::LayerToString(LAYER_Air);
      const char* oldLayerName = (static_cast<std::uint32_t>(oldLayer) > static_cast<std::uint32_t>(LAYER_Orbit))
        ? ""
        : Entity::LayerToString(oldLayer);
      unit->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
    }

    mProcessSurfaceCollision = true;
  }

  /**
   * Returns true when target-layer criteria and planar-distance tolerance checks
   * report that this motion already reached its target.
   */
  bool CUnitMotion::AtTarget() const
  {
    const Unit* const unit = mUnit;
    if (mLayer != LAYER_None && unit->mVarDat.mLayerMask != mLayer) {
      return false;
    }

    const moho::math::Vector3f currentPosition = unit->GetPosition();
    const float deltaX = mTargetPosition.x - currentPosition.x;
    const float deltaZ = mTargetPosition.z - currentPosition.z;
    const float planarDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));

    float targetTolerance = kAtTargetBaseTolerance;
    if (mAlwaysUseTopSpeed != 0u) {
      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      if (blueprint) {
        const float speedMult = std::as_const(*unit).GetAttributes().moveSpeedMult;
        float speedTolerance = 0.0f;
        if (blueprint->Air.CanFly != 0u) {
          speedTolerance = blueprint->Air.MaxAirspeed * speedMult;
          if (blueprint->Air.Winged == 0u) {
            speedTolerance *= kNonWingedSpeedScale;
          }
        } else {
          speedTolerance = blueprint->Physics.MaxSpeed * speedMult;
          speedTolerance *= kNonWingedSpeedScale;
        }

        if (speedTolerance > kAtTargetBaseTolerance) {
          targetTolerance = speedTolerance;
        }
      }
    }

    if (targetTolerance < planarDistance) {
      if (mVertEvent != UMVE_Hover && (mVertEvent != UMVE_Bottom || mHeight == scfa::pInf)) {
        return false;
      }
    }

    return true;
  }

  /**
   * Returns true from physics-body speed for flying units, otherwise from
   * spline waypoint presence.
   */
  bool CUnitMotion::IsMoving() const
  {
    if (mUnit->GetBlueprint()->Air.CanFly != 0u) {
      SPhysBody* const body = static_cast<Entity*>(mUnit)->GetPhysBody(false);
      const float speed = std::sqrt(
        (body->mVelocity.x * body->mVelocity.x) + (body->mVelocity.y * body->mVelocity.y) +
        (body->mVelocity.z * body->mVelocity.z)
      );
      return speed > 0.001f;
    }

    return mNextWaypoint != nullptr;
  }

  /**
   * Copies current velocity into caller-provided output storage.
   */
  moho::math::Vector3f* CUnitMotion::GetVelocity(
    moho::math::Vector3f* const outVelocity
  ) const
  {
    if (outVelocity == nullptr) {
      return nullptr;
    }

    *outVelocity = mVelocity;
    return outVelocity;
  }

  /**
   * Validates the owner unit's current layer against blueprint motion type.
   */
  bool CUnitMotion::IsOnValidLayer() const
  {
    return surface_motion::IsLayerValidFor(mUnit->mVarDat.mLayerMask, mUnit->GetBlueprint()->Physics.MotionType);
  }

  /**
   * Resolves current air-path elevation from carrier-mode and relative-height
   * lanes using the owner's elevation attribute.
   */
  float CUnitMotion::GetElevation() const
  {
    constexpr float kCarrierRelativeHeightScale = 0.25f;

    const float ownerElevation = std::as_const(*mUnit).GetAttributes().spawnElevationOffset;
    if (mCarrierEvent != kUnitMotionCarrierEventRelativeHeight) {
      return ownerElevation + mRandomElevation;
    }

    if (mHeight == scfa::pInf) {
      return ownerElevation * kCarrierRelativeHeightScale;
    }

    if (!(mHeight > mUnit->GetPosition().y)) {
      return ownerElevation * kCarrierRelativeHeightScale;
    }

    return mHeight - mTargetElevation;
  }

  /**
   * Returns true when transport-hover constraints require remaining airborne
   * rather than landing.
   */
  bool CUnitMotion::ShouldHoverInsteadOfLand() const
  {
    if (mUnit->GetBlueprint()->Air.TransportHoverHeight <= 0.0f) {
      return false;
    }

    if (mUnit->IsUnitState(UNITSTATE_TransportLoading)) {
      return true;
    }

    IAiTransport* const transport = mUnit->AiTransport;
    if (transport == nullptr) {
      return false;
    }

    const EntitySetTemplate<Unit> loadedUnits = transport->TransportGetLoadedUnits(false);
    return loadedUnits.begin() != loadedUnits.end();
  }

  /**
   * See the header.
   */
  void CUnitMotion::CalcMoveHover(
    VTransform& transform,
    float* const outMoveDistance
  )
  {
    const bool moveSucceeded = mUnit->IsDead() ? false : CalcMoveCommon(transform, outMoveDistance);

    const RUnitBlueprintPhysics& physics = mUnit->GetBlueprint()->Physics;
#if SCFA_ARCH_64BIT                                   // sim_UnitTicksAheadHover
    gUnitsMoved += sim_UnitTicksAheadHover ? 1u : 0u; // one that stands sways, too
#endif

    if (moveSucceeded || mProcessSurfaceCollision) {
      FindIntersectingRaisedPlatform();
    }

    surface_motion::LeanIntoAcceleration(physics, mAcceleration, mBodyTiltOffset);

    // Re-roll the wobble target every fifth tick, in the horizontal plane only.
    Sim* const sim = mUnit->SimulationRef;
    if ((sim->mCurTick % surface_motion::kHoverWobbleReRollPeriodTicks) == 0u) {
      DrawWobbleTarget(sim->mRngState->twister, physics, mWobbleTarget);
    }

    surface_motion::WobbleToward(physics, mWobbleTarget, mWobbleOffset, mWobbleVelocity);

    // A teleporting hull keeps whatever height the teleport gave it unless a
    // surface collision still has to be resolved.
    if (!mUnit->IsUnitState(UNITSTATE_Teleporting) || mProcessSurfaceCollision) {
      transform = SnapToGround(transform);
    }

    mProcessSurfaceCollision = false;
    ProcessCommonMotionState(moveSucceeded);
  }

  /**
   * see header.
   */
  void CUnitMotion::DrawWobbleTarget(
    CMersenneTwister& twister,
    const RUnitBlueprintPhysics& physics,
    moho::math::Vector3f& target
  )
  {
    const float amplitude = physics.WobbleFactor;
    target.x = RandomInRange(twister, platform::Minus(amplitude), amplitude);
    target.z = RandomInRange(twister, platform::Minus(amplitude), amplitude);
  }

  /**
   * Runs one land move step via `CalcMoveCommon`, applies forced or deferred
   * ground snap/raised-platform resolution, and updates common motion events.
   */
  void CUnitMotion::CalcMoveLand(
    VTransform& transform,
    float* const outMoveDistance
  )
  {
    bool moveSucceeded = false;
    bool forceGroundResolution = false;

    if (!mUnit->IsDead()) {
      moveSucceeded = CalcMoveCommon(transform, outMoveDistance);
      if (moveSucceeded && !mUnit->IsUnitState(UNITSTATE_Teleporting)) {
        forceGroundResolution = true;
      }
    }

    if (forceGroundResolution || mProcessSurfaceCollision) {
      FindIntersectingRaisedPlatform();
      transform = SnapToGround(transform);
      mProcessSurfaceCollision = false;
    }

    ProcessCommonMotionState(moveSucceeded);
  }

  /**
   * Runs one water move step through `CalcMoveCommon`, applies dive/surface
   * transitions and water snap, and updates common horizontal motion events.
   */
  void CUnitMotion::CalcMoveWater(
    VTransform& transform,
    float* const outMoveDistance
  )
  {
    bool moveSucceeded = false;
    if (!mUnit->IsDead()) {
      moveSucceeded = CalcMoveCommon(transform, outMoveDistance);
    }

    const bool transitionUpdated = HandleDivingAndSurfacing();
    if (moveSucceeded) {
      Unit* const previousPlatform = mRaisedPlatformUnit.GetObjectPtr();
      FindIntersectingRaisedPlatform();

      if (previousPlatform != nullptr && mRaisedPlatformUnit.GetObjectPtr() == nullptr) {
        const char* newLayerName = Entity::LayerToString(LAYER_Water);
        const char* oldLayerName = Entity::LayerToString(LAYER_Land);
        mUnit->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
      }
    }

    // The settling test reads the roll-hack vector, not the velocity,
    // so a stopped hull keeps snapping while its roll still settles.
    const float speedSq = (mDiveRoll.x * mDiveRoll.x) + (mDiveRoll.y * mDiveRoll.y) + (mDiveRoll.z * mDiveRoll.z);
    if (moveSucceeded || transitionUpdated || speedSq > 0.000001f) {
      transform = SnapToWater(transform);
    }

    ProcessCommonMotionState(moveSucceeded);
  }

  /**
   * see header.
   */
  void CUnitMotion::CalcMoveBallistic(
    VTransform& transform,
    float* const outMoveDistance
  )
  {
    constexpr float kGravityTickScale = 0x1.47ae16p-7f;
    constexpr float kSpinIntegrationDt = 0.1f;
    constexpr float kUprightMinCosine = 0.667f;
    constexpr float kFootprintHalfExtentScale = 0.5f;
    constexpr float kMinMoveDistanceFraction = 0.001f;

    Unit* const unit = mUnit;
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const bool isAmphibious = (blueprint->Physics.MotionType == RULEUMT_Amphibious);

    SPhysBody* const physBody = unit->GetPhysBody();
    const moho::math::Vector3f velocity = unit->GetVelocity();
    const moho::math::Vector3f& gravity = unit->SimulationRef->mPhysConstants->mGravity;

    const moho::math::Vector3f newVelocity{
      velocity.x + (gravity.x * kGravityTickScale),
      velocity.y + (gravity.y * kGravityTickScale),
      velocity.z + (gravity.z * kGravityTickScale)
    };

    const moho::math::Vector3f currentPos = transform.pos_;
    const moho::math::Vector3f predictedPos{
      currentPos.x + newVelocity.x, currentPos.y + newVelocity.y, currentPos.z + newVelocity.z
    };

    const moho::math::Segment3f moveSegment = moho::math::MakeSegment3fFromEndpoints(currentPos, predictedPos);
    const float segmentLength = moveSegment.Extent * 2.0f;

    // Physics-body free-fall/spin step, gated on a stored angular impulse -
    // moho::math::Vector3f::Compare (FAF-mod) returns true when the operands
    // DIFFER, so this only runs when mTorque != 0.
    if (mTorque != moho::math::Vector3f::ZERO) {
      physBody->IntegrateFreefallStep(moho::math::Vector3f::ZERO, kSpinIntegrationDt, mTorque);
      transform.orient_ = physBody->mOrientation;
    }

    // Its result is unconditionally overwritten (by hitResult below) before any
    // read, with no other consumer anywhere in this function - confirmed dead
    // and elided here; nothing observable depends on it.

    STIMap* const mapData = unit->SimulationRef->mMapData;

    CGeomHitResult hitResult{};
    hitResult.distance = scfa::NaN;
    hitResult.v1 = scfa::NaN;

    GeomLine3 moveLine{};
    moveLine.pos = moho::math::Vector3f{
      moveSegment.Origin.x - (moveSegment.Direction.x * moveSegment.Extent),
      moveSegment.Origin.y - (moveSegment.Direction.y * moveSegment.Extent),
      moveSegment.Origin.z - (moveSegment.Direction.z * moveSegment.Extent)
    };
    moveLine.dir = moveSegment.Direction;
    moveLine.closest = 0.0f;
    moveLine.farthest = segmentLength;

    moho::math::Vector3f hitPoint{};
    if (isAmphibious) {
      // Amphibious units ray-cast the raw terrain only (water is not a hit
      // surface for them).
      hitPoint = mapData->GetHeightField()->Intersection(moveLine, &hitResult);
      (void)IsValidVector3f(hitPoint);
    } else {
      CColHitResult surfaceHit{};
      surfaceHit.distance = hitResult.distance;
      surfaceHit.v1 = hitResult.v1;
      hitPoint = mapData->SurfaceIntersection(moveLine, &surfaceHit);
      hitResult.distance = surfaceHit.distance;
      hitResult.v1 = surfaceHit.v1;
    }

    // Added in our engine implementation (water bodies): the level where the unit is; a hit point
    // takes its own below.
    const float waterElevation = mapData->GetWaterElevationAt(currentPos.x, currentPos.z);
    const float groundElevationAtCurrentPos = mapData->GetHeightField()->GetElevation(currentPos.x, currentPos.z);

    const ELayer oldLayer = unit->mVarDat.mLayerMask;

    moho::math::Vector3f newPos = predictedPos;
    float moveDistanceFraction = 1.0f;

    if (!IsValidVector3f(hitPoint)) {
      // No usable hit point: classify purely from ground/water elevation vs
      // the unit's current (pre-move) height.
      if (isAmphibious) {
        if (groundElevationAtCurrentPos >= currentPos.y) {
          unit->SetCurrentLayer(waterElevation > groundElevationAtCurrentPos ? LAYER_Seabed : LAYER_Land);
        }
      } else if (waterElevation >= currentPos.y) {
        unit->SetCurrentLayer(LAYER_Water);
      } else if (groundElevationAtCurrentPos >= currentPos.y) {
        unit->SetCurrentLayer(LAYER_Land);
      }
    } else {
      newPos = hitPoint;
      moveDistanceFraction = hitResult.distance / segmentLength;

      if (mapData->GetWaterElevationAt(hitPoint.x, hitPoint.z) >= hitPoint.y) {
        unit->SetCurrentLayer(isAmphibious ? LAYER_Seabed : LAYER_Water);
      } else {
        // This transition bypasses Entity::SetCurrentLayer() - direct field
        // write plus a hand-inlined OnLayerChange callback (every OTHER
        // transition in this function goes through the virtual setter).
        const ELayer previousLayer = unit->mVarDat.mLayerMask;
        unit->mVarDat.mLayerMask = LAYER_Land;
        if (previousLayer != LAYER_Land) {
          UNIT_NoteSeenInput(*unit);
          const char* oldLayerName =
            (static_cast<std::uint32_t>(previousLayer) > static_cast<std::uint32_t>(LAYER_Orbit))
            ? ""
            : Entity::LayerToString(previousLayer);
          const char* newLayerName = Entity::LayerToString(LAYER_Land);
          unit->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
        }
      }
    }

    // Everything below only runs on the tick the layer actually changed.
    if (oldLayer != unit->mVarDat.mLayerMask) {
      if (!unit->IsDead()) {
        const SFootprint& footprint = unit->GetFootprint();
        SOCellPos cellPos{};
        // `fld; fistp` -- rounded, then the low word.
        cellPos.x =
          static_cast<std::int16_t>(fa::RoundToInt(currentPos.x - (footprint.mSizeX * kFootprintHalfExtentScale)));
        cellPos.z =
          static_cast<std::int16_t>(fa::RoundToInt(currentPos.z - (footprint.mSizeZ * kFootprintHalfExtentScale)));

        COGrid* const oGrid = unit->SimulationRef->mOGrid;
        EOccupancyCaps mobileCaps = OCCUPY_MobileCheck(footprint, *mapData, cellPos);
        if (unit->mVarDat.mLayerMask == LAYER_Water) {
          mobileCaps =
            static_cast<EOccupancyCaps>(std::to_underlying(mobileCaps) & ~std::to_underlying(EOccupancyCaps::OC_SUB));
        }
        const EOccupancyCaps fitCaps = OCCUPY_FootprintFits(*oGrid, cellPos, footprint, mobileCaps);

        bool shouldKill = (fitCaps == static_cast<EOccupancyCaps>(0));
        if (!shouldKill) {
          const scfa::Rect2i& playableRect = mapData->mPlayableRect;
          const moho::math::Vector3f& entityPos = unit->mVarDat.mCurTransform.pos_;
          const moho::math::Quaternionf& liveOrient = unit->GetTransform().orient_;
          const float uprightCosine = 1.0f - (2.0f * ((liveOrient.x * liveOrient.x) + (liveOrient.z * liveOrient.z)));

          if (
            static_cast<float>(playableRect.x0) > entityPos.x || static_cast<float>(playableRect.z0) > entityPos.z ||
            entityPos.x > static_cast<float>(playableRect.x1) || entityPos.z > static_cast<float>(playableRect.z1) ||
            uprightCosine < kUprightMinCosine
          ) {
            shouldKill = true;
          }
        }
        if (shouldKill) {
          unit->Kill(nullptr, "", 0.0f);
        }
      }

      if (!unit->IsDead()) {
        const EUnitMotionState currentState = mMotionState;
        if (currentState != kUnitMotionStateNone) {
          const char* oldStateName = UnitMotionStateToScriptString(currentState);
          const char* newStateName = UnitMotionStateToScriptString(kUnitMotionStateNone);
          mMotionState = kUnitMotionStateNone;
          unit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
        }
      } else {
        const char* impactSurface = (unit->mVarDat.mLayerMask == LAYER_Land) ? "Terrain" : "Water";
        unit->CallbackStr("OnImpact", &impactSurface);
        // A wreck that falls into the sea (an aircraft shot down) splashes where it lands, by what it cost (render
        // only: nothing feeds back).
        if (unit->mVarDat.mLayerMask != LAYER_Land) {
          if (const RUnitBlueprint* const impactBlueprint = unit->GetBlueprint(); impactBlueprint != nullptr) {
            SimWaterUnitDeath(
              newPos.x, newPos.y, newPos.z, impactBlueprint->Economy.BuildCostMass, unit->GetArmyIndex()
            );
          }
        }

        const EUnitMotionState currentState = mMotionState;
        if (currentState != kUnitMotionStateCrashed) {
          const char* oldStateName = UnitMotionStateToScriptString(currentState);
          const char* newStateName = UnitMotionStateToScriptString(kUnitMotionStateCrashed);
          mMotionState = kUnitMotionStateCrashed;
          unit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
        }
      }
    }

    transform.pos_ = newPos;
    *outMoveDistance =
      (moveDistanceFraction >= kMinMoveDistanceFraction) ? moveDistanceFraction : kMinMoveDistanceFraction;
  }

  /**
   * Updates horizontal movement event state from move-success and speed/target
   * proximity checks.
   */
  void CUnitMotion::ProcessCommonMotionState(
    const bool moveSucceeded
  )
  {
    if (!moveSucceeded) {
      if (mHorzEvent != kUnitMotionHorzEventStopped) {
        SetMotionHorzEvent(kUnitMotionHorzEventStopped);
      }
      return;
    }

    const Unit& unit = *mUnit;
    SetMotionHorzEvent(
      surface_motion::HorzEventAfterStep(
        mHorzEvent,
        mVelocity,
        unit.mInfoCache.mFormationTopSpeed,
        unit.GetPosition(),
        mTargetPosition,
        unit.GetAttributes().moveSpeedMult,
        unit.GetBlueprint()->Physics.MaxSpeed,
        mNextWaypoint != nullptr && mNextWaypoint->mState == PPS_1
      )
    );
  }

  /**
   * Scans nearby weak unit candidates and keeps the closest alive unit whose
   * blueprint defines raised platforms.
   */
  void CUnitMotion::FindIntersectingRaisedPlatform()
  {
    mRaisedPlatformUnit.ResetFromObject(nullptr);

    // The candidate slots hold weak references to the *entities* the collision
    // grid returned, not to units: `ProcessSurfaceCollisionFromLastMove` builds
    // each node straight from `CollisionResult::sourceEntity` (Entity's
    // `WeakObject` base). A candidate may therefore be a Prop as
    // easily as a Unit, which is why the consumer dispatches `Entity::IsUnit()`
    // rather than casting.
    auto& candidates = mRaisedPlatformCandidates;
    if (
      candidates.start_ == nullptr || candidates.end_ == nullptr || candidates.end_ < candidates.start_ ||
      mUnit == nullptr
    ) {
      return;
    }

    const moho::math::Vector3f ownerPosition = mUnit->GetPosition();
    float nearestDistanceSq = scfa::pInf;

    for (const WeakPtr<Entity>& candidate : candidates) {
      // The slot holds an Entity. Props collide here too on the staggered beat,
      // and this null return is what filters them out; casting the slot
      // straight to `Unit*` instead type-confuses every non-unit candidate and
      // reads its blueprint through the wrong vtable.
      Entity* const candidateEntity = candidate.GetObjectPtr();
      if (candidateEntity == nullptr) {
        continue;
      }

      Unit* const platformUnit = candidateEntity->IsUnit();
      if (platformUnit == nullptr || platformUnit->IsMobile()) {
        continue;
      }

      const RUnitBlueprint* const platformBlueprint = platformUnit->GetBlueprint();
      if (platformBlueprint == nullptr || platformBlueprint->Physics.RaisedPlatforms.empty()) {
        continue;
      }

      const moho::math::Vector3f platformPosition = platformUnit->GetPosition();
      const float distanceSq = surface_motion::PlatformDistanceSq(ownerPosition, platformPosition);
      if (distanceSq < nearestDistanceSq) {
        nearestDistanceSq = distanceSq;
        mRaisedPlatformUnit.ResetFromObject(platformUnit);
      }
    }
  }

  /**
   * Added in our engine implementation (sim_MotionPrepass): the first half of `ProcessSurfaceCollisionFromLastMove`,
   * split out so a sim worker can build the same query ahead of the unit's turn.
   */
  bool CUnitMotion::SurfaceCollisionQuery(
    moho::math::Box3f& box,
    EEntityType& gatherFlags
  ) const
  {
    // Staggered prop-inclusion cadence: larger footprints also collide against
    // props, but only on the beat where the unit id and sim tick agree mod 5.
    // Cheap footprint gate first.
    constexpr float kHalfExtentScale = 0.5f;
    constexpr float kPropScanFootprintThreshold = 0.2f;
    constexpr std::uint32_t kPropScanTickPeriod = 5u;

    const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();

    // Only land/water surface units re-snap here: skip air, submerged, dead,
    // being-built, attached, can-fly, and actively-pushed units.
    const ELayer layer = mUnit->mVarDat.mLayerMask;
    if (
      layer == LAYER_Air || layer == LAYER_Sub || mUnit->IsDead() || mUnit->IsBeingBuilt() ||
      mUnit->IsUnitState(UNITSTATE_Attached) || blueprint->Air.CanFly != 0u || mIsBeingPushed
    ) {
      return false;
    }

    // Oriented collision box over the unit footprint: half-extents are
    // (sizeX/2, sizeY, sizeZ/2) — the vertical extent is the full blueprint
    // height.
    moho::math::Vector3f halfExtents{};
    halfExtents.x = blueprint->mSizeX * kHalfExtentScale;
    halfExtents.y = blueprint->mSizeY;
    halfExtents.z = blueprint->mSizeZ * kHalfExtentScale;

    BuildOrientedBoxFromTransform(mUnit->GetTransform(), &box, halfExtents);

    // Gather colliders in the box: units always, and props too on the staggered
    // beat for larger units.
    const Sim* const sim = mUnit->SimulationRef;
    const bool includeProps = (blueprint->mSizeX * blueprint->mSizeZ) > kPropScanFootprintThreshold &&
      (static_cast<std::uint32_t>(mUnit->GetEntityId()) % kPropScanTickPeriod) == (sim->mCurTick % kPropScanTickPeriod);
    gatherFlags = includeProps ? static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Prop) : ENTITYTYPE_Unit;
    return true;
  }

  /**
   * Rebuilds the raised-platform candidate list and resolves surface collisions
   * after the owner unit's last move (see header).
   */
  void CUnitMotion::ProcessSurfaceCollisionFromLastMove()
  {
#if SCFA_ARCH_64BIT // sim_UnitTicksAhead
    const int groundLayers = LAYER_Land | LAYER_Seabed | (sim_UnitTicksAheadNaval ? LAYER_Water | LAYER_Sub : 0);
    gUnitsMoved +=
      (mUnit->mVarDat.mLayerMask & groundLayers) != 0 && mUnit->GetBlueprint()->Physics.MotionType != RULEUMT_Hover
      ? 1u
      : 0u;
#endif
    // Clear the previous raised-platform candidate lane: unlink every weak node
    // from its owner chain, release escaped heap storage, and rebind to inline
    // storage.
    auto& candidates = mRaisedPlatformCandidates;
    candidates.ResetStorageToInline();

    moho::math::Box3f box{};
    EEntityType gatherFlags = ENTITYTYPE_Unit;
    if (!SurfaceCollisionQuery(box, gatherFlags)) {
      return;
    }

    Sim* const sim = mUnit->SimulationRef;
    scfa::core::FastVectorN<CollisionResult, 10> hits{};
#if SCFA_ARCH_64BIT
    MOTION_NoteQuery(*this);
    // Added in our engine implementation (sim_MotionPrepass): the gather a sim worker ran before this stage, when
    // nothing it read has changed since; else the gather runs here.
    if (!MOTION_TakeSurfaceHits(*this, gatherFlags, box, hits))
#endif
      sim->mOGrid->CollectEntitiesInBox(hits, gatherFlags, box);

    if (hits.begin() == hits.end()) {
      return;
    }

    // Resolve the physical collisions, then record every hit unit as a weak
    // raised-platform candidate. The push mirrors
    // Unit::mBlipsInRange: construct WeakPtr<Unit>(entity) and push_back it
    // through the FastVectorN weak-element grow lane.
    Sim::DoCollisionsFor(sim, mUnit, &hits);

    for (const CollisionResult& hit : hits) {
      // The node binds to the entity's own weak-link head; it is NOT narrowed
      // to a unit here -- see FindIntersectingRaisedPlatform, which does the
      // `Entity::IsUnit` dispatch when the list is consumed.
      candidates.push_back(WeakPtr<Entity>(hit.sourceEntity));
    }
  }

  /**
   * Applies per-tick dive/surface depth updates for moving up/down states and
   * finalizes the layer transition when the depth limit is reached.
   */
  bool CUnitMotion::HandleDivingAndSurfacing()
  {
    constexpr float kNoWaterElevation = -10000.0f;
    constexpr float kSurfaceClearance = 0.25f;
    constexpr float kDiveSpeedScale = 0.1f;
    constexpr float kDiveSpeedMinFactor = 0.1f;
    constexpr float kDiveCurveHalfPoint = 0.5f;
    constexpr float kPi = 3.1415927f;

    if (mUnit == nullptr) {
      return false;
    }

    float diveDepthLimit = std::as_const(*mUnit).GetAttributes().spawnElevationOffset;
    if (diveDepthLimit == 0.0f) {
      return false;
    }

    const bool movingUp = mUnit->IsUnitState(UNITSTATE_MovingUp);
    const bool movingDown = mUnit->IsUnitState(UNITSTATE_MovingDown);
    if (!movingUp && !movingDown) {
      mDivingSpeed = 0.0f;
      return false;
    }

    STIMap* const mapData = mUnit->SimulationRef->mMapData;
    const CHeightField* const heightField = mapData ? mapData->GetHeightField() : nullptr;
    const moho::math::Vector3f unitPosition = mUnit->GetPosition();
    const float terrainElevation =
      heightField ? heightField->GetElevation(unitPosition.x, unitPosition.z) : unitPosition.y;
    const float waterElevation = mapData ? mapData->GetWaterElevationAt(unitPosition.x, unitPosition.z)
                                         : kNoWaterElevation; // Added in our engine implementation

    float surfaceDepthLimit = (terrainElevation + kSurfaceClearance) - waterElevation;
    if (surfaceDepthLimit > 0.0f) {
      surfaceDepthLimit = 0.0f;
    }
    if (surfaceDepthLimit > diveDepthLimit) {
      diveDepthLimit = surfaceDepthLimit;
    }

    float depthPhase = platform::Abs(mSubElevation / diveDepthLimit);
    const float baseDiveSpeed = mUnit->GetBlueprint()->Physics.DiveSurfaceSpeed * kDiveSpeedScale;
    if (depthPhase > kDiveCurveHalfPoint) {
      depthPhase = 1.0f - depthPhase;
    }

    const float minDiveSpeed = baseDiveSpeed * kDiveSpeedMinFactor;
    const float curveDiveSpeed = fa::SinOfProductTimes(depthPhase, kPi, baseDiveSpeed);
    mDivingSpeed = (minDiveSpeed > curveDiveSpeed) ? minDiveSpeed : curveDiveSpeed;

    if (movingUp) {
      float newSubElevation = mSubElevation + mDivingSpeed;
      if (newSubElevation > 0.0f) {
        newSubElevation = 0.0f;
      }
      mSubElevation = newSubElevation;
      if (newSubElevation == 0.0f) {
        mUnit->SetCurrentLayer(mLayer);
        SIM_SharedWrite(
          mUnit->mUnitVarDat.mUnitStates,
          mUnit->mUnitVarDat.mUnitStates & ~(1ull << static_cast<std::uint32_t>(UNITSTATE_MovingUp))
        );
        SetMotionVertEvent(UMVE_Top);
      }
      return true;
    }

    if (movingDown) {
      const float newSubElevation = mSubElevation - mDivingSpeed;
      if (newSubElevation > diveDepthLimit) {
        mSubElevation = newSubElevation;
      } else {
        mSubElevation = diveDepthLimit;
        mUnit->SetCurrentLayer(mLayer);
        SIM_SharedWrite(
          mUnit->mUnitVarDat.mUnitStates,
          mUnit->mUnitVarDat.mUnitStates & ~(1ull << static_cast<std::uint32_t>(UNITSTATE_MovingDown))
        );
        SetMotionVertEvent(UMVE_Bottom);
      }
      return true;
    }

    return true;
  }

  /**
   * See the header. Called once per motion tick after the move integrator has
   * written the new transform.
   */
  void CUnitMotion::UpdateCurrentLayer()
  {
    Unit* const unit = mUnit;
    const VTransform currentTransform = unit->GetTransform();
    const ELayer currentLayer = unit->mVarDat.mLayerMask;
    const RUnitBlueprintPhysics& physics = unit->GetBlueprint()->Physics;
    const ERuleBPUnitMovementType motionType = physics.MotionType;

    STIMap* const mapData = unit->SimulationRef->mMapData;
    const float groundElevation =
      mapData->GetHeightField()->GetElevation(currentTransform.pos_.x, currentTransform.pos_.z);

    // Maps without water are modelled as having their surface infinitely far below, so
    // nothing ever counts as submerged. Added in our engine implementation (water
    // bodies): the level where the unit is (-10000 without water).
    float waterSurface = mapData->GetWaterElevationAt(currentTransform.pos_.x, currentTransform.pos_.z);

    // Land-capable footprints sit on top of shallow water rather than in it,
    // so their effective surface is raised by the blueprint's layer-change
    // offset.
    if ((std::to_underlying(unit->GetFootprint().mOccupancyCaps) & std::to_underlying(EOccupancyCaps::OC_LAND)) != 0) {
      waterSurface += physics.LayerChangeOffsetHeight;
    }

    if (!(groundElevation > waterSurface)) {
      // Now under water. Only a land unit needs reclassifying.
      if (waterSurface > groundElevation && currentLayer == LAYER_Land) {
        if (motionType == RULEUMT_Amphibious || motionType == RULEUMT_Land) {
          // Walks the bottom.
          unit->SetCurrentLayer(LAYER_Seabed);
        } else if (motionType == RULEUMT_Hover || motionType == RULEUMT_AmphibiousFloating) {
          // Floats. Start a layer transition that lifts it to the surface.
          if (physics.LayerTransitionDuration != 0.0f) {
            mLayerTransitionTicks = 1.0f;
            mLastTrans = currentTransform;
            mCurTrans = SnapToWater(currentTransform);
          }
          unit->SetCurrentLayer(LAYER_Water);
        }
      }
      return;
    }

    // Now above water.
    if (currentLayer == LAYER_Seabed) {
      if (motionType == RULEUMT_Amphibious || motionType == RULEUMT_Land) {
        unit->SetCurrentLayer(LAYER_Land);
      }
      return;
    }

    if (currentLayer == LAYER_Water) {
      if (motionType == RULEUMT_Hover || motionType == RULEUMT_AmphibiousFloating || motionType == RULEUMT_Water) {
        if (physics.LayerTransitionDuration != 0.0f) {
          mLayerTransitionTicks = 1.0f;
          mLastTrans = currentTransform;

          // Snap to the ground the unit is heading for, not the one it is
          // leaving: the endpoint is led by ten ticks of current velocity so
          // the blend does not drag it backwards up the shoreline.
          VTransform leadTransform = currentTransform;
          leadTransform.pos_.x += mVelocity.x * kLayerExitLeadTicks;
          leadTransform.pos_.y += mVelocity.y * kLayerExitLeadTicks;
          leadTransform.pos_.z += mVelocity.z * kLayerExitLeadTicks;
          mCurTrans = SnapToGround(leadTransform);
        }
        unit->SetCurrentLayer(LAYER_Land);
      }
    }
  }

  /**
   * Linearly blends position and shortest-path-normalized orientation between
   * cached layer-transition endpoints, then advances transition tick progress.
   */
  void CUnitMotion::TransitionBetweenLayers(
    VTransform& transform
  )
  {
    const float transitionDurationTicks =
      mUnit->GetBlueprint()->Physics.LayerTransitionDuration * kLayerTransitionTickScale;
    const float transitionProgress = mLayerTransitionTicks / transitionDurationTicks;

    transform.pos_.x = mLastTrans.pos_.x + ((mCurTrans.pos_.x - mLastTrans.pos_.x) * transitionProgress);
    transform.pos_.y = mLastTrans.pos_.y + ((mCurTrans.pos_.y - mLastTrans.pos_.y) * transitionProgress);
    transform.pos_.z = mLastTrans.pos_.z + ((mCurTrans.pos_.z - mLastTrans.pos_.z) * transitionProgress);
    // QuatLERP with q1 = mCurTrans and q2 = mLastTrans, i.e. last -> current.
    (void)QuatLERP(&mCurTrans.orient_, &mLastTrans.orient_, &transform.orient_, transitionProgress);

    mLayerTransitionTicks += 1.0f;
    mProcessSurfaceCollision = false;
    if (mLayerTransitionTicks >= transitionDurationTicks) {
      mLayerTransitionTicks = 0.0f;
    }
  }

  /**
   * Integrates one shared surface-move tick for land/water/hover motion,
   * including slaved-target facing, braking, waypoint snap, and collision rollback.
   */
  bool CUnitMotion::CalcMoveCommon(
    VTransform& transform,
    float* const outMoveDistance
  )
  {
    (void)outMoveDistance;

    Unit* const unit = mUnit;
    if (unit->IsBeingBuilt()) {
      return false;
    }

    if (mLayerTransitionTicks != 0.0f) {
      TransitionBetweenLayers(transform);
      return false;
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const RUnitBlueprintPhysics& physics = blueprint->Physics;
    const RUnitBlueprintAI& aiBlueprint = blueprint->AI;
    moho::math::Vector3f desiredTarget{};

    UnitWeapon* slavedWeapon = nullptr;
    CAiTarget* const slavedTarget =
      (unit->AiAttacker != nullptr) ? unit->AiAttacker->HasSlavedTarget(&slavedWeapon) : nullptr;
    if (slavedTarget != nullptr && slavedTarget->HasTarget() && slavedWeapon != nullptr) {
      if (aiBlueprint.AttackAngle > 0.0f) {
        desiredTarget = slavedTarget->GetTargetPosGun(false);
      } else if (
        slavedWeapon->mWeaponBlueprint != nullptr && slavedWeapon->mWeaponBlueprint->SlavedToBodyArcRange < 180.0f
      ) {
        const moho::math::Vector3f targetPosition = slavedTarget->GetTargetPosGun(false);
        desiredTarget = surface_motion::SlavedWeaponHeading(
          unit->GetTransform(),
          targetPosition,
          slavedWeapon->mWeaponBlueprint->SlavedToBodyArcRange,
          physics.MotionType == RULEUMT_Hover && mNextWaypoint != nullptr,
          mTurningToSlavedTarget
        );
      }
    } else {
      mTurningToSlavedTarget = false;
    }

    if (!IsOnValidLayer()) {
      const float damage = platform::Minus(static_cast<Entity*>(unit)->mVarDat.mMaxHealth * kCommonMoveTickScale);
      unit->AdjustHealth(nullptr, damage);
      if (static_cast<Entity*>(unit)->mVarDat.mHealth <= 0.0f) {
        unit->Kill(nullptr, "", 0.0f);
      }
      return false;
    }

    const moho::math::Vector3f originalPosition = transform.pos_;
    // Added in our engine implementation (sim_MoveFitLazy): whether the unit fits where it stands is
    // read only by the collision test at the end, which a unit that neither turns nor moves never
    // reaches. The test reads the map and the occupancy grid, which nothing below writes before it, so
    // it is made there.
    const bool lazyFit = sim_MoveFitLazy;
    bool initiallyFits = (!lazyFit || sim_MoveFitLazyCheck) && !UnitWontFitAt(originalPosition, unit);

    if (mNextWaypoint == nullptr || mIsBeingPushed) {
      const float turnMult = std::as_const(*unit).GetAttributes().turnMult;
      bool rotated = false;
      if (!IsVector3fBinaryZero(desiredTarget)) {
        moho::math::Vector3f steeringTarget = desiredTarget;
        if (aiBlueprint.AttackAngle > 0.0f) {
          steeringTarget = AtAttackAngle(unit->GetTransform(), steeringTarget, aiBlueprint.AttackAngle);
        }

        rotated =
          TurnTowardDestination(physics, turnMult, transform, steeringTarget, physics.MotionType == RULEUMT_Hover);
      } else {
        IAiNavigator* const navigator = unit->AiNavigator;
        if (navigator != nullptr && navigator->GetStatus() == AINAVSTATUS_Idle) {
          moho::math::Vector3f formationVector = unit->GetFormationVector();
          if (IsVector3fBinaryZero(formationVector)) {
            formationVector = mFormationVec;
          }

          if (!IsVector3fBinaryZero(formationVector)) {
            const moho::math::Vector3f formationDestination{
              originalPosition.x + formationVector.x,
              originalPosition.y + formationVector.y,
              originalPosition.z + formationVector.z,
            };
            rotated = TurnTowardDestination(
              physics, turnMult, transform, formationDestination, physics.MotionType == RULEUMT_Hover
            );
          }
        }
      }

      mAcceleration = {};
      const moho::math::Vector3f currentVelocity = unit->GetVelocity();
      const float currentSpeedSq = surface_motion::SpeedSqYZX(currentVelocity);
      if (!rotated && currentSpeedSq < kCommonMoveVelocityStopThresholdSq) {
        mPos = transform.pos_;
        mVelocity = {};
        return false;
      }

      mVelocity =
        surface_motion::BrakedVelocity(currentVelocity, physics, std::as_const(*unit).GetAttributes().accelerationMult);
      transform.pos_.x += mVelocity.x;
      transform.pos_.y += mVelocity.y;
      transform.pos_.z += mVelocity.z;
      mPos = transform.pos_;
    } else {
      const CPathPoint* const waypoint = mNextWaypoint;
      transform.pos_ = waypoint->mPosition;
      if (physics.MotionType == RULEUMT_Hover) {
        surface_motion::TurnOnWaypoint(
          physics, std::as_const(*unit).GetAttributes().turnMult, transform, *waypoint, desiredTarget
        );
      } else {
        transform.orient_ = COORDS_Orient(waypoint->mDirection);
      }

      surface_motion::StepVelocity(transform.pos_, mPos, mVelocity, mAcceleration);
      mPos = waypoint->mPosition;
    }

    if (lazyFit) {
      const bool fits = !UnitWontFitAt(originalPosition, unit);
      if (sim_MoveFitLazyCheck && fits != initiallyFits) {
        static std::uint32_t sMismatches = 0u;
        if (++sMismatches <= 50u) {
          scfa::Warnf(
            "MOVEFITLAZY mismatch: unit 0x%08x fits %d at the start, %d at the end",
            static_cast<unsigned>(unit->id_),
            initiallyFits ? 1 : 0,
            fits ? 1 : 0
          );
        }
      }
      initiallyFits = fits;
    }
    if (initiallyFits && UnitWontFitAt(transform.pos_, unit)) {
      mAcceleration = {};
      mVelocity = {};
      if (!mIsBeingPushed) {
        AddImpulse(
          surface_motion::BlockedStepImpulse(originalPosition, transform.pos_, unit->mInfoCache.mFormationTopSpeed),
          false
        );
      }

      transform.pos_ = originalPosition;
      mPos = transform.pos_;
    }

    return true;
  }

  /**
   * Samples desired target elevation from target entity state and map
   * elevation, then returns relative Y-offset from the owner unit position.
   */
  float CUnitMotion::CalcDesiredTargetElevation(
    const CAiTarget& target,
    const moho::math::Vector3f& offsetFromUnit
  ) const
  {
    const Unit* const ownerUnit = mUnit;
    const RUnitBlueprint* const ownerBlueprint = ownerUnit->GetBlueprint();
    const RUnitBlueprintPhysics& ownerPhysics = ownerBlueprint->Physics;
    const STIMap* const mapData = ownerUnit->SimulationRef->mMapData;
    const CHeightField* const heightField = mapData->GetHeightField();

    const moho::math::Vector3f ownerPosition = ownerUnit->GetPosition();
    const moho::math::Vector3f samplePosition{
      ownerPosition.x + offsetFromUnit.x,
      ownerPosition.y + offsetFromUnit.y,
      ownerPosition.z + offsetFromUnit.z,
    };
    const std::int32_t sampleX = static_cast<std::int32_t>(std::lrintf(samplePosition.x));
    const std::int32_t sampleZ = static_cast<std::int32_t>(std::lrintf(samplePosition.z));

    const float sampledElevation = (ownerBlueprint->Air.FlyInWater != 0u)
      ? (static_cast<float>(heightField->GetHeightAt(sampleX, sampleZ)) * kHeightWordScale)
      : mapData->GetElevation(sampleX, sampleZ);

    if (
      Entity* const targetEntity = target.GetEntity();
      targetEntity != nullptr && targetEntity->mVarDat.mLayerMask == LAYER_Air
    ) {
      // A target seen through a recon blip therefore takes the gun-position arm
      // even though `GetEntity` resolved it to the blip's source unit for the
      // layer test above.
      float targetElevation = 0.0f;
      if (Unit* const targetUnit = target.targetEntity.GetObjectPtr()->IsUnit(); targetUnit != nullptr) {
        targetElevation = targetUnit->GetBlueprint()->Physics.Elevation + sampledElevation;
      } else {
        targetElevation = const_cast<CAiTarget&>(target).GetTargetPosGun(false).y;
      }

      const float minTargetElevation = (ownerPhysics.Elevation * kAirTargetMinimumElevationScale) + sampledElevation;
      if (targetElevation < minTargetElevation) {
        targetElevation = minTargetElevation;
      }
      return targetElevation - ownerUnit->GetPosition().y;
    }

    if (
      Entity* const targetEntity = target.GetEntity();
      targetEntity != nullptr && targetEntity->mVarDat.mLayerMask == LAYER_Air
    ) {
      return 0.0f;
    }

    const float desiredOwnerElevation =
      (std::to_underlying(mCombatState) == 1) ? ownerPhysics.AttackElevation : ownerPhysics.Elevation;
    return (sampledElevation + desiredOwnerElevation) - ownerUnit->GetPosition().y;
  }

  /**
   * see header.
   */
  void CUnitMotion::CalcCirclingOrientation(
    const SPhysBody& body,
    VAxes3& outAxes,
    moho::math::Vector3f& outDesiredVelocity,
    CAiTarget& target
  )
  {
    const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
    const RUnitBlueprintPhysics& physics = blueprint->Physics;
    const RUnitBlueprintAir& air = blueprint->Air;

    const moho::math::Vector3f position = mUnit->GetPosition();
    Sim* const sim = mUnit->SimulationRef;
    CRandomStream& randomStream = *sim->mRngState;
    const std::uint32_t curTick = sim->mCurTick;

    if (curTick > mCombatStateTimeoutTick) {
      if (air.CirclingDirChange) {
        mCirclingDirFlipped = ScaleRandomUInt32ToRange(100, randomStream) > 50;
      }

      const float maxElevationOffset = air.CirclingElevationChangeRatio * physics.AttackElevation;
      mCirclingElevationOffset = randomStream.FRand(platform::Minus(maxElevationOffset), maxElevationOffset);
      mCirclingRadiusRatio = randomStream.FRand(air.CirclingRadiusChangeMinRatio, air.CirclingRadiusChangeMaxRatio);

      // `(freq * 2) * 10` and `freq * 10`, each through the frndint +
      // `cmovb -1` floor lane (FloorSecondsToTicks's shape), not
      // round-half-away.
      const auto maxChangeTicks =
        static_cast<std::int32_t>(FloorSecondsToTicks(air.CirclingFlightChangeFrequency * 2.0f));
      const auto minChangeTicks = static_cast<std::int32_t>(FloorSecondsToTicks(air.CirclingFlightChangeFrequency));
      mCombatStateTimeoutTick =
        curTick + minChangeTicks +
        static_cast<std::int32_t>(
          ScaleRandomUInt32ToRange(static_cast<std::uint32_t>(maxChangeTicks - minChangeTicks), randomStream)
        );
    }

    Entity* const focusEntity = mUnit->GetFocusEntity();
    float targetX = mTargetPosition.x;
    float targetZ = mTargetPosition.z;
    float steerRadius = air.StartTurnDistance * mCirclingRadiusRatio;

    if (focusEntity != nullptr && (mUnit->IsUnitState(UNITSTATE_Building) || mUnit->IsUnitState(UNITSTATE_Repairing))) {
      targetX = focusEntity->mVarDat.mCurTransform.pos_.x;
      targetZ = focusEntity->mVarDat.mCurTransform.pos_.z;
    } else if (target.HasTarget()) {
      if (mUnit->AiAttacker != nullptr) {
        const moho::math::Vector3f targetPosGun = target.GetTargetPosGun(false);
        targetX = targetPosGun.x;
        targetZ = targetPosGun.z;

        UnitWeapon* const targetWeapon = mUnit->AiAttacker->GetTargetWeapon(&target);
        if (targetWeapon != nullptr) {
          float maxRadius = targetWeapon->mAttributes.mMaxRadius;
          if (maxRadius < 0.0f) {
            maxRadius = targetWeapon->mWeaponBlueprint->MaxRadius;
          }
          steerRadius = maxRadius * mCirclingRadiusRatio;

          Entity* const targetEntity = target.GetEntity();
          if (targetEntity != nullptr && targetEntity->mVarDat.mLayerMask == LAYER_Air) {
            steerRadius = air.CirclingRadiusVsAirMult * steerRadius;
          }
        }
      }
    }

    air_motion::CirclingAxes(
      *blueprint,
      body,
      mPreviousVelocity,
      sim->mPhysConstants->mGravity,
      mCurElevation,
      position,
      targetX,
      targetZ,
      steerRadius,
      {mCirclingElevationOffset, mCirclingRadiusRatio, mCirclingDirFlipped},
      [&](const std::int32_t x, const std::int32_t z) {
      // The dry-flight path calls the map's water-clamped integer sampler.
      const STIMap& map = *sim->mMapData;
      return air.FlyInWater != 0u ? static_cast<float>(map.mHeightField->GetHeightAt(x, z)) * 0.0078125f
                                  : map.GetElevation(x, z);
    },
      outAxes,
      outDesiredVelocity
    );
  }

  /**
   * see header. Rotating `mWorldImpulse` through `moho::MultQuadVec` rather than the generic `Conjugate().Rotate()` was
   * already right and is unchanged. The relative-orientation block is ordinary scalar-first.
   */
  void CUnitMotion::ComputeAirControl(
    const SPhysBody& body,
    const moho::math::Vector3f& fallbackVector,
    const moho::math::Vector3f& controlVector,
    const moho::math::Vector3f& primaryVector,
    const moho::math::Vector3f& referenceVector,
    SControlOutput* const out,
    CAiTarget& target
  )
  {
    const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
    const RUnitBlueprintAir& air = blueprint->Air;

    const float loadScale = 1.0f / mUnit->CalcTransportLoadFactor();
    float turnGain = air.KTurn * loadScale;

    VAxes3 axes{};
    axes.vX = moho::math::Vector3f{1.0f, 0.0f, 0.0f};
    axes.vY = moho::math::Vector3f{0.0f, 1.0f, 0.0f};
    axes.vZ = moho::math::Vector3f{0.0f, 0.0f, 1.0f};

    moho::math::Vector3f steeringForce = controlVector;

    // EUnitMotionCarrierEvent value 2: descending to a carrier's deck.
    constexpr auto kCarrierEventDescendToDeck = static_cast<EUnitMotionCarrierEvent>(2);

    const bool wantsHoverFamily = (!air.Winged || mCarrierEvent == kCarrierEventDescendToDeck) &&
      (!mUnit->IsUnitState(UNITSTATE_Guarding) || mUnit->IsUnitState(UNITSTATE_Moving) ||
       mUnit->IsUnitState(UNITSTATE_Ferrying) || mUnit->IsUnitState(UNITSTATE_Attacking) ||
       mUnit->IsUnitState(UNITSTATE_Building) || mUnit->IsUnitState(UNITSTATE_Repairing));

    if (wantsHoverFamily) {
      const bool wantsCircling = !air.HoverOverAttack &&
        ((mUnit->GetFocusEntity() != nullptr &&
          (mUnit->IsUnitState(UNITSTATE_Building) || mUnit->IsUnitState(UNITSTATE_Repairing) ||
           mUnit->IsUnitState(UNITSTATE_Reclaiming) || mUnit->IsUnitState(UNITSTATE_Capturing))) ||
         target.HasTarget());

      if (wantsCircling) {
        CalcCirclingOrientation(body, axes, steeringForce, target);
        turnGain *= air.CirclingTurnMult;
      } else {
        CalcHoverOrientation(body, fallbackVector, axes);
        mCombatStateTimeoutTick = 0;
      }
    } else {
      const air_motion::SWingedFacts facts{
        mUnit->mInfoCache.mFormationTopSpeed,
        GetElevation(),
        mCurElevation,
        mCombatState,
        mUnit->IsUnitState(UNITSTATE_Guarding),
        mUnit->IsUnitState(UNITSTATE_MovingDown)
      };
      air_motion::WingedAxes(
        *blueprint,
        mUnit->GetTransform().orient_,
        facts,
        {referenceVector, controlVector, primaryVector, fallbackVector},
        axes,
        steeringForce,
        turnGain
      );
    }

    constexpr float kCarrierDockDistance = 40.0f;

    bool useDockingBlend = (mCarrierEvent == kCarrierEventDescendToDeck);
    Entity* dockFocusEntity = nullptr;
    if (useDockingBlend) {
      dockFocusEntity = mUnit->GetFocusEntity();
      useDockingBlend = dockFocusEntity != nullptr;
      if (useDockingBlend) {
        const moho::math::Vector3f& unitPos = mUnit->GetPosition();
        const float dz = unitPos.z - dockFocusEntity->mVarDat.mCurTransform.pos_.z;
        const float dx = unitPos.x - dockFocusEntity->mVarDat.mCurTransform.pos_.x;
        useDockingBlend = std::sqrt((dz * dz) + (dx * dx)) < kCarrierDockDistance;
      }
    }

    const float movementDamping = mUnit->IsInCategory("TARGETCHASER")
      ? 1.0f
      : air_motion::MovementDamping(air, mUnit->mInfoCache.mFormationTopSpeed, controlVector);
    const air_motion::SControl control = air_motion::ControlFor(
      air,
      body,
      axes,
      steeringForce,
      turnGain,
      loadScale,
      movementDamping,
      useDockingBlend,
      mUnit->SimulationRef->mPhysConstants->mGravity
    );
    out->force = control.mForce;
    out->torque = control.mTorque;
    mForce = control.mForce;
    mTorque = control.mBodyTorque;
  }

  /**
   * see header.
   */
  void CUnitMotion::ComputeAirCombatTactics(
    const moho::math::Vector3f& currentHeading,
    const CAiTarget& target,
    moho::math::Vector3f& outDesiredVelocity
  )
  {
    constexpr float kAirCombatTightAlignCosine = 0.866f; // ~30 deg; sqrt(3)/2

    Unit* const unit = mUnit;
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const RUnitBlueprintAir& air = blueprint->Air;
    Sim* const sim = unit->SimulationRef;
    CRandomStream& randomStream = *sim->mRngState;
    const std::uint32_t curTick = sim->mCurTick;

    const UnitAttributes& attributes = std::as_const(*unit).GetAttributes();
    const float maxAirSpeed = attributes.moveSpeedMult * air.MaxAirspeed;
    const bool useWholeMap = unit->ArmyRef->UseWholeMap();

    const moho::math::Vector3f targetPos = const_cast<CAiTarget&>(target).GetTargetPosGun(false);
    const moho::math::Vector3f unitPos = unit->GetPosition();

    const float dx = targetPos.x - unitPos.x;
    const float dy = targetPos.y - unitPos.y;
    const float dz = targetPos.z - unitPos.z;

    const float targetDist = std::sqrt((dx * dx) + (dz * dz) + (dy * dy));
    const float horzTargetDist = std::sqrt((dz * dz) + (dx * dx));

    moho::math::Vector3f targetDirNorm{0.0f, 0.0f, 0.0f};
    if (targetDist > 0.0f) {
      const float invDist = 1.0f / targetDist;
      targetDirNorm = moho::math::Vector3f{dx * invDist, dy * invDist, dz * invDist};
    }

    const float breakOffTrigger = attributes.breakOffTriggerMult * air.BreakOffTrigger;
    const float breakOffDist = attributes.breakOffDistanceMult * air.BreakOffDistance;
    const EAirCombatState combatState = mCombatState;

    const auto rollBreakOff = [&]() {
      mCombatState = ACS_BreakOff;
      const auto minTicks = fa::CeilToIntX87((breakOffDist / maxAirSpeed) * 10.0f);
      const auto maxTicks = fa::TruncateToInt(static_cast<float>(minTicks) * air.RandomBreakOffDistanceMult);
      mCombatStateTimeoutTick =
        curTick + static_cast<std::uint32_t>(RandomUniformIntRange(minTicks, maxTicks, randomStream));
    };

    bool skipDecision = false;
    if (combatState == ACS_ReturnToMap) {
      if (!sim->mMapData->IsWithin(unit->mVarDat.mCurTransform.pos_, 5.0f, useWholeMap)) {
        skipDecision = true;
      }
    }

    moho::math::Vector3f horzTargetDirNorm{};
    bool isHeadingAlignedWithTarget = false;
    if (!skipDecision) {
      // NormalizeVectorInto, zero only at length 0.
      const moho::math::Vector3f horzTargetDirDenorm{targetDirNorm.x, 0.0f, targetDirNorm.z};
      (void)NormalizeVectorInto(&horzTargetDirNorm, horzTargetDirDenorm);

      const float horzHeadingDot = (horzTargetDirNorm.x * currentHeading.x) + (horzTargetDirNorm.z * currentHeading.z) +
        (horzTargetDirNorm.y * currentHeading.y);

      const float alignThreshold = (combatState == ACS_CombatTurn) ? 0.0f : kAirCombatTightAlignCosine;
      isHeadingAlignedWithTarget = horzHeadingDot > alignThreshold;

      if (
        Entity* const resolvedForLayerCheck = const_cast<CAiTarget&>(target).GetEntity();
        resolvedForLayerCheck != nullptr && resolvedForLayerCheck->mVarDat.mLayerMask == LAYER_Air
      ) {
        if (!sim->mMapData->IsWithin(unit->mVarDat.mCurTransform.pos_, 0.0f, useWholeMap)) {
          mCombatState = ACS_ReturnToMap;
          skipDecision = true;
        }
      }

      if (!skipDecision) {
        bool triggerBreakOff = false;
        if (combatState == ACS_Combat && breakOffTrigger > targetDist) {
          triggerBreakOff = true;
        } else if (air.BreakOffIfNearNewTarget != 0 && combatState == ACS_None && breakOffDist > horzTargetDist) {
          triggerBreakOff = true;
        } else if (combatState == ACS_NormalTurn && horzHeadingDot < 0.0f) {
          triggerBreakOff = true;
        }

        if (!triggerBreakOff) {
          const auto sustainedTurnThresholdTicks = fa::FloorToIntX87(air.SustainedTurnThreshold * 10.0f);
          if (mSustainedTurnTicks > sustainedTurnThresholdTicks) {
            triggerBreakOff = true;
          }
        }

        if (triggerBreakOff) {
          rollBreakOff();
          skipDecision = true;
        }
      }

      if (!skipDecision) {
        const bool timeoutActive = mCombatStateTimeoutTick >= curTick;
        if (timeoutActive && (!isHeadingAlignedWithTarget || combatState == ACS_BreakOff)) {
          skipDecision = true;
        } else if (!isHeadingAlignedWithTarget) {
          bool rollNewTurn = true;
          if (timeoutActive || combatState == ACS_NormalTurn) {
            const float fullHeadingDot = (targetDirNorm.x * currentHeading.x) + (currentHeading.z * targetDirNorm.z) +
              (currentHeading.y * targetDirNorm.y);
            if (!(fullHeadingDot < 0.0f)) {
              rollNewTurn = false;
            } else if (combatState < ACS_NormalTurn || combatState > ACS_Realign) {
              rollNewTurn = false;
            }
          }

          if (rollNewTurn) {
            mCombatState =
              static_cast<EAirCombatState>(RandomUniformIntRange(ACS_CombatTurn, ACS_BreakOff, randomStream));
            const int minTicks = FloorSecondsToTicks(air.RandomMinChangeCombatStateTime);
            const int maxTicks = FloorSecondsToTicks(air.RandomMaxChangeCombatStateTime);
            mCombatStateTimeoutTick =
              curTick + static_cast<std::uint32_t>(RandomUniformIntRange(minTicks, maxTicks, randomStream));
          }
        } else {
          mCombatState = ACS_Combat;
          if (CAiTargetEntityIsAirLayer(target)) {
            Entity* const rawTargetEntity = target.targetEntity.GetObjectPtr();
            if (rawTargetEntity->mVarDat.mCurTransform.pos_ != rawTargetEntity->mVarDat.mLastTransform.pos_) {
              // The entity's own orientation quaternion. This used to be
              // rebuilt lane by lane, because the lane was declared a plain
              // (x,y,z,w) `moho::Vector4f` over the w-first quaternion words it
              // actually stores; it is a `moho::math::Quaternionf` now.
              const moho::math::Quaternionf& targetOrientation = rawTargetEntity->mVarDat.mCurTransform.orient_;
              const moho::math::Vector3f targetForward = moho::QuatForwardAxis(targetOrientation);
              const float facingDot = (targetForward.x * currentHeading.x) + (targetForward.z * currentHeading.z) +
                (targetForward.y * currentHeading.y);
              if (facingDot > 0.0f) {
                mCombatState = ACS_NormalTurn;
              }
            }
          }
        }
      }
    }

    switch (mCombatState) {
    case ACS_Combat:
    case ACS_NormalTurn: {
      SIM_SharedWrite(
        unit->mUnitVarDat.mUnitStates,
        unit->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_MakingAttackRun))
      );

      Entity* const rawTargetEntity = target.targetEntity.GetObjectPtr();
      bool wroteBombDropVelocity = false;
      if (rawTargetEntity != nullptr && target.targetIsMobile) {
        if (Entity* const resolvedEntity = const_cast<CAiTarget&>(target).GetEntity(); resolvedEntity != nullptr) {
          float precision = 1.0f;
          if (air.PredictAheadForBombDrop > 0.0f && resolvedEntity->mVarDat.mLayerMask != LAYER_Air) {
            precision = air.PredictAheadForBombDrop;
          }
          Unit* const targetAsUnit = resolvedEntity->IsUnit();
          moho::math::Vector3f predictScratch{};
          const moho::math::Vector3f* const predicted = targetAsUnit->PredictAheadBomb(&predictScratch, precision);
          outDesiredVelocity.x = predicted->x - unitPos.x;
          outDesiredVelocity.y = predicted->y - unitPos.y;
          outDesiredVelocity.z = predicted->z - unitPos.z;
          wroteBombDropVelocity = true;
        }
      }
      if (!wroteBombDropVelocity) {
        outDesiredVelocity.x = targetDirNorm.x * targetDist;
        outDesiredVelocity.y = targetDirNorm.y * targetDist;
        outDesiredVelocity.z = targetDirNorm.z * targetDist;
      }
      outDesiredVelocity.y = CalcDesiredTargetElevation(target, outDesiredVelocity);

      float speedLimit = maxAirSpeed;
      if (mCombatState == ACS_NormalTurn && CAiTargetEntityIsAirLayer(target)) {
        Entity* const rawEntity2 = target.targetEntity.GetObjectPtr();
        // `Vector3::Compare` answers non-zero when the positions DIFFER, so a
        // moving air target is chased at up to its range.
        if (rawEntity2->mVarDat.mCurTransform.pos_ != rawEntity2->mVarDat.mLastTransform.pos_) {
          speedLimit = (air.MinAirspeed > targetDist) ? air.MinAirspeed : targetDist;
        }
      }
      (void)VecSetLength(&outDesiredVelocity, speedLimit);
      break;
    }

    case ACS_CombatTurn:
    case ACS_CombatTurnB: {
      ++mSustainedTurnTicks;
      outDesiredVelocity.x = targetDirNorm.x * targetDist;
      outDesiredVelocity.y = targetDirNorm.y * targetDist;
      outDesiredVelocity.z = targetDirNorm.z * targetDist;
      outDesiredVelocity.y = CalcDesiredTargetElevation(target, outDesiredVelocity);
      (void)VecSetLength(&outDesiredVelocity, air.MinAirspeed);
      break;
    }

    case ACS_Realign: {
      ++mSustainedTurnTicks;
      outDesiredVelocity.x = targetDirNorm.x * targetDist;
      outDesiredVelocity.y = targetDirNorm.y * targetDist;
      outDesiredVelocity.z = targetDirNorm.z * targetDist;
      outDesiredVelocity.y = CalcDesiredTargetElevation(target, outDesiredVelocity);
      (void)VecSetLength(&outDesiredVelocity, maxAirSpeed);
      break;
    }

    case ACS_BreakOff: {
      SIM_SharedWrite(
        unit->mUnitVarDat.mUnitStates,
        unit->mUnitVarDat.mUnitStates | (1ull << static_cast<std::uint32_t>(UNITSTATE_MakingAttackRun))
      );
      mSustainedTurnTicks = 0;
      outDesiredVelocity.x = currentHeading.x * maxAirSpeed;
      outDesiredVelocity.y = currentHeading.y * maxAirSpeed;
      outDesiredVelocity.z = currentHeading.z * maxAirSpeed;
      outDesiredVelocity.y = CalcDesiredTargetElevation(target, outDesiredVelocity);
      return;
    }

    case ACS_ReturnToMap: {
      mSustainedTurnTicks = 0;
      const moho::math::Vector3f unitPosNow = unit->GetPosition();
      const moho::math::Vector3f centerOfMap = sim->CenterOfMap();
      outDesiredVelocity.x = centerOfMap.x - unitPosNow.x;
      outDesiredVelocity.y = centerOfMap.y - unitPosNow.y;
      outDesiredVelocity.z = centerOfMap.z - unitPosNow.z;
      outDesiredVelocity.y = CalcDesiredTargetElevation(target, outDesiredVelocity);
      (void)VecSetLength(&outDesiredVelocity, maxAirSpeed);
      break;
    }

    default:
      return;
    }
  }

  /**
   * see header.
   */
  void CUnitMotion::CalcMoveAir(
    VTransform& outTransform,
    float* const /*outMoveDistance*/
  )
  {
    // EUnitMotionCarrierEvent value 2: dropped from / descending to a
    // carrier's deck (same local-constant convention as ComputeAirControl).
    constexpr auto kCarrierEventDescendToDeck = static_cast<EUnitMotionCarrierEvent>(2);
    Unit* const unit = mUnit;
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const RUnitBlueprintAir& air = blueprint->Air;
    Sim* const sim = unit->SimulationRef;
    STIMap* const mapData = sim->mMapData;
    SPhysBody* const physBody = unit->GetPhysBody();
#if SCFA_ARCH_64BIT // sim_UnitTicksAheadAir
    gUnitsMoved += sim_UnitTicksAheadAir && unit->mVarDat.mLayerMask == LAYER_Air ? 1u : 0u;
#endif
    const bool useWholeMap = unit->ArmyRef->UseWholeMap();

    // Horizontal (Y=0) forward heading extracted from the incoming
    // orientation - used both as the phase-1 fallback formation vector and
    // as the "current heading" reference for combat tactics / turn events.
    const moho::math::Vector3f headingVector = air_motion::HeadingOf(outTransform.orient_);

    // The planar length of the entity's per-tick velocity, taken before
    // anything moves this tick. It is what the horizontal motion event compares
    // against the formation top speed.
    moho::math::Vector3f entityVelocity = unit->GetVelocity();
    entityVelocity.y = 0.0f;
    const float groundSpeed = std::sqrt((entityVelocity.x * entityVelocity.x) + (entityVelocity.z * entityVelocity.z));

    // Carry the committed, renormalized orientation back into the cached body.
    physBody->SetTransform(outTransform);

    // That distinction matters: `ComputeAirControl` writes `out->torque` as the
    // inertia-scaled, world-space torque, while it stashes the raw body-local
    // torque in `mTorque` for `CalcMoveBallistic`. Feeding `mTorque` to the
    // angular integrator spins the airframe on an unscaled body-local axis.
    SControlOutput control{};

    // Fliers that cannot fly in water measure their elevation against the water
    // surface, not the sea bed. Without it `mCurElevation` reads too large over
    // water, so `(mCurElevation - mNewElevation) < 0.1f` never holds and a
    // flier never settles there.
    float sampleElevation = mapData->GetHeightField()->GetElevation(outTransform.pos_.x, outTransform.pos_.z);
    const float sampleWaterElevation =
      mapData->GetWaterElevationAt(outTransform.pos_.x, outTransform.pos_.z); // Added in our engine implementation
    if (air.FlyInWater == 0u && sampleWaterElevation > sampleElevation) {
      sampleElevation = sampleWaterElevation;
    }

    moho::math::Vector3f desiredVelocity{
      mTargetPosition.x - outTransform.pos_.x, 0.0f, mTargetPosition.z - outTransform.pos_.z
    };
    const float horizontalDistance =
      std::sqrt((desiredVelocity.x * desiredVelocity.x) + (desiredVelocity.z * desiredVelocity.z));
    const float topSpeedTarget = mAlwaysUseTopSpeed ? unit->mInfoCache.mFormationTopSpeed
                                                    : std::min(horizontalDistance, unit->mInfoCache.mFormationTopSpeed);
    (void)VecSetLength(&desiredVelocity, topSpeedTarget);

    // The fourth vector `ComputeAirControl` takes. It is whatever this beat
    // decided the airframe should fall back to when it is too slow or too close
    // to steer -- the formation vector on the near/landing path, and a snapshot
    // of the raw steering vector on the far path.
    moho::math::Vector3f fallbackVector{};

    bool enteredLandingPhase = false;

    // The layer is the Entity base's `mVarDat.mLayerMask`.
    if (!unit->IsDead() || (unit->mVarDat.mLayerMask != LAYER_Air && !ShouldHoverInsteadOfLand())) {
      // `comiss` + `jbe`: a NaN distance (a NaN target) takes the landing path.
      if (!(horizontalDistance > air.StartTurnDistance) || mCarrierEvent == kCarrierEventDescendToDeck) {
        enteredLandingPhase = (mLayer != LAYER_None && mLayer != LAYER_Air);
        const auto autoLandTicks = static_cast<std::int32_t>(air.AutoLandTime * 10.0f);

        if (!enteredLandingPhase && mPreparationTick > 0 && autoLandTicks > 0) {
          const std::uint32_t curTick = sim->mCurTick;
          if (curTick > static_cast<std::uint32_t>(autoLandTicks) + static_cast<std::uint32_t>(mPreparationTick)) {
            if (mHeight == scfa::pInf) {
              scfa::Rect2f skirt{};
              if (unit->PrepareMove(0, &mTargetPosition, &skirt, useWholeMap)) {
                if (unit->IsUnitState(UNITSTATE_CannotFindPlaceToLand)) {
                  SIM_SharedWrite(
                    unit->mUnitVarDat.mUnitStates,
                    unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_CannotFindPlaceToLand)
                  );
                  unit->UpdateSpeedThroughStatus();
                }

                const SFootprint& footprint = unit->GetFootprint();
                COORDS_ToGridRect(&mReservation, SCoordsVec2{mTargetPosition.x, mTargetPosition.z}, footprint);
                unit->ReserveOgridRect(mReservation);

                enteredLandingPhase = true;
                const float landElevation =
                  mapData->GetHeightField()->GetElevation(mTargetPosition.x, mTargetPosition.z);
                const float waterElevation = mapData->GetWaterElevationAt(
                  mTargetPosition.x, mTargetPosition.z
                ); // Added in our engine implementation
                mLayer = (landElevation > waterElevation) ? LAYER_Land : LAYER_Water;
              } else {
                mPreparationTick = static_cast<std::int32_t>(curTick);
                SIM_SharedWrite(
                  unit->mUnitVarDat.mUnitStates,
                  unit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_CannotFindPlaceToLand)
                );
                unit->UpdateSpeedThroughStatus();
              }
            } else {
              if (unit->IsUnitState(UNITSTATE_CannotFindPlaceToLand)) {
                SIM_SharedWrite(
                  unit->mUnitVarDat.mUnitStates,
                  unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_CannotFindPlaceToLand)
                );
                unit->UpdateSpeedThroughStatus();
              }
              enteredLandingPhase = true;
              mLayer = LAYER_Land;
            }
          }
        }

        // The chosen vector is what this branch leaves in `fallbackVector`: a
        // live formation vector if the unit has one (which is also stored back
        // into `mFormationVec`), else the stored lane normalized, else the
        // phase-1 heading. `GetFormationVector` returns by value straight into
        // the local.
        fallbackVector = unit->GetFormationVector();
        if (fallbackVector != moho::math::Vector3f::ZERO) {
          mFormationVec = fallbackVector;
        } else if (mFormationVec != moho::math::Vector3f::ZERO) {
          // The callee is NormalizeVectorInto: zero only at length 0.
          (void)NormalizeVectorInto(&fallbackVector, mFormationVec);
        } else {
          fallbackVector = headingVector;
        }

        if (enteredLandingPhase) {
          // Not BlockCommandQueue (42), which lives in the high dword and which
          // this function never writes at all. Setting it here stopped
          // IAiCommandDispatchImpl::TaskTick from dispatching anything to the
          // aircraft -- so it could never be given a move order and never left
          // the ground.
          SIM_SharedWrite(
            unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_MovingDown)
          );
          if (mHeight == scfa::pInf) {
            if (ShouldHoverInsteadOfLand() || mVertEvent == UMVE_Hover) {
              mNewElevation = air.TransportHoverHeight;
            } else if (horizontalDistance < 0.5f || mVertEvent == UMVE_Bottom) {
              mNewElevation = 0.0f;
            } else {
              mNewElevation = GetElevation() * 0.5f;
            }
          } else {
            mNewElevation = mHeight - sampleElevation;
          }
        } else {
          mNewElevation = GetElevation();
          // UNITSTATE_MovingUp.
          SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MovingUp));
        }
      } else {
        // Too far to be landing, so the fallback is a snapshot of the steering
        // vector taken here -- before the look-ahead shaping below narrows it
        // and before the elevation term fills in y.
        fallbackVector = desiredVelocity;

        mNewElevation = GetElevation();
        // Something far from its target is neither climbing to reach it nor
        // descending onto it.
        SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MovingUp));
        SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MovingDown));
        if (unit->IsUnitState(UNITSTATE_CannotFindPlaceToLand)) {
          SIM_SharedWrite(
            unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_CannotFindPlaceToLand)
          );
          unit->UpdateSpeedThroughStatus();
        }
      }

      // ---- Terrain/water look-ahead elevation shaping ----------------------
      const float maxAirSpeed = std::as_const(*unit).GetAttributes().moveSpeedMult * air.MaxAirspeed * 5.0f;
      const float lookAheadSpeed = std::min(maxAirSpeed, horizontalDistance);

      const float airLookAheadMult = ReadSimConVar(sim, gSimConVar_AirLookAheadMult);
      air_motion::FollowGround(
        air,
        outTransform.pos_.y,
        lookAheadSpeed,
        enteredLandingPhase,
        desiredVelocity,
        mTargetElevation,
        [&](const float distance) {
        return mapData->LookAheadForMaxTerrain(outTransform.pos_, air.FlyInWater != 0, airLookAheadMult * distance);
      }
      );

      mCurElevation = outTransform.pos_.y - sampleElevation;
      desiredVelocity.y = (mTargetElevation + mNewElevation) - outTransform.pos_.y;

      // These are MINIMUM descent rates, not maximums -- both arms store the
      // constant when the computed value compares *greater* than it:
      //
      // So each is `min`, and the constants were read out of the PE. With
      // `max` the sense inverted twice over: a shallow descent was slowed to
      // the floor value instead of being pushed down to it, and a steep one
      // was capped at 3.0/tick instead of being left alone. A transport that
      // should drop at 3 units a tick crawled.
      if (enteredLandingPhase && desiredVelocity.y < 0.0f) {
        if (unit->IsInCategory("TRANSPORTATION")) {
          desiredVelocity.y = std::min(desiredVelocity.y, -3.0f);
        } else {
          desiredVelocity.y = std::min(desiredVelocity.y * 0.5f, -0.25f);
        }
      }

      // ---- Combat-state layer/vertical-event resolution --------------------
      if (mCombatState == ACS_None) {
        if (enteredLandingPhase && (mNewElevation == 0.0f || mHeight != scfa::pInf || ShouldHoverInsteadOfLand())) {
          if (
            horizontalDistance < 0.5f && ((mCurElevation - mNewElevation) < 0.1f || unit->mVarDat.mLayerMask == mLayer)
          ) {
            mReservation = scfa::Rect2i{};
            unit->FreeOgridRect();
            unit->SetCurrentLayer(mLayer);
            // arrived, so it is neither climbing nor descending.
            SIM_SharedWrite(
              unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MovingUp)
            );
            SIM_SharedWrite(
              unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MovingDown)
            );

            if (!ShouldHoverInsteadOfLand()) {
              SetMotionVertEvent(UMVE_Bottom);
              mTargetPosition = unit->GetPosition();
              mPreviousVelocity = physBody->mVelocity;
              physBody->mVelocity = moho::math::Vector3f::ZERO;
              physBody->mWorldImpulse = moho::math::Vector3f::ZERO;
              return; // binary returns here without ever writing outTransform.
            }
            SetMotionVertEvent(UMVE_Hover);
          }
        } else {
          if (mVertEvent == UMVE_Bottom || mVertEvent == UMVE_Hover) {
            // UNITSTATE_MovingUp. Coming off a deck or out of a hover is a
            // climb.
            SIM_SharedWrite(
              unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | (1ull << UNITSTATE_MovingUp)
            );
          }

          air_motion::SlowWhileLow(
            mNewElevation, mCurElevation, unit->mInfoCache.mFormationTopSpeed, physBody->mVelocity, desiredVelocity
          );
        }
      }
      SIM_SharedWrite(
        unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates & ~(1ull << UNITSTATE_MakingAttackRun)
      );

      // ---- Steering / combat-target / motion-event dispatch ----------------
      CAiTarget combatTarget{};
      if (CAiAttackerImpl* const attacker = unit->AiAttacker) {
        if (CAiTarget* const desired = attacker->GetDesiredTarget()) {
          combatTarget = *desired;
        }
        if (combatTarget.HasTarget() && attacker->CanAttackTarget(&combatTarget) && air.Winged) {
          ComputeAirCombatTactics(headingVector, combatTarget, desiredVelocity);
        }
      }
      if (!combatTarget.HasTarget()) {
        mSustainedTurnTicks = 0;
        mCombatState = ACS_None;
      }

      // The arguments are `this`, the body, `desiredVelocity`, its
      // normalization, and `headingVector`. So the
      // desired direction is the *primary* vector and the nose is the
      // *reference* -- which is what makes the airframe steer. Handing the
      // heading to both slots, as this did, told WingedAxes the
      // aircraft already pointed where it wanted to: `selectedVector` came back
      // as the current heading, `vZ` with it, the turn delta collapsed to zero,
      // and nothing ever asked the airframe to rotate.
      //
      // `NormalizeVectorInto` normalizes any non-zero length. The old `NormalizeOrZero`
      // zeroed everything up to |v| = 0.001, so a flier settled almost on its
      // goal steered with no primary direction at all.
      moho::math::Vector3f desiredVelocityNorm{};
      (void)NormalizeVectorInto(&desiredVelocityNorm, desiredVelocity);
      ComputeAirControl(
        *physBody, fallbackVector, desiredVelocity, desiredVelocityNorm, headingVector, &control, combatTarget
      );

      // The thresholds and their senses are read off the two compares; both
      // constants come from the PE:
      //
      // What was here read `> 0.5 -> Straight`, `> -0.05 -> Right`, else
      // `Left`, which inverts the 0.5 test, invents -0.05 (no such constant is
      // loaded), and drops 0.95 entirely. Combined with the old enum order it
      // reported "SharpTurn" for an aircraft flying straight at its goal and
      // "Straight" for one pointing away from it.
      if (horizontalDistance > air.StartTurnDistance) {
        // NormalizeVectorInto, zero only at length 0.
        moho::math::Vector3f flatDesired{desiredVelocity.x, 0.0f, desiredVelocity.z};
        (void)NormalizeVectorInto(&flatDesired, flatDesired);
        if (
          moho::math::Vector3f::LengthSq(headingVector) > 0.000001f &&
          moho::math::Vector3f::LengthSq(flatDesired) > 0.000001f
        ) {
          const float turnDot =
            (headingVector.x * flatDesired.x) + (headingVector.z * flatDesired.z) + (headingVector.y * flatDesired.y);
          if (turnDot < 0.5f) {
            SetMotionTurnEvent(UMTE_SharpTurn);
          } else if (turnDot > 0.95f) {
            SetMotionTurnEvent(UMTE_Straight);
          } else {
            SetMotionTurnEvent(UMTE_Turn);
          }
        }
      } else {
        // Inside StartTurnDistance the event is reset to Straight. This one
        // call was inlined; FAF's patch skips it just as it skips the
        // out-of-line body.
        SetMotionTurnEvent(UMTE_Straight);
      }

      if (unit->IsUnitState(UNITSTATE_MovingDown)) {
        SetMotionVertEvent(UMVE_Down);
      } else if (unit->IsUnitState(UNITSTATE_MovingUp)) {
        SetMotionVertEvent(UMVE_Up);
      } else if (mVertEvent != UMVE_Hover) {
        // Level flight has no vertical event, and the UMVE_Hover guard just above
        // is what keeps a deliberate hover from being cleared by it.
        SetMotionVertEvent(UMVE_Top);
      }

      SetMotionHorzEvent(
        air_motion::HorzEventInFlight(
          horizontalDistance > air.StartTurnDistance,
          mAlwaysUseTopSpeed,
          mCombatState != ACS_None,
          groundSpeed,
          unit->mInfoCache.mFormationTopSpeed
        )
      );
    } else {
      // ---- Dead / not-flying: force LAYER_Air + UMS_Ballistic tumble -------
      // An exhaustive scan for writes to `mLayer` finds exactly three, all in the
      // preparation block, so this branch never touches it. Writing `mLayer` here
      // both fabricated that write and dropped the real one, and `mLayer` is one
      // half of the landing arrival test.
      const ELayer previousLayer = unit->mVarDat.mLayerMask;
      unit->mVarDat.mLayerMask = LAYER_Air;
      if (previousLayer != LAYER_Air) {
        UNIT_NoteSeenInput(*unit);
        const char* oldLayerName = (static_cast<std::uint32_t>(previousLayer) > static_cast<std::uint32_t>(LAYER_Orbit))
          ? ""
          : Entity::LayerToString(previousLayer);
        const char* newLayerName = Entity::LayerToString(LAYER_Air);
        unit->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
      }

      if (mMotionState != kUnitMotionStateBallistic) {
        const EUnitMotionState previousState = mMotionState;
        mMotionState = kUnitMotionStateBallistic;
        const char* oldStateName = UnitMotionStateToScriptString(previousState);
        const char* newStateName = UnitMotionStateToScriptString(kUnitMotionStateBallistic);
        unit->CallbackStr("OnMotionStateChange", &newStateName, &oldStateName);
      }

      // Random per-axis torque impulse: a uniform draw in +-h, h being the
      // axis' inverse inertia clamped to [0.25, 4.0], divided back by that
      // inverse inertia, rotated by the current orientation, and stashed as
      // mTorque for CalcMoveBallistic's later impulse step.
      CRandomStream& randomStream = *sim->mRngState;
      const auto clampAxis = [](const float invInertia) {
        const float capped = (invInertia > 4.0f) ? 4.0f : invInertia;
        return (capped > 0.25f) ? capped : 0.25f;
      };
      const float halfRangeX = clampAxis(physBody->mInvInertiaTensor.x);
      const float halfRangeY = clampAxis(physBody->mInvInertiaTensor.y);
      const float halfRangeZ = clampAxis(physBody->mInvInertiaTensor.z);
      const moho::math::Vector3f randomAngularAccel{
        randomStream.FRand(-halfRangeX, halfRangeX) / physBody->mInvInertiaTensor.x,
        randomStream.FRand(-halfRangeY, halfRangeY) / physBody->mInvInertiaTensor.y,
        randomStream.FRand(-halfRangeZ, halfRangeZ) / physBody->mInvInertiaTensor.z,
      };
      MultQuadVec(&mTorque, &randomAngularAccel, &physBody->mOrientation);
    }

    // ---- Shared tail: physics integration + layer + writeback ----
    // Both branches land here, and the dead/ballistic one arrives with
    // `control` still zeroed - it contributes no force and no torque this beat,
    // having handed its tumble to `mTorque` for `CalcMoveBallistic` to pick up
    // on the next.
    mPreviousVelocity = physBody->mVelocity;

    physBody->IntegrateFreefallStep(control.force, air_motion::kStepSeconds, control.torque);

    // No terrain collision for a flier: every FAF build, 2025.7.1 included, hot-patches it out of this tail, and FAF's
    // scripts depend on that.
    //
    // (`SPhysBody::IntegrateAngularImpulse`, not this one.)
    //
    // Air.CanFly = true`) call `SetCollisionShape('None')` in OnCreate, and HandleGroundCollision reads
    // `CollisionExtents` unguarded through Entity::GetTerrainCollisionGeom. URA0001O cruises at Elevation 2 on a 1x1
    // footprint, right on HandleGroundCollision's `2 * max(SizeX, SizeZ)` early-out, so the sim thread crashed on the
    // first tick it sat at or below 2.0.
    if (mVertEvent != UMVE_Hover) {
      const ELayer previousLayer2 = unit->mVarDat.mLayerMask;
      unit->mVarDat.mLayerMask = LAYER_Air;
      if (previousLayer2 != LAYER_Air) {
        UNIT_NoteSeenInput(*unit);
        const char* oldLayerName =
          (static_cast<std::uint32_t>(previousLayer2) > static_cast<std::uint32_t>(LAYER_Orbit))
          ? ""
          : Entity::LayerToString(previousLayer2);
        const char* newLayerName = Entity::LayerToString(LAYER_Air);
        unit->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
      }
    }

    VTransform builtTransform{};
    BuildTransformFromSPhysBody(&builtTransform, physBody);
    outTransform.orient_ = builtTransform.orient_;
    outTransform.pos_ = builtTransform.pos_;
  }

  /**
   * see header.
   */
  ETaskStatus CUnitMotion::MotionTick()
  {
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_MotionSleep): a unit at rest takes the short step, which
    // makes the same writes.
    if ((sim_MotionSleep || sim_MotionSleepCheck) && !tMotionSleepFullStep) {
      SStationaryStep step;
      if (CheckStationaryStep(step) == 0) {
        if (sim_MotionSleepCheck) {
          return MotionTickChecked(step);
        }
        ApplyStationaryStep(step);
        return TASKSTATUS_Wait;
      }
    }
#endif

    if (mUnit->IsBeingBuilt()) {
      if (mUnit->mVarDat.mLayerMask == LAYER_Sub) {
        SetMotionVertEvent(UMVE_Bottom);
      }
      return TASKSTATUS_Wait;
    }

    VTransform transform = mUnit->GetTransform();

    if (moho::math::Vector3f::LengthSq(mVelocity) > 0.000001f || mProcessSurfaceCollision) {
      ProcessSurfaceCollisionFromLastMove();
    }

    CUnitCommandQueue* const commandQueue = mUnit->CommandQueue;
#if SCFA_ARCH_64BIT
    const bool mayHaveCommands = mUnit->QueueMayHaveCommands(); // sim_QueueHint: an idle unit's queue is not read
#else
    const bool mayHaveCommands = true;
#endif
    if (
      commandQueue != nullptr && mayHaveCommands && !commandQueue->mCommandVec.empty() &&
      commandQueue->mCommandVec.front().HasValue()
    ) {
      mPreparationTick = 0;
    } else if (mPreparationTick == 0) {
      mPreparationTick = static_cast<std::int32_t>(mUnit->SimulationRef->mCurTick);
    }

    ProcessFuelLevels();

    // One shared out-lane, seeded to 1.0 before the state switch. The CalcMove*
    // steps only overwrite it when the unit actually moved, so an idle unit
    // still hands MoveTo a whole-tick fraction. MoveTo divides by it to derive
    // the transform interpolation rate; a zero here (the previous per-case
    // `= 0.0f` seed) produced an infinite rate and NaN-poisoned every
    // interpolated user-side transform.
    float moveTimeFraction = 1.0f;

    switch (mMotionState) {
    case kUnitMotionStateAttached: {
      mVelocity = moho::math::Vector3f::ZERO;
      mAcceleration = moho::math::Vector3f::ZERO;
      mPos = mUnit->GetPosition();

      if (mUnit->mAttachInfo.HasAttachTarget()) {
        Entity* const attachTargetEntity = mUnit->mAttachInfo.GetAttachTargetEntity();
        Unit* const attachTargetUnit = attachTargetEntity->IsUnit();
        if (attachTargetUnit == nullptr || attachTargetUnit->GetFocusEntity() != static_cast<Entity*>(mUnit)) {
          mUnit->SetCurrentLayer(attachTargetEntity->mVarDat.mLayerMask);
        }
        return TASKSTATUS_Wait;
      }

      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();
      SetMotionState(blueprint->Air.CanFly ? kUnitMotionStateNone : kUnitMotionStateBallistic);
      mUnit->SetCurrentLayer(LAYER_Air);
      mProcessSurfaceCollision = true;
      MoveTo(transform, 1.0f);
      return TASKSTATUS_Wait;
    }

    case kUnitMotionStateBallistic: {
      CalcMoveBallistic(transform, &moveTimeFraction);
      MoveTo(transform, moveTimeFraction);
      return TASKSTATUS_Wait;
    }

    case kUnitMotionStateCrashed:
      return TASKSTATUS_Wait;

    default: {
      const RUnitBlueprint* const blueprint = mUnit->GetBlueprint();

      if (blueprint->Air.CanFly) {
        if (mUnit->IsUnitState(UNITSTATE_Immobile) || mUnit->mUnitVarDat.mStunTicks) {
          SetMotionHorzEvent(kUnitMotionHorzEventStopped);
          return TASKSTATUS_Wait;
        }

        CalcMoveAir(transform, &moveTimeFraction);
        MoveTo(transform, moveTimeFraction);
        return TASKSTATUS_Wait;
      }

      if (mUnit->IsUnitState(UNITSTATE_Immobile) || mUnit->mUnitVarDat.mStunTicks) {
        mFollowingWaypoint = nullptr;
        mNextWaypoint = nullptr;

        const bool moveSucceeded = mUnit->IsDead() ? false : CalcMoveCommon(transform, nullptr);
        ProcessCommonMotionState(moveSucceeded);
        if (mLayerTransitionTicks != 0.0f) {
          MoveTo(transform, 1.0f);
        }
        return TASKSTATUS_Wait;
      }

      if (moho::math::Vector3f::LengthSq(mVelocity) > 0.000001f) {
        UpdateCurrentLayer();
        mUnit->UpdateTerrainType(transform.pos_);
      }

      if (blueprint->Physics.MotionType == RULEUMT_Hover) {
        CalcMoveHover(transform, &moveTimeFraction);
        MoveTo(transform, moveTimeFraction);
        return TASKSTATUS_Wait;
      }

      if (mUnit->mVarDat.mLayerMask == LAYER_Land || mUnit->mVarDat.mLayerMask == LAYER_Seabed) {
        CalcMoveLand(transform, &moveTimeFraction);
      } else {
        CalcMoveWater(transform, &moveTimeFraction);
      }
      MoveTo(transform, moveTimeFraction);
      return TASKSTATUS_Wait;
    }
    }
  }

#if SCFA_ARCH_64BIT // sim_MotionSleep
  /**
   * Every input MotionTick's default land/water path reads, as a guard; the number returned names the first that fails
   * (design: tmp/claude/sim2/motion-sleep/design.md).
   */
  int CUnitMotion::CheckStationaryStep(
    SStationaryStep& out
  ) const
  {
    Unit* const unit = mUnit;
    if (unit->IsBeingBuilt()) {
      return 1; // MotionTick's being-built branch
    }
    if (moho::math::Vector3f::LengthSq(mVelocity) > 0.000001f || mProcessSurfaceCollision) {
      return 2; // ProcessSurfaceCollisionFromLastMove; CalcMoveLand's ground snap
    }
    if (!unit->IsDead() && mFuelUseTime > 0.0f) {
      return 3; // ProcessFuelLevels
    }
    if (
      mMotionState == kUnitMotionStateAttached || mMotionState == kUnitMotionStateBallistic ||
      mMotionState == kUnitMotionStateCrashed
    ) {
      return 4;
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (blueprint->Air.CanFly) {
      return 5;
    }
    if (unit->IsUnitState(UNITSTATE_Immobile) || unit->mUnitVarDat.mStunTicks) {
      return 6;
    }
    if (blueprint->Physics.MotionType == RULEUMT_Hover) {
      return 7;
    }
    if (unit->IsDead()) {
      return 8; // CalcMoveLand/CalcMoveWater skip CalcMoveCommon
    }

    // Unit::GetVelocity reads mVelocity on every layer but air.
    const ELayer layer = unit->mVarDat.mLayerMask;
    const bool onLand = layer == LAYER_Land || layer == LAYER_Seabed;
    if (!onLand && layer != LAYER_Water && layer != LAYER_Sub) {
      return 9;
    }
    if (mLayerTransitionTicks != 0.0f) {
      return 10; // TransitionBetweenLayers
    }

    // CalcMoveCommon: a slaved weapon's target turns the unit (and keeps mTurningToSlavedTarget). HasSlavedTarget only
    // returns a weapon whose blueprint is SlavedToBody; a unit with none (noted once, weapons are only added by
    // CreateWeapon and their blueprints never change) needs no walk over its weapons' targets.
    if (CAiAttackerImpl* const attacker = unit->AiAttacker; attacker != nullptr) {
      if (mSlavedWeaponHint == 0u) {
        mSlavedWeaponHint = 1u;
        for (const UnitWeapon* const weapon : attacker->mWeapons) {
          if (
            weapon != nullptr && weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->SlavedToBody != 0u
          ) {
            mSlavedWeaponHint = 2u;
            break;
          }
        }
      }
      if (mSlavedWeaponHint == 2u) {
        UnitWeapon* slavedWeapon = nullptr;
        CAiTarget* const slavedTarget = attacker->HasSlavedTarget(&slavedWeapon);
        if (slavedTarget != nullptr && slavedTarget->HasTarget() && slavedWeapon != nullptr) {
          return 11;
        }
      }
    }
    if (!IsOnValidLayer()) {
      return 12; // health loss
    }
    if (mNextWaypoint != nullptr && !mIsBeingPushed) {
      return 13; // the waypoint branch
    }

    const VTransform& transform = unit->GetTransform();

    // CalcMoveCommon: an idle unit turns toward its formation heading unless already aligned. Without a formation
    // (GetFormationVector returns zero) and a zero mFormationVec there is nothing to turn to whatever the
    // navigator's status, so the navigator is not read.
    IAiNavigator* const navigator = unit->AiNavigator;
    const bool mayTurnToFormation = unit->mInfoCache.HasFormation() || !IsVector3fBinaryZero(mFormationVec);
    if (mayTurnToFormation && navigator != nullptr && navigator->GetStatus() == AINAVSTATUS_Idle) {
      moho::math::Vector3f formationVector = unit->GetFormationVector();
      if (IsVector3fBinaryZero(formationVector)) {
        formationVector = mFormationVec;
      }
      if (!IsVector3fBinaryZero(formationVector)) {
        const moho::math::Vector3f formationDestination{
          transform.pos_.x + formationVector.x,
          transform.pos_.y + formationVector.y,
          transform.pos_.z + formationVector.z,
        };
        if (!IsSteeringAligned(BuildSteeringParamsFromTransform(unit, transform, formationDestination))) {
          return 14;
        }
      }
    }

    // CalcMoveCommon's at-rest test, with its own sum order.
    const float speedSq = surface_motion::SpeedSqYZX(mVelocity);
    if (!(speedSq < kCommonMoveVelocityStopThresholdSq)) {
      return 15;
    }

    bool clearDivingSpeed = false;
    if (!onLand) {
      // HandleDivingAndSurfacing: a unit that is neither diving nor surfacing only clears its dive speed.
      if (std::as_const(*unit).GetAttributes().spawnElevationOffset != 0.0f) {
        if (unit->IsUnitState(UNITSTATE_MovingUp) || unit->IsUnitState(UNITSTATE_MovingDown)) {
          return 16;
        }
        clearDivingSpeed = true;
      }
      // CalcMoveWater snaps to the water while the roll still settles.
      const float rollSq = (mDiveRoll.x * mDiveRoll.x) + (mDiveRoll.y * mDiveRoll.y) + (mDiveRoll.z * mDiveRoll.z);
      if (rollSq > 0.000001f) {
        return 17;
      }
    }

    if (mHorzEvent != kUnitMotionHorzEventStopped) {
      return 18; // ProcessCommonMotionState's event and callback
    }

    std::int32_t preparationTick = mPreparationTick;
    const CUnitCommandQueue* const commandQueue = unit->CommandQueue;
    if (
      commandQueue != nullptr && unit->QueueMayHaveCommands() && !commandQueue->mCommandVec.empty() &&
      commandQueue->mCommandVec.front().HasValue()
    ) {
      preparationTick = 0;
    } else if (preparationTick == 0) {
      preparationTick = static_cast<std::int32_t>(unit->SimulationRef->mCurTick);
    }

    out.transform = transform;
    out.preparationTick = preparationTick;
    out.clearDivingSpeed = clearDivingSpeed;
    return 0;
  }

  void CUnitMotion::ApplyStationaryStep(
    SStationaryStep& step
  )
  {
    mPreparationTick = step.preparationTick;
    mTurningToSlavedTarget = false;
    mAcceleration = {};
    mPos = step.transform.pos_;
    mVelocity = {};
    if (step.clearDivingSpeed) {
      mDivingSpeed = 0.0f;
    }
    MoveTo(step.transform, 1.0f);
  }

  ETaskStatus CUnitMotion::MotionTickChecked(
    const SStationaryStep& predicted
  )
  {
    Unit* const unit = mUnit;
    unsigned char before[sizeof(CUnitMotion)];
    std::memcpy(before, static_cast<const void*>(this), sizeof(CUnitMotion));
    const ELayer layerBefore = unit->mVarDat.mLayerMask;
    const float healthBefore = unit->mVarDat.mHealth;
    const auto statesBefore = unit->mUnitVarDat.mUnitStates;
    const float fuelBefore = unit->mUnitVarDat.mFuelRatio;

    tMotionSleepFullStep = true;
    const ETaskStatus status = MotionTick();
    tMotionSleepFullStep = false;

    // What the short step would have left: the old bytes with its writes made.
    unsigned char expected[sizeof(CUnitMotion)];
    std::memcpy(expected, before, sizeof(CUnitMotion));
    const auto put = [&](const void* const field, const void* const value, const std::size_t bytes) {
      const std::size_t offset = static_cast<std::size_t>(
        static_cast<const unsigned char*>(field) - reinterpret_cast<const unsigned char*>(this)
      );
      std::memcpy(expected + offset, value, bytes);
    };
    const bool notTurning = false;
    const moho::math::Vector3f zero{};
    const float zeroSpeed = 0.0f;
    put(&mPreparationTick, &predicted.preparationTick, sizeof(mPreparationTick));
    put(&mTurningToSlavedTarget, &notTurning, sizeof(mTurningToSlavedTarget));
    put(&mAcceleration, &zero, sizeof(mAcceleration));
    put(&mPos, &predicted.transform.pos_, sizeof(mPos));
    put(&mVelocity, &zero, sizeof(mVelocity));
    if (predicted.clearDivingSpeed) {
      put(&mDivingSpeed, &zeroSpeed, sizeof(mDivingSpeed));
    }
    VTransform pending = predicted.transform;
    NormalizeQuatInPlace(&pending.orient_);

    const char* what = nullptr;
    std::size_t at = 0;
    for (std::size_t i = 0; i < sizeof(CUnitMotion); ++i) {
      if (expected[i] != reinterpret_cast<const unsigned char*>(this)[i]) {
        what = "motion bytes";
        at = i;
        break;
      }
    }
    if (what == nullptr) {
      const Entity& entity = *static_cast<const Entity*>(unit);
      if (std::memcmp(&entity.mPendingTransform, &pending, sizeof(VTransform)) != 0) {
        what = "pending transform";
      } else if (entity.mPendingVelocityScale != 1.0f) {
        what = "pending velocity scale";
      } else if (unit->mVarDat.mLayerMask != layerBefore) {
        what = "layer";
      } else if (std::memcmp(&unit->mVarDat.mHealth, &healthBefore, sizeof(float)) != 0) {
        what = "health";
      } else if (unit->mUnitVarDat.mUnitStates != statesBefore) {
        what = "unit states";
      } else if (std::memcmp(&unit->mUnitVarDat.mFuelRatio, &fuelBefore, sizeof(float)) != 0) {
        what = "fuel";
      } else if (status != TASKSTATUS_Wait) {
        what = "status";
      }
    }
    if (what != nullptr) {
      static std::uint32_t sMismatches = 0u;
      if (++sMismatches <= 50u) {
        scfa::Warnf(
          "MOTIONSLEEP-CHECK unit 0x%08x tick %u: the full step changed the %s (byte %zu)",
          static_cast<unsigned>(unit->id_),
          static_cast<unsigned>(unit->SimulationRef->mCurTick),
          what,
          at
        );
      }
    }
    return status;
  }
#endif

  /**
   * Builds hover-control axes from body velocity delta, gravity compensation,
   * and blueprint bank-factor/elevation scaling.
   */
  void CUnitMotion::CalcHoverOrientation(
    const SPhysBody& body,
    const moho::math::Vector3f& referenceVector,
    VAxes3& outAxes
  )
  {
    air_motion::HoverAxes(
      *mUnit->GetBlueprint(),
      body,
      mPreviousVelocity,
      mUnit->SimulationRef->mPhysConstants->mGravity,
      mCurElevation,
      referenceVector,
      outAxes
    );
  }

  /**
   * Applies roll recoil damping/integration and derives one smoothed tilt axis
   * from current dive state plus unit-facing orientation.
   */
  moho::math::Vector3f CUnitMotion::CalcRollHack()
  {
    moho::math::Vector3f diveTarget{0.0f, 0.0f, 0.0f};

    // MovingUp (state 11) is tested first and pitches against the nose,
    // `(-0.0 - vZ) * diving * 4` (the y lane is -0.0 * diving * 4); MovingDown
    // (state 10) pitches along it.
    if (mUnit->IsUnitState(UNITSTATE_MovingUp)) {
      const VAxes3 axes(mUnit->mVarDat.mCurTransform.orient_);
      diveTarget.x = (platform::Minus(axes.vZ.x) * mDivingSpeed) * kRollHackAxisScale;
      diveTarget.y = (mDivingSpeed * -0.0f) * kRollHackAxisScale;
      diveTarget.z = (platform::Minus(axes.vZ.z) * mDivingSpeed) * kRollHackAxisScale;
    } else if (mUnit->IsUnitState(UNITSTATE_MovingDown)) {
      const VAxes3 axes(mUnit->mVarDat.mCurTransform.orient_);
      diveTarget.x = (axes.vZ.x * mDivingSpeed) * kRollHackAxisScale;
      diveTarget.y = (mDivingSpeed * 0.0f) * kRollHackAxisScale;
      diveTarget.z = (axes.vZ.z * mDivingSpeed) * kRollHackAxisScale;
    }

    surface_motion::SWaterRoll roll{mBodyTiltOffset, mRecoilImpulse, mDiveRoll};
    const moho::math::Vector3f up = surface_motion::RollOnWater(mUnit->GetBlueprint()->Physics, diveTarget, roll);
    mBodyTiltOffset = roll.mTilt;
    mRecoilImpulse = roll.mRecoil;
    mDiveRoll = roll.mDive;
    return up;
  }

  /**
   * Snaps one transform onto water/terrain elevation while incorporating roll
   * hack tilt and submerged-elevation carry behavior.
   */
  VTransform CUnitMotion::SnapToWater(
    const VTransform& sourceTransform
  )
  {
    VTransform snapped = sourceTransform;

    const moho::math::Vector3f rollNormal = CalcRollHack();
    STIMap* const mapData = mUnit->SimulationRef->mMapData;
    CHeightField* const heightField = mapData->GetHeightField();

    const float terrainElevation = heightField->GetElevation(snapped.pos_.x, snapped.pos_.z);

    Unit* const raisedPlatformUnit = mRaisedPlatformUnit.GetObjectPtr();
    float footprintElevation = terrainElevation;
    if (raisedPlatformUnit != nullptr) {
      footprintElevation += raisedPlatformUnit->DistanceToOccupiedRect(&snapped.pos_);
    }

    snapped.pos_.y = surface_motion::HeightInWater(
      terrainElevation,
      footprintElevation,
      mapData->GetWaterElevationAt(snapped.pos_.x, snapped.pos_.z), // Added in our engine implementation: per position
      mSubElevation
    );

    COORDS_Tilt(&snapped.orient_, rollNormal);
    return snapped;
  }

  /**
   * Samples four terrain/raised-platform points under one oriented footprint, recenters Y to their average, applies
   * stand/sink correction, then tilts orientation to the ground normal.
   */
  VTransform CUnitMotion::SnapToGround(
    const VTransform& sourceTransform
  )
  {
    VTransform snapped = sourceTransform;

    Unit* const unit = mUnit;
    if (unit == nullptr) {
      return snapped;
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    Sim* const sim = unit->SimulationRef;
    STIMap* const mapData = sim ? sim->mMapData : nullptr;
    if (blueprint == nullptr || mapData == nullptr) {
      return snapped;
    }

    const bool hoverMotion = blueprint->Physics.MotionType == RULEUMT_Hover;
    Unit* const raisedPlatform = mRaisedPlatformUnit.GetObjectPtr();
    moho::math::Vector3f surfaceNormal{};
    surface_motion::FitToGround(*blueprint, snapped, surfaceNormal, [&](moho::math::Vector3f& corner) {
      return SampleSnapElevation(raisedPlatform, corner, *mapData, hoverMotion);
    }, [&] {
      const CHeightField* const heightField = mapData->GetHeightField();
      return heightField ? heightField->GetElevation(snapped.pos_.x, snapped.pos_.z) : snapped.pos_.y;
    });

    if (hoverMotion) {
      snapped.pos_.y += std::as_const(*unit).GetAttributes().spawnElevationOffset;
      CUnitMotion* const unitMotion = unit->UnitMotion;
      if (unitMotion != nullptr) {
        surfaceNormal =
          surface_motion::SwayingNormal(surfaceNormal, unitMotion->mBodyTiltOffset, unitMotion->mWobbleOffset);
      }
    }

    COORDS_Tilt(&snapped.orient_, surfaceNormal);
    return snapped;
  }

  /**
   * Ticks fuel consumption/refueling state, drives refuel callbacks, and manages the per-motion maintenance economy
   * request lane used for staging-platform repair while refueling.
   */
  void CUnitMotion::ProcessFuelLevels()
  {
    Unit* const unit = mUnit;
    if (unit->IsDead() || mFuelUseTime <= 0.0f) {
      return;
    }

    const float previousFuelRatio = unit->mUnitVarDat.mFuelRatio;
    float nextFuelRatio = previousFuelRatio;

    if (IsRefuelVertEvent(mVertEvent)) {
      const RUnitBlueprint* const unitBlueprint = unit->GetBlueprint();
      float fuelDelta = (unitBlueprint->Physics.FuelRechargeRate / mFuelUseTime) * kFuelTickScale;
      const bool needsRepair = unit->mVarDat.mMaxHealth > unit->mVarDat.mHealth;
      Unit* const stagingPlatform = unit->GetStagingPlatform();

      if (stagingPlatform != nullptr) {
        const RUnitBlueprint* const stagingBlueprint = stagingPlatform->GetBlueprint();
        fuelDelta *= stagingBlueprint->AI.RefuelingMultiplier;

        if (!mHasDoneCallback && previousFuelRatio < 1.0f) {
          mHasDoneCallback = true;
          (void)unit->RunScript("OnStartRefueling");
        }

        if (needsRepair) {
          if (mEconomyRequest != nullptr) {
            if (
              mEconomyRequest->mGranted.energy >= mRepairConsumption.energy &&
              mEconomyRequest->mGranted.mass >= mRepairConsumption.mass
            ) {
              const SEconValue granted = TakeGrantedResourcesAndReset(mEconomyRequest);
              unit->mUnitVarDat.mResourcesSpent.ENERGY += granted.energy;
              unit->mUnitVarDat.mResourcesSpent.MASS += granted.mass;
              static_cast<Entity*>(unit)->AdjustHealth(
                static_cast<Entity*>(stagingPlatform), stagingBlueprint->AI.RefuelingRepairAmount * kFuelTickScale
              );
            }
          } else {
            mHasDoneCallback = true;
            mRepairConsumption.energy = stagingBlueprint->AI.RepairConsumeEnergy;
            mRepairConsumption.mass = stagingBlueprint->AI.RepairConsumeMass;

            CEconomy* const economy = unit->ArmyRef ? unit->ArmyRef->GetEconomy() : nullptr;
            ReplaceEconomyRequestPointer(mEconomyRequest, CreateEconomyRequest(mRepairConsumption, economy));

            unit->mUnitVarDat.mMaintainenceCost.ENERGY = mRepairConsumption.energy;
            unit->mUnitVarDat.mMaintainenceCost.MASS = mRepairConsumption.mass;
          }
        }
      } else {
        fuelDelta *= kFuelTickScale;
      }

      if (mHasDoneCallback && previousFuelRatio > kFuelRefuelDoneThreshold && !needsRepair) {
        ReplaceEconomyRequestPointer(mEconomyRequest, nullptr);
        ClearMaintenanceCost(unit);
        mHasDoneCallback = false;
      }

      nextFuelRatio = std::min(previousFuelRatio + fuelDelta, 1.0f);
      if (previousFuelRatio == 0.0f && nextFuelRatio > 0.0f) {
        (void)unit->RunScript("OnGotFuel");
      }
    } else {
      if (mHasDoneCallback) {
        ReplaceEconomyRequestPointer(mEconomyRequest, nullptr);
        ClearMaintenanceCost(unit);
        mHasDoneCallback = false;
      }

      nextFuelRatio = air_motion::DrainedFuel(previousFuelRatio, mFuelUseTime);
      if (nextFuelRatio == 0.0f && previousFuelRatio > 0.0f) {
        (void)unit->RunScript("OnRunOutOfFuel");
      }
    }

    unit->mUnitVarDat.mFuelRatio = nextFuelRatio;
  }
} // namespace moho

namespace moho
{
  struct CUnitMotionConstruct : scfa::SerConstructHelper<CUnitMotion>
  {};

  struct CUnitMotionSerializer : scfa::SerSaveLoadHelper<CUnitMotion>
  {};
} // namespace moho

namespace
{
  moho::CUnitMotionConstruct gCUnitMotionConstruct;

  moho::CUnitMotionSerializer gCUnitMotionSerializer;
} // namespace
