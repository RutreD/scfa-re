// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPathSpline.h"
#include <utility>
#include "legacy/math/X87Math.h"

#include "moho/ai/IFormationInstance.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/misc/Stats.h"
#include "moho/misc/WeakPtr.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/utils/Logging.h"
#include "moho/math/Vector3f.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/reflection/Reflection.h"
#include "platform/NanSign.h"

using namespace moho;

namespace
{
  constexpr float kDegreesToSteeringRadiansPerTick = 0.0017453292f;
  constexpr float kSpeedScalePerTick = 0.1f;
  constexpr float kAccelerationScalePerTick = 0.0099999998f;
  constexpr float kTurnSinePolyA = 0.0076100002f;
  constexpr float kTurnSinePolyB = 0.16605f;
  constexpr float kTurnVectorUnitTolerance = 0.001f;

  /**
   * The scale and both products stay on the x87 stack under the sim's 24-bit precision control: mantissa rounded like
   * float, exponent not, so a product that lands in the float denormal range rounds differently from `mulss`.
   */
  void ScalePlanarToLength(
    float& x,
    float& z,
    const float lengthSq,
    const float length
  ) noexcept
  {
    moho::math::Vector3f planar{x, 0.0f, z};
    fa::ScaleVectorToLengthX87(&planar.x, &planar.x, lengthSq, length);
    x = planar.x;
    z = planar.z;
  }

} // namespace

SteeringParams::SteeringParams(
  Unit* const unit,
  const moho::math::Vector3f& sourcePosition,
  const moho::math::Vector3f& destinationPosition,
  const moho::math::Vector3f& forwardVector,
  const float speedLimit,
  const bool skipDynamicLimits
) noexcept
  : mMaxSpeed(0.0f)
  , mMaxReverseSpeed(0.0f)
  , mMaxAcceleration(0.0f)
  , mMaxBrake(0.0f)
  , mMaxSteer(0.0f)
  , mInvTurnRadius(0.0f)
  , mTurnRate(0.0f)
  , mTurnFacingRate(0.0f)
  , mDeltaX(destinationPosition.x - sourcePosition.x)
  , mDeltaZ(platform::Minus(destinationPosition.z - sourcePosition.z))
  , mForwardXZ{forwardVector.x, platform::Minus(forwardVector.z)}
  , mDistance(0.0f)
  , mDistanceSq(0.0f)
  , mRotateOnSpot(0u)
  , mRotateOnSpotThreshold(0.0f)
{
  mDistanceSq = (mDeltaX * mDeltaX) + (mDeltaZ * mDeltaZ);
  mDistance = std::sqrt(mDistanceSq);
  (void)mForwardXZ.Normalize();

  if (unit == nullptr) {
    return;
  }

  const RUnitBlueprint* const blueprint = unit->GetBlueprint();
  if (blueprint == nullptr) {
    return;
  }

  const UnitAttributes& attributes = std::as_const(*unit).GetAttributes();
  const float turnMult = attributes.turnMult;
  const RUnitBlueprintPhysics& physics = blueprint->Physics;

  mTurnRate = (physics.TurnRate * turnMult) * kDegreesToSteeringRadiansPerTick;
  mTurnFacingRate = (physics.TurnFacingRate * turnMult) * kDegreesToSteeringRadiansPerTick;

  if (skipDynamicLimits) {
    return;
  }

  const float speedMult = attributes.moveSpeedMult;
  const float accMult = attributes.accelerationMult;

  // Added in our engine implementation: the limit has the unit's speed multiplier in it already.
  const bool multiplyOnce = SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes);
  const float limitMult = multiplyOnce ? 1.0f : speedMult;
  const float ownMult = multiplyOnce ? speedMult : 1.0f;

  float maxSpeed = physics.MaxSpeed * ownMult;
  if (!(speedLimit > maxSpeed)) {
    maxSpeed = speedLimit;
  }
  mMaxSpeed = (maxSpeed * limitMult) * kSpeedScalePerTick;

  float maxReverseSpeed = physics.MaxSpeedReverse * ownMult;
  if (!(speedLimit > maxReverseSpeed)) {
    maxReverseSpeed = speedLimit;
  }
  mMaxReverseSpeed = (maxReverseSpeed * limitMult) * kSpeedScalePerTick;

  float maxAcceleration = (physics.MaxAcceleration * accMult) * kAccelerationScalePerTick;
  mMaxAcceleration = maxAcceleration;

  if (physics.MaxBrake != 0.0f) {
    maxAcceleration = (physics.MaxBrake * accMult) * kAccelerationScalePerTick;
  }
  mMaxBrake = maxAcceleration;

  if (physics.MaxSteerForce != 0.0f) {
    mMaxSteer = (physics.MaxSteerForce * accMult) * kAccelerationScalePerTick;
  } else {
    mMaxSteer = mMaxAcceleration;
  }

  if (physics.TurnRadius == 0.0f) {
    mInvTurnRadius = std::numeric_limits<float>::infinity();
  } else {
    mInvTurnRadius = physics.TurnRadius / turnMult;
  }

  mRotateOnSpot = physics.RotateOnSpot;
  mRotateOnSpotThreshold = physics.RotateOnSpotThreshold;
}

SteeringParams::SteeringParams(
  const RUnitBlueprintPhysics& physics,
  const float turnMult,
  const moho::math::Vector3f& sourcePosition,
  const moho::math::Vector3f& destinationPosition,
  const moho::math::Vector3f& forwardVector
) noexcept
  : SteeringParams(nullptr, sourcePosition, destinationPosition, forwardVector, 0.0f, true)
{
  mTurnRate = (physics.TurnRate * turnMult) * kDegreesToSteeringRadiansPerTick;
  mTurnFacingRate = (physics.TurnFacingRate * turnMult) * kDegreesToSteeringRadiansPerTick;
}

namespace moho
{
  SteeringParams BuildSteeringParamsFromTransform(
    Unit* const unit,
    const VTransform& transform,
    const moho::math::Vector3f& destination
  ) noexcept
  {
    return BuildSteeringParamsFromTransform(
      unit->GetBlueprint()->Physics, std::as_const(*unit).GetAttributes().turnMult, transform, destination
    );
  }

  SteeringParams BuildSteeringParamsFromTransform(
    const RUnitBlueprintPhysics& physics,
    const float turnMult,
    const VTransform& transform,
    const moho::math::Vector3f& destination
  ) noexcept
  {
    const moho::math::Quaternionf& q = transform.orient_;
    moho::math::Vector3f forward{};
    forward.x = ((q.x * q.z) + (q.w * q.y)) * 2.0f;
    forward.y = ((q.y * q.z) - (q.w * q.x)) * 2.0f;
    forward.z = 1.0f - (((q.x * q.x) + (q.y * q.y)) * 2.0f);

    moho::math::Vector3f source{};
    source.x = transform.pos_.x;
    source.y = 0.0f;
    source.z = transform.pos_.z;

    return SteeringParams(physics, turnMult, source, destination, forward);
  }
} // namespace moho

/**
 * Computes one steering speed cap from `SteeringParams` by combining
 * rotate-on-spot gating, heading-alignment tests, and turn-radius limits.
 */
float ComputeSteeringSpeedCapFromParams(
  const SteeringParams* const params,
  const float distanceGate
) noexcept
{
  constexpr float kHeadingAlignmentThreshold = 0.98000002f;
  constexpr float kHalfScale = 0.5f;

  if (params->mRotateOnSpot != 0u && params->mRotateOnSpotThreshold > distanceGate) {
    const float deltaX = params->mDeltaX;
    const float deltaZ = params->mDeltaZ;
    const float inverseLength = 1.0f / std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));

    const float headingAlignment =
      (params->mForwardXZ.y * (deltaZ * inverseLength)) + (params->mForwardXZ.x * (deltaX * inverseLength));
    if (headingAlignment < kHeadingAlignmentThreshold) {
      return 0.0f;
    }

    return params->mMaxSpeed;
  }

  const float crossLane = (params->mDeltaZ * params->mForwardXZ.x) - (params->mForwardXZ.y * params->mDeltaX);
  const float turnScale = (crossLane == 0.0f) ? 0.0f : (params->mDistanceSq * kHalfScale) / crossLane;

  const float radiusLimit = params->mInvTurnRadius;
  const float absTurnScale = platform::Abs(turnScale);
  // `comiss abs, limit` / `jb` -- an unordered compare also takes the turn-rate
  // branch.
  if (!(absTurnScale >= radiusLimit)) {
    if (absTurnScale == 0.0f) {
      return params->mMaxSpeed;
    }

    return (params->mTurnRate * absTurnScale) * kHalfScale;
  }

  if (radiusLimit < 0.0f) {
    return 0.0f;
  }

  return radiusLimit;
}

namespace moho
{
  moho::math::Vector2f* RotateDirectionTowardTargetLimited(
    moho::math::Vector2f* const outDirection,
    float maxTurnRadians,
    const float sourceX,
    const float sourceZ,
    const float targetX,
    const float targetZ
  ) noexcept
  {
    // `comiss pi, maxTurn` / `ja` keeps it; an unordered value is clamped to
    // pi.
    if (!(3.1415927f > maxTurnRadians)) {
      maxTurnRadians = 3.1415927f;
    }

    const float sourceLength = std::sqrt((sourceX * sourceX) + (sourceZ * sourceZ));
    const float targetLength = std::sqrt((targetX * targetX) + (targetZ * targetZ));
    const float lengthProduct = sourceLength * targetLength;
    const float maxTurnCos = fa::cos(maxTurnRadians);

    if (lengthProduct == 0.0f) {
      outDirection->x = sourceX;
      outDirection->y = sourceZ;
      return outDirection;
    }

    const float dot = (targetZ * sourceZ) + (targetX * sourceX);
    if (dot >= (maxTurnCos * lengthProduct)) {
      const float scale = sourceLength / targetLength;
      outDirection->x = targetX * scale;
      outDirection->y = targetZ * scale;
      return outDirection;
    }

    const float cross = (targetZ * sourceX) - (sourceZ * targetX);
    const float maxTurnSq = maxTurnRadians * maxTurnRadians;
    float turnSin = (((maxTurnSq * kTurnSinePolyA) - kTurnSinePolyB) * maxTurnSq + 1.0f) * maxTurnRadians;
    // `comiss cross, 0` / `jb` -> an unordered cross also takes the negated
    // (`-0.0f - poly`) sine.
    if (!(cross >= 0.0f)) {
      turnSin = platform::Minus(turnSin);
    }

    moho::math::Vector2f turnVector{maxTurnCos, turnSin};
    if (platform::Abs((turnSin * turnSin + maxTurnCos * maxTurnCos) - 1.0f) > kTurnVectorUnitTolerance) {
      (void)turnVector.Normalize();
    }

    const float rotatedZ = (turnVector.x * sourceZ) + (turnVector.y * sourceX);
    outDirection->x = (turnVector.x * sourceX) - (turnVector.y * sourceZ);
    outDirection->y = rotatedZ;
    return outDirection;
  }
} // namespace moho

namespace moho
{
  moho::math::Quaternionf* BuildHeadingQuaternionFromDirection2D(
    const moho::math::Vector2f* const direction,
    moho::math::Quaternionf* const outOrientation
  ) noexcept
  {
    const float directionX = direction ? direction->x : 0.0f;
    const float negDirectionY = direction ? platform::Minus(direction->y) : 0.0f;

    moho::math::Vector3f matrixRows[3]{};
    matrixRows[0].x = negDirectionY;
    matrixRows[0].y = 0.0f;
    matrixRows[0].z = platform::Minus(directionX);
    matrixRows[1].x = 0.0f;
    matrixRows[1].y = 1.0f;
    matrixRows[1].z = 0.0f;
    matrixRows[2].x = directionX;
    matrixRows[2].y = 0.0f;
    matrixRows[2].z = negDirectionY;

    moho::math::Quaternionf temp{};
    (void)moho::MatrixToQuat(matrixRows, &temp);
    *outOrientation = temp;
    return outOrientation;
  }
} // namespace moho

scfa::RType* CAiPathSpline::sType = nullptr;
scfa::RType* SContinueInfo::sType = nullptr;
scfa::RType* CPathPoint::sType = nullptr;

namespace
{
  class FastVectorCPathPointTypeInfo final : public scfa::RType, public scfa::RIndexed
  {
  public:
    /**
     * Frees the `RType` base's two `fa::vector<RField>` storage lanes (`bases_` and `fields_`), and conditionally
     * deletes `this`.
     */
    ~FastVectorCPathPointTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;
    [[nodiscard]] fa::string GetLexical(const scfa::RRef& ref) const override;
    [[nodiscard]] const scfa::RIndexed* IsIndexed() const override;
    void Init() override;
    scfa::RRef SubscriptIndex(void* obj, int ind) const override;
    size_t GetCount(void* obj) const override;
    /**
     * Resizes one reflected `fastvector<CPathPoint>` lane and fills new slots
     * with zero vectors plus `PPS_7` state.
     */
    void SetCount(void* obj, int count) const override;
  };
} // namespace

namespace
{
  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::ECollisionType, int> gECollisionTypePrimitiveSerializer;

  /**
   * Registers itself at start-up, and the template's own destructor takes it out of its list.
   */
  scfa::PrimitiveSerHelper<moho::EPathPointState, int> gEPathPointStatePrimitiveSerializer;

  /**
   * Constructing it runs MSVC's compiler-generated dynamic initializer for this
   * global (__xc_a-reachable).
   */
  moho::CPathPointSerializer gCPathPointSerializer;

  scfa::RType* gFastVectorCPathPointType = nullptr;
  scfa::RType* gPathSplineContinuationType = nullptr;
  template <typename TSerializer>
  [[nodiscard]] scfa::SerHelperBase* SerializerSelfNode(
    TSerializer& serializer
  ) noexcept
  {
    return static_cast<scfa::SerHelperBase*>(&serializer.mHelperNext);
  }

  template <typename TSerializer>
  void InitializeSerializerNode(
    TSerializer& serializer
  ) noexcept
  {
    scfa::SerHelperBase* const self = SerializerSelfNode(serializer);
    serializer.mHelperNext = self;
    serializer.mHelperPrev = self;
  }

  template <typename TSerializer>
  [[nodiscard]] scfa::SerHelperBase* UnlinkSerializerNode(
    TSerializer& serializer
  ) noexcept
  {
    if (serializer.mHelperNext != nullptr && serializer.mHelperPrev != nullptr) {
      serializer.mHelperNext->mPrev = serializer.mHelperPrev;
      serializer.mHelperPrev->mNext = serializer.mHelperNext;
    }

    scfa::SerHelperBase* const self = SerializerSelfNode(serializer);
    serializer.mHelperPrev = self;
    serializer.mHelperNext = self;
    return self;
  }

  /**
   * Resolves and caches the reflected runtime type for `ECollisionType`.
   */
  [[nodiscard]] scfa::RType* ResolveECollisionTypeTypePrimary()
  {
    return scfa::RTypeOf<moho::ECollisionType>();
  }

  [[nodiscard]] scfa::RType* ResolveECollisionTypeType()
  {
    return ResolveECollisionTypeTypePrimary();
  }

  [[nodiscard]] moho::SCollisionInfoTypeInfo* AcquireSCollisionInfoTypeInfo()
  {
    static moho::SCollisionInfoTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] moho::ECollisionTypeTypeInfo* AcquireECollisionTypeTypeInfo()
  {
    static moho::ECollisionTypeTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] FastVectorCPathPointTypeInfo* AcquireFastVectorCPathPointType()
  {
    static FastVectorCPathPointTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* preregister_FastVectorCPathPointType();

  [[nodiscard]] scfa::RType* ResolveFastVectorCPathPointType()
  {
    if (gFastVectorCPathPointType == nullptr) {
      gFastVectorCPathPointType = scfa::LookupRType(typeid(scfa::fastvector<moho::CPathPoint>));
      if (gFastVectorCPathPointType == nullptr) {
        gFastVectorCPathPointType = preregister_FastVectorCPathPointType();
      }
    }
    return gFastVectorCPathPointType;
  }

  [[nodiscard]] scfa::RType* ResolvePathSplineContinuationType()
  {
    if (gPathSplineContinuationType == nullptr) {
      gPathSplineContinuationType = SContinueInfo::sType;
      if (gPathSplineContinuationType == nullptr) {
        gPathSplineContinuationType = scfa::LookupRType(typeid(moho::SContinueInfo));
        SContinueInfo::sType = gPathSplineContinuationType;
      }
    }
    return gPathSplineContinuationType;
  }

  /**
   * Reads one contiguous `fastvector<CPathPoint>` payload: element count, resizes to that count via
   * `fastvector::Resize` (the canonical `scfa::fastvector<T>::Resize` for this 28-byte element).
   */
  void LoadFastVectorCPathPoint(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    auto& vec = *static_cast<scfa::core::FastVectorInline<moho::CPathPoint>*>(objectPtr);
    unsigned int count = 0;
    archive->ReadCount(&count);

    moho::CPathPoint fill{};
    fill.mState = moho::EPathPointState::PPS_7;
    vec.resize(count, fill);

    scfa::RType* const elementType = scfa::RTypeOf<moho::CPathPoint>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Read(elementType, &vec[i], owner);
    }
  }

  /**
   * The element type is resolved through `moho::CPathPoint::sType2` directly (lazily populated via `scfa::LookupRType`
   * on first use, matching the class's own public static member) rather than through this file's generic.
   */
  void SaveFastVectorCPathPoint(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int,
    scfa::RRef* ownerRef
  )
  {
    if (!archive || objectPtr == 0) {
      return;
    }

    const auto& vec = *static_cast<const scfa::fastvector<moho::CPathPoint>*>(objectPtr);
    const unsigned int count = static_cast<unsigned int>(vec.size());
    archive->WriteUInt(count);

    scfa::RType* const elementType = scfa::RTypeOf<moho::CPathPoint>();
    const scfa::RRef owner = ownerRef ? *ownerRef : scfa::RRef{};
    for (unsigned int i = 0; i < count; ++i) {
      archive->Write(elementType, const_cast<moho::CPathPoint*>(&vec[i]), owner);
    }
  }

  /**
   * Constructs and preregisters startup RTTI descriptor for
   * `scfa::fastvector<CPathPoint>`.
   */
  [[nodiscard]] scfa::RType* preregister_FastVectorCPathPointType()
  {
    FastVectorCPathPointTypeInfo* const type = AcquireFastVectorCPathPointType();
    scfa::PreRegisterRType(typeid(scfa::fastvector<moho::CPathPoint>), type);
    return type;
  }

  /**
   * Constructs and preregisters `EPathPointStateTypeInfo` in static startup
   * storage.
   */
  [[nodiscard]] scfa::REnumType* construct_EPathPointStateTypeInfo()
  {
    static moho::EPathPointStateTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::EPathPointState), &sInstance);
    return &sInstance;
  }

  /**
   * Constructs and preregisters `CPathPointTypeInfo` in static startup storage.
   */
  [[nodiscard]] scfa::RType* construct_CPathPointTypeInfo()
  {
    static moho::CPathPointTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(moho::CPathPoint), &sInstance);
    return &sInstance;
  }

} // namespace

void moho::ResetCollisionInfo(
  SCollisionInfo& info
)
{
  info.mUnit.UnlinkFromOwnerChain();
  info.mPos = moho::math::Vector3f::Zero();
  info.mCollisionType = COLLISIONTYPE_None;
  info.mTickGate = -1;
}

void SCollisionInfo::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const weakUnitType = scfa::RTypeOf<WeakPtr<Unit>>();
  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  scfa::RType* const collisionType = ResolveECollisionTypeType();
  SCFA_ASSERT(weakUnitType != nullptr);
  SCFA_ASSERT(vectorType != nullptr);
  SCFA_ASSERT(collisionType != nullptr);

  archive->Read(weakUnitType, &mUnit, ownerRef);
  archive->Read(vectorType, &mPos, ownerRef);
  archive->Read(collisionType, &mCollisionType, ownerRef);
  {
    unsigned int value{};
    archive->ReadUInt(&value);
    mTickGate = static_cast<decltype(mTickGate)>(value);
  }
}

void SCollisionInfo::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const weakUnitType = scfa::RTypeOf<WeakPtr<Unit>>();
  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  scfa::RType* const collisionType = ResolveECollisionTypeType();
  SCFA_ASSERT(weakUnitType != nullptr);
  SCFA_ASSERT(vectorType != nullptr);
  SCFA_ASSERT(collisionType != nullptr);

  archive->Write(weakUnitType, const_cast<WeakPtr<Unit>*>(&mUnit), ownerRef);
  archive->Write(vectorType, const_cast<moho::math::Vector3f*>(&mPos), ownerRef);
  archive->Write(collisionType, const_cast<ECollisionType*>(&mCollisionType), ownerRef);
  archive->WriteUInt(static_cast<unsigned int>(mTickGate));
}

void SContinueInfo::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  scfa::RType* const stateType = scfa::RTypeOf<moho::EPathPointState>();
  SCFA_ASSERT(vectorType != nullptr);
  SCFA_ASSERT(stateType != nullptr);

  archive->Read(vectorType, &mOldPosition, ownerRef);
  archive->Read(vectorType, &mOldDirection, ownerRef);
  archive->Read(vectorType, &mOldVelocity, ownerRef);
  archive->Read(stateType, &mState, ownerRef);
}

void SContinueInfo::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  scfa::RType* const stateType = scfa::RTypeOf<moho::EPathPointState>();
  SCFA_ASSERT(vectorType != nullptr);
  SCFA_ASSERT(stateType != nullptr);

  archive->Write(vectorType, const_cast<moho::math::Vector3f*>(&mOldPosition), ownerRef);
  archive->Write(vectorType, const_cast<moho::math::Vector3f*>(&mOldDirection), ownerRef);
  archive->Write(vectorType, const_cast<moho::math::Vector3f*>(&mOldVelocity), ownerRef);
  archive->Write(stateType, const_cast<EPathPointState*>(&mState), ownerRef);
}

CAiPathSpline::CAiPathSpline()
  : mCurrentNodeIndex(0)
  , mNodeCount(0)
  , mPathType(PT_0)
  , mContinuation{moho::math::Vector3f::Zero(), moho::math::Vector3f::Zero(), moho::math::Vector3f::Zero(), PPS_8}
  , mTailWord(0)
{
  ResetNodesToInline();
}

CAiPathSpline::~CAiPathSpline()
{
  ResetNodesToInline();
}

void CAiPathSpline::ResetNodesToInline()
{
  nodes.ResetStorageToInline();
}

CPathPoint* CAiPathSpline::TryGetNode(
  const std::uint32_t index
)
{
  if (index >= mNodeCount) {
    return nullptr;
  }
  return &nodes[index];
}

const CPathPoint* CAiPathSpline::TryGetNode(
  const std::uint32_t index
) const
{
  if (index >= mNodeCount) {
    return nullptr;
  }
  return &nodes[index];
}

/**
 * Predicts where the unit comes to rest if it brakes from here, and records that path as spline nodes. Each iteration
 * applies full reverse thrust to the current velocity, clamps the result to the blueprint's brake and speed limits.
 */
int CAiPathSpline::Update(
  Unit* const unit,
  const int updateMode
)
{
  UNIT_NoteOwnInput(*unit); // its motion points to the nodes, and new ones come to the same place
  ResetNodesToInline();
  nodes.Clear();
  mPathType = static_cast<EPathType>(updateMode);
  mCurrentNodeIndex = 0;
  mNodeCount = 0;

  // The hull's facing, straight from the orientation - not flattened and not
  // renormalised, so a pitched or rolled hull contributes its real heading.
  const moho::math::Vector3f forward = moho::QuatForwardAxis(unit->GetTransform().orient_);

  CPathPoint point{};
  point.mPosition = unit->GetPosition();
  point.mDirection = forward;
  point.mState = PPS_1;

  const float speedLimit = unit->mInfoCache.mFormationTopSpeed;

  const moho::math::Vector3f velocity = unit->GetVelocity();
  const float speed = std::sqrt((velocity.x * velocity.x) + (velocity.y * velocity.y) + (velocity.z * velocity.z));

  // Momentum carried into the simulation: the facing scaled to the current
  // speed, so a unit that is stationary but pointed somewhere contributes no
  // travel.
  moho::math::Vector3f step = forward;
  (void)VecSetLength(&step, speed);

  // A stopped unit has no travel direction, and every later use is a dot
  // product whose sign is all that matters.
  moho::math::Vector3f travelDirection{
    std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()
  };
  if (speed != 0.0f) {
    const float inverseSpeed = 1.0f / speed;
    travelDirection =
      moho::math::Vector3f{velocity.x * inverseSpeed, velocity.y * inverseSpeed, velocity.z * inverseSpeed};
  }

  const RUnitBlueprintPhysics& physics = unit->GetBlueprint()->Physics;
  STIMap* const map = unit->SimulationRef->mMapData;
  CHeightField* const heightField = map->mHeightField.get();

  // Reversing: the hull is travelling against its facing, so the momentum
  // that gets braked points backwards too.
  const float facingAlignment =
    (travelDirection.y * forward.y) + (travelDirection.z * forward.z) + (travelDirection.x * forward.x);
  if (facingAlignment < 0.0f) {
    step = moho::math::Vector3f{platform::Minus(step.x), platform::Minus(step.y), platform::Minus(step.z)};
    point.mState = PPS_2;
  }

  do {
    // Snapshot for whoever regenerates this spline next tick.
    mContinuation.mOldDirection = forward;
    mContinuation.mOldPosition = point.mPosition;
    mContinuation.mOldVelocity = step;
    mContinuation.mState = PPS_0;

    // One unit further along the current heading - enough for the steering
    // build to derive a direction, which is all it is used for here.
    const moho::math::Vector3f target{
      point.mPosition.x + travelDirection.x,
      point.mPosition.y + travelDirection.y,
      point.mPosition.z + travelDirection.z
    };

    SteeringParams steering(unit, point.mPosition, target, travelDirection, speedLimit, false);
    if (mPathType == PT_4) {
      steering.mMaxAcceleration = steering.mMaxAcceleration * 2.0f;
      steering.mMaxBrake = steering.mMaxBrake * 2.0f;
    }

    // Planar frame: x as-is, z negated. The negation is undone when the
    // result is written back to the position and the stored velocity.
    const float planarX = step.x;
    const float planarZ = platform::Minus(step.z);
    float brakeX = platform::Minus(step.x);
    float brakeZ = step.z;

    float planarSpeedSq = (planarZ * planarZ) + (planarX * planarX);
    float newVelocityX = planarX;
    float newVelocityZ = planarZ;

    if (planarSpeedSq > 0.0f) {
      const bool opposingTravel = ((brakeZ * planarZ) + (brakeX * planarX)) <= 0.0f;
      const float thrustLimit = opposingTravel ? steering.mMaxBrake : steering.mMaxAcceleration;

      const float brakeMagnitudeSq = (brakeZ * brakeZ) + (brakeX * brakeX);
      if (brakeMagnitudeSq > (thrustLimit * thrustLimit)) {
        ScalePlanarToLength(brakeX, brakeZ, brakeMagnitudeSq, thrustLimit);
      }

      newVelocityX = brakeX + planarX;
      newVelocityZ = brakeZ + planarZ;

      const float newSpeedSq = (newVelocityZ * newVelocityZ) + (newVelocityX * newVelocityX);
      if (newSpeedSq > (steering.mMaxSpeed * steering.mMaxSpeed)) {
        ScalePlanarToLength(newVelocityX, newVelocityZ, newSpeedSq, steering.mMaxSpeed);
      }

      if (((newVelocityZ * newVelocityZ) + (newVelocityX * newVelocityX)) <= 1.0e-6f) {
        // Braked to a standstill - stop advancing, and let the terminal test
        // below decide whether the path ends here.
        step = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
        planarSpeedSq = 0.0f;
      } else {
        point.mPosition.x = newVelocityX + point.mPosition.x;
        point.mPosition.z = platform::Minus(newVelocityZ) + point.mPosition.z;
        step = moho::math::Vector3f{newVelocityX, 0.0f, platform::Minus(newVelocityZ)};
      }
    }

    if (std::isnan(point.mPosition.x) || std::isnan(point.mPosition.y) || std::isnan(point.mPosition.z)) {
      // Diagnostic dump kept as the original wrote it - the operands that
      // produced the NaN are what makes this reproducible.
      const moho::math::Vector3f& currentPosition = unit->GetPosition();
      scfa::Logf("unit = %s\n", unit->GetBlueprint()->mBlueprintId.c_str());
      scfa::Logf("curPos = %f, %f, %f\n", currentPosition.x, currentPosition.y, currentPosition.z);
      scfa::Logf("oldVel = %f, %f\n", step.x, -step.z);
      scfa::Logf("v = %f, %f\n", newVelocityX, newVelocityZ);
      const moho::math::Vector3f& previousVelocity = mContinuation.mOldVelocity;
      scfa::Logf(
        "prevSpeed = %f\n",
        std::sqrt(
          (previousVelocity.x * previousVelocity.x) + (previousVelocity.y * previousVelocity.y) +
          (previousVelocity.z * previousVelocity.z)
        )
      );
      scfa::Logf(
        "prevPos = %f, %f, %f\n",
        mContinuation.mOldPosition.x,
        mContinuation.mOldPosition.y,
        mContinuation.mOldPosition.z
      );
      scfa::Logf("acc = %f, %f\n", brakeX, brakeZ);
    }

    if (planarSpeedSq <= 1.0e-6f && (updateMode == 3 || (updateMode == 4 && nodes.size() > 5))) {
      point.mState = PPS_8;
    }

    // Nodes sit on the surface the hull actually rides.
    const float groundElevation = heightField->GetElevation(point.mPosition.x, point.mPosition.z);
    const ERuleBPUnitMovementType motionType = physics.MotionType;
    if (motionType == RULEUMT_Water || motionType == RULEUMT_AmphibiousFloating || motionType == RULEUMT_Hover) {
      float surface = groundElevation;
      // Added in our engine implementation (water bodies): the level at the point;
      // -10000 without water.
      const float waterElevation = map->GetWaterElevationAt(point.mPosition.x, point.mPosition.z);
      if (waterElevation > surface) {
        surface = waterElevation;
      }
      point.mPosition.y = surface;
    } else {
      point.mPosition.y = groundElevation;
    }

    nodes.PushBack(point);
  } while (point.mState != PPS_8);

  mNodeCount = static_cast<std::uint32_t>(nodes.size());
  return static_cast<int>(mNodeCount);
}

namespace
{
  /**
   * Node budget for a spline generated while the unit follows a formation
   * command (a process global initialised to 5). Only
   * `CAiPathSpline::Generate` reads it.
   */
  int sFormationPathNodeLimit = 5;

  constexpr int kDefaultPathNodeLimit = 20;
  constexpr float kStoppedSpeedRatio = 0.0099999998f;
  constexpr float kHeadingBlendNew = 0.2f;
  constexpr float kHeadingBlendOld = 0.80000001f;
  constexpr float kForwardAlignedCos = 0.866f;
  constexpr float kReverseAlignedCos = 0.15000001f;

  /**
   * Forward axis of a unit orientation. A unit pitched almost straight up or down (|forward.y| > 0.99) has no usable
   * heading and falls back to +Z.
   */
  [[nodiscard]] moho::math::Vector3f HeadingFromOrientation(
    const moho::math::Quaternionf& orient
  ) noexcept
  {
    moho::math::Vector3f forward = moho::QuatForwardAxis(orient);
    if (platform::Abs(forward.y) > 0.99000001f) {
      forward = moho::math::Vector3f{0.0f, 0.0f, 1.0f};
    }
    return forward;
  }

  /**
   * Unit direction of an XZ delta whose length is already known.
   */
  [[nodiscard]] moho::math::Vector3f DirectionOfDelta(
    const float deltaX,
    const float deltaZ,
    const float length
  ) noexcept
  {
    if (length == 0.0f) {
      constexpr float kMax = std::numeric_limits<float>::max();
      return moho::math::Vector3f{kMax, kMax, kMax};
    }
    const float invLength = 1.0f / length;
    return moho::math::Vector3f{invLength * deltaX, invLength * 0.0f, invLength * deltaZ};
  }

  /**
   * Distance needed to brake from `speedPerTick` (converted back to units per
   * second) with the stronger of the blueprint's acceleration and brake.
   */
  [[nodiscard]] float BrakingDistanceFor(
    const RUnitBlueprintPhysics& physics,
    const float speedPerTick
  ) noexcept
  {
    float decel = physics.MaxAcceleration;
    if (physics.MaxBrake > decel) {
      decel = physics.MaxBrake;
    }
    if (decel <= 0.0f) {
      return 0.0f;
    }
    const float speedPerSecond = speedPerTick * 10.0f;
    return (speedPerSecond * speedPerSecond) / (decel * 2.0f);
  }

  [[nodiscard]] float LargerBlueprintExtent(
    const Unit& unit
  ) noexcept
  {
    const RUnitBlueprint* const blueprint = unit.GetBlueprint();
    float extent = blueprint->mSizeX;
    if (blueprint->mSizeZ > extent) {
      extent = blueprint->mSizeZ;
    }
    return extent;
  }
} // namespace

/**
 * Integrates the unit's steering physics tick by tick from its current pose (or the continuation pose of the previous
 * spline) toward `destination`, emitting one CPathPoint per tick until the node budget, the destination.
 */
void CAiPathSpline::Generate(
  Unit* const unit,
  const moho::math::Vector3f& destination,
  const int pathType,
  const bool allowContinuation
)
{
  if (unit->IsDead()) {
    scfa::Logf("Trying to generate a path spline for a killed unit!!!");
    return;
  }

  UNIT_NoteOwnInput(*unit); // as in `Update`
  ResetNodesToInline();
  mPathType = static_cast<EPathType>(pathType);
  mCurrentNodeIndex = 0;
  mNodeCount = 0;

  const RUnitBlueprintPhysics& physics = unit->GetBlueprint()->Physics;
  int nodeLimit = kDefaultPathNodeLimit;
  if (unit->GetFormation() != nullptr && unit->GetFormation()->CommandIsForm()) {
    nodeLimit = sFormationPathNodeLimit;
  }
  if (physics.TurnRadius > physics.TurnRate) {
    nodeLimit *= 3;
  }

  bool doBackup = false;
  const float topSpeed = unit->mInfoCache.mFormationTopSpeed;
  moho::math::Vector3f forward = HeadingFromOrientation(unit->GetTransform().orient_);

  CPathPoint point{};
  point.mPosition = unit->GetPosition();
  point.mDirection = forward;
  point.mState = PPS_7;

  const SFootprint& footprint = unit->GetFootprint();
  [[maybe_unused]] const int destinationCellZ =
    static_cast<int>(std::lrintf(destination.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
  [[maybe_unused]] const int destinationCellX =
    static_cast<int>(std::lrintf(destination.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
  const VAxes3 orientationAxes(unit->GetTransform().orient_);

  float deltaX = destination.x - point.mPosition.x;
  float deltaZ = destination.z - point.mPosition.z;
  const float distance = std::sqrt((deltaZ * deltaZ) + (deltaX * deltaX));
  STIMap* const map = unit->SimulationRef->mMapData;
  if (distance < 0.001f) {
    return;
  }
  moho::math::Vector3f toDestination = DirectionOfDelta(deltaX, deltaZ, distance);
  moho::math::Vector3f oldVelocity = unit->GetVelocity();
  float alignment = (toDestination.z * forward.z) + (toDestination.y * forward.y) + (toDestination.x * forward.x);
  const float currentSpeed =
    std::sqrt(((oldVelocity.x * oldVelocity.x) + (oldVelocity.z * oldVelocity.z)) + (oldVelocity.y * oldVelocity.y));
  float speedRatio = (currentSpeed * 10.0f) / physics.MaxSpeed;
  const bool turnRadiusDominant = physics.TurnRadius > physics.TurnRate;

  EPathPointState state = PPS_7;
  if (!allowContinuation) {
    const EPathPointState continuedState = mContinuation.mState;
    point.mPosition = mContinuation.mOldPosition;
    forward = mContinuation.mOldDirection;
    oldVelocity = mContinuation.mOldVelocity;
    if (continuedState != PPS_0) {
      state = continuedState;
    }
  } else if (physics.MaxSpeedReverse > 0.0f && physics.RotateOnSpot == 0u) {
    const moho::math::Vector3f velocity = unit->GetVelocity();
    const bool movingBackward =
      (((velocity.z * forward.z) + (velocity.y * forward.y)) + (velocity.x * forward.x)) < 0.0f;
    if (alignment < 0.0f && (speedRatio < 0.5f || turnRadiusDominant)) {
      state = (speedRatio > kStoppedSpeedRatio && !movingBackward) ? PPS_4 : PPS_5;
    } else if (movingBackward) {
      state = (alignment >= 0.0f) ? PPS_6 : PPS_5;
    }
  }

  if (state == PPS_5) {
    if (physics.BackUpDistance > distance && alignment < -0.5f) {
      doBackup = true;
    }
  } else if (state == PPS_8) {
    mNodeCount = static_cast<std::uint32_t>(nodes.size());
    return;
  }

  for (;;) {
    mContinuation.mOldDirection = forward;
    mContinuation.mOldPosition = point.mPosition;
    mContinuation.mOldVelocity = oldVelocity;
    mContinuation.mState = PPS_0;

    float speedScale = 1.0f;
    if (physics.LayerChangeOffsetHeight < -0.5f && physics.MotionType == RULEUMT_AmphibiousFloating) {
      const float depthLimit = physics.LayerChangeOffsetHeight * 3.0f;
      const float elevation = map->mHeightField->GetElevation(point.mPosition.x, point.mPosition.z);
      // Added in our engine implementation (water bodies): the level at the point. Without
      // bodies, the map's level even when its water is off.
      const float depth = elevation -
        (map->HasWaterBodies() ? map->GetWaterElevationAt(point.mPosition.x, point.mPosition.z)
                               : map->GetWaterElevation());
      if (depth > depthLimit && depth < 0.0f) {
        const float depthFraction = depth / depthLimit;
        speedScale = 0.5f;
        if (depthFraction > 0.5f) {
          speedScale = depthFraction;
        }
      }
    }

    SteeringParams params(unit, point.mPosition, destination, forward, speedScale * topSpeed, false);

    // Steering works in the (x, -z) plane.
    const float velocityX = oldVelocity.x;
    const float velocityZ = platform::Minus(oldVelocity.z);
    float speedPerTick = std::sqrt((velocityZ * velocityZ) + (velocityX * velocityX));
    float turnLimit = speedPerTick / params.mInvTurnRadius;
    if (params.mTurnRate > turnLimit) {
      turnLimit = params.mTurnRate;
    }
    if (mPathType == PT_2) {
      params.mMaxAcceleration = params.mMaxAcceleration * 2.0f;
      params.mMaxBrake = params.mMaxBrake * 2.0f;
      turnLimit = turnLimit * 2.0f;
    }

    // Swapping them turned every large course change into a near-instant snap:
    // outside the limit it rotated the destination delta by one tick's worth,
    // landing almost on the goal heading, and inside the limit it returned the
    // current heading unchanged, so small corrections never happened at all.
    moho::math::Vector2f heading{};
    if (doBackup) {
      moho::math::Vector2f reversed{};
      (void)RotateDirectionTowardTargetLimited(
        &reversed,
        turnLimit,
        platform::Minus(params.mForwardXZ.x),
        platform::Minus(params.mForwardXZ.y),
        params.mDeltaX,
        params.mDeltaZ
      );
      heading.x = platform::Minus(reversed.x);
      heading.y = platform::Minus(reversed.y);
    } else {
      (void)RotateDirectionTowardTargetLimited(
        &heading, turnLimit, params.mForwardXZ.x, params.mForwardXZ.y, params.mDeltaX, params.mDeltaZ
      );
    }
    forward = moho::math::Vector3f{heading.x, 0.0f, platform::Minus(heading.y)};

    moho::math::Vector2f driveHeading = heading;
    if (state == PPS_5 || state == PPS_6 || state == PPS_2) {
      driveHeading.x = platform::Minus(heading.x);
      driveHeading.y = platform::Minus(heading.y);
    }
    const float driveHeadingLenSq = (driveHeading.x * driveHeading.x) + (driveHeading.y * driveHeading.y);

    moho::math::Vector2f alongHeading{};
    if (driveHeadingLenSq > 0.0f) {
      const float projection = ((driveHeading.y * velocityZ) + (driveHeading.x * velocityX)) / driveHeadingLenSq;
      alongHeading.x = projection * driveHeading.x;
      alongHeading.y = driveHeading.y * projection;
    }
    float sideX = velocityX - alongHeading.x;
    float sideZ = velocityZ - alongHeading.y;
    const float sideLenSq = (sideX * sideX) + (sideZ * sideZ);
    if (sideLenSq > (params.mMaxSteer * params.mMaxSteer)) {
      ScalePlanarToLength(sideX, sideZ, sideLenSq, params.mMaxSteer);
    }
    float driveX = velocityX - sideX;
    float driveZ = velocityZ - sideZ;

    float wantSpeed = 0.0f;
    float speedCap = 0.0f;
    bool coasting = state == PPS_1 || state == PPS_3 || state == PPS_4 || state == PPS_6;
    if (!coasting) {
      float cap = ComputeSteeringSpeedCapFromParams(&params, speedRatio);
      if (state == PPS_5 || state == PPS_2) {
        if (cap > params.mMaxReverseSpeed) {
          cap = params.mMaxReverseSpeed;
        }
      } else if (cap > params.mMaxSpeed) {
        cap = params.mMaxSpeed;
      }
      speedCap = cap;
      wantSpeed = cap;
      if (mPathType == PT_0) {
        float stoppingSpeed = params.mDistance;
        if (params.mMaxBrake < params.mDistance) {
          stoppingSpeed = static_cast<float>(std::sqrt(
            static_cast<double>((params.mDistance * params.mMaxBrake) + (params.mDistance * params.mMaxBrake))
          ));
        }
        if (stoppingSpeed <= speedCap) {
          speedCap = stoppingSpeed;
          wantSpeed = stoppingSpeed;
        }
      }
      if (turnRadiusDominant) {
        float facing = doBackup ? platform::Minus(alignment) : alignment;
        if (facing < -0.5f) {
          facing = -0.5f;
        }
        speedCap = ((facing + 1.0f) * 0.5f) * speedCap;
        wantSpeed = speedCap;
      }
      coasting = speedCap < 0.001f;
    }
    if (coasting) {
      float blendX = driveHeading.x;
      float blendZ = driveHeading.y;
      if (driveHeadingLenSq != 0.0f) {
        // `sqrtf(|drive|^2) / fsqrt(|heading|^2)` and both heading products
        // stay on the x87 stack (the sqrtf result is a normal float, so passing
        // it through float is exact).
        const float driveLen = std::sqrt((driveX * driveX) + (driveZ * driveZ));
        ScalePlanarToLength(blendX, blendZ, driveHeadingLenSq, driveLen);
      }
      driveX = (blendX * kHeadingBlendNew) + (driveX * kHeadingBlendOld);
      speedCap = wantSpeed;
      driveZ = (blendZ * kHeadingBlendNew) + (driveZ * kHeadingBlendOld);
    }

    float accelX = (driveHeading.x * speedCap) - driveX;
    float accelZ = (driveHeading.y * speedCap) - driveZ;
    const float accelLimit =
      (((accelX * driveX) + (accelZ * driveZ)) <= 0.0f) ? params.mMaxBrake : params.mMaxAcceleration;
    const float accelLenSq = (accelX * accelX) + (accelZ * accelZ);
    if (accelLenSq > (accelLimit * accelLimit)) {
      ScalePlanarToLength(accelX, accelZ, accelLenSq, accelLimit);
    }
    float moveX = accelX + driveX;
    float moveZ = accelZ + driveZ;
    const float moveCap =
      (state == PPS_5 || state == PPS_6 || state == PPS_2) ? params.mMaxReverseSpeed : params.mMaxSpeed;
    const float moveLenSq = (moveX * moveX) + (moveZ * moveZ);
    if (moveLenSq > (moveCap * moveCap)) {
      ScalePlanarToLength(moveX, moveZ, moveLenSq, moveCap);
    }

    point.mPosition.x = moveX + point.mPosition.x;
    point.mPosition.z = platform::Minus(moveZ) + point.mPosition.z;
    point.mDirection = forward;
    moho::math::Vector3f moveVec{moveX, 0.0f, platform::Minus(moveZ)};
    oldVelocity = moveVec;
    speedPerTick = std::sqrt((moveX * moveX) + (moveVec.z * moveVec.z));
    speedRatio = speedPerTick / params.mMaxSpeed;

    if (std::isnan(point.mPosition.x) || std::isnan(point.mPosition.y) || std::isnan(point.mPosition.z)) {
      scfa::Logf("unit = %s\n", unit->GetBlueprint()->mBlueprintId.c_str());
      const moho::math::Vector3f unitPosition = unit->GetPosition();
      scfa::Logf("curPos = %f, %f, %f\n", unitPosition.x, unitPosition.y, unitPosition.z);
      scfa::Logf("oldVel = %f, %f\n", velocityX, velocityZ);
      scfa::Logf("v = %f, %f\n", moveX, moveZ);
      scfa::Logf("moveVec = %f, %f, %f\n", moveX, 0.0f, moveVec.z);
      const moho::math::Vector3f& prevVel = mContinuation.mOldVelocity;
      scfa::Logf(
        "prevSpeed = %f\n", std::sqrt(((prevVel.x * prevVel.x) + (prevVel.y * prevVel.y)) + (prevVel.z * prevVel.z))
      );
      scfa::Logf("curSpeed = %f\n", speedPerTick);
      scfa::Logf("wantSpeed = %f\n", wantSpeed);
      scfa::Logf("newforward = %f, %f, %f\n", driveHeading.x, driveHeading.y, forward.z);
      scfa::Logf(
        "prevPos = %f, %f, %f\n",
        mContinuation.mOldPosition.x,
        mContinuation.mOldPosition.y,
        mContinuation.mOldPosition.z
      );
      scfa::Logf("acc = %f, %f\n", accelX, accelZ);
    }

    const ERuleBPUnitMovementType motionType = physics.MotionType;
    if (motionType == RULEUMT_Water || motionType == RULEUMT_AmphibiousFloating || motionType == RULEUMT_Hover) {
      const float elevation = map->mHeightField->GetElevation(point.mPosition.x, point.mPosition.z);
      float surface = elevation;
      const float waterElevation =
        map->GetWaterElevationAt(point.mPosition.x, point.mPosition.z); // Added in our engine implementation
      if (waterElevation > elevation) {
        surface = waterElevation;
      }
      point.mPosition.y = surface;
    } else {
      point.mPosition.y = map->mHeightField->GetElevation(point.mPosition.x, point.mPosition.z);
    }
    nodes.push_back(point);

    deltaX = destination.x - point.mPosition.x;
    deltaZ = destination.z - point.mPosition.z;
    const float remaining = std::sqrt((deltaZ * deltaZ) + (deltaX * deltaX));
    if (static_cast<int>(nodes.size()) >= nodeLimit || remaining < 0.001f) {
      mContinuation.mState = state;
      state = PPS_8;
    }
    toDestination = DirectionOfDelta(deltaX, deltaZ, remaining);
    alignment = ((forward.z * toDestination.z) + (toDestination.x * forward.x)) + (toDestination.y * 0.0f);
    if (unit->IsAtPosition(destination)) {
      state = PPS_8;
    }

    bool finished = false;
    switch (state) {
    case PPS_3:
      finished = speedRatio <= kStoppedSpeedRatio;
      break;
    case PPS_4:
      if (speedRatio > kStoppedSpeedRatio) {
        break;
      }
      state = (physics.MaxSpeedReverse <= 0.0f || physics.RotateOnSpot != 0u) ? PPS_7 : PPS_5;
      break;
    case PPS_5: {
      const float brakingDistance = BrakingDistanceFor(physics, speedPerTick);
      (void)VecSetLength(&moveVec, LargerBlueprintExtent(*unit) + brakingDistance);
      const moho::math::Vector3f probe{
        moveVec.x + point.mPosition.x, moveVec.y + point.mPosition.y, moveVec.z + point.mPosition.z
      };
      if (UnitWontFitAt(probe, unit)) {
        state = PPS_6;
        break;
      }
      const bool keepReversing = doBackup ? (brakingDistance <= remaining) : (alignment <= kReverseAlignedCos);
      if (!keepReversing) {
        state = PPS_6;
      }
      break;
    }
    case PPS_6:
      if (speedRatio > kStoppedSpeedRatio) {
        break;
      }
      if (doBackup) {
        finished = true;
        break;
      }
      state = PPS_7;
      break;
    case PPS_7: {
      const float brakingDistance = BrakingDistanceFor(physics, speedPerTick);
      if (mPathType == PT_0 && brakingDistance > remaining) {
        state = PPS_3;
      }
      if (alignment >= kForwardAlignedCos) {
        break;
      }
      (void)VecSetLength(&moveVec, LargerBlueprintExtent(*unit) + brakingDistance);
      const moho::math::Vector3f probe{
        moveVec.x + point.mPosition.x, moveVec.y + point.mPosition.y, moveVec.z + point.mPosition.z
      };
      if (UnitWontFitAt(probe, unit)) {
        state = PPS_4;
      } else if (turnRadiusDominant && UnitIsBlockedAt(probe, unit, 2)) {
        state = PPS_4;
      }
      break;
    }
    default:
      finished = state == PPS_8;
      break;
    }
    if (finished) {
      break;
    }
  }

  mNodeCount = static_cast<std::uint32_t>(nodes.size());
}

void CAiPathSpline::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const pathNodeVectorType = ResolveFastVectorCPathPointType();
  archive->Read(pathNodeVectorType, this, ownerRef);

  // `nodes` is this class's first member, which is why `this` goes straight to
  // the fastvector<CPathPoint> reflection type.
  const std::size_t nodeCount = nodes.size();
  scfa::RType* const nodeType = scfa::RTypeOf<moho::CPathPoint>();
  for (std::size_t i = 0; i < nodeCount; ++i) {
    scfa::RRef nodeRef{};
    nodeRef.mObj = &nodes[i];
    nodeRef.mType = nodeType;
    archive->TrackPointer(nodeRef);
  }

  archive->ReadUInt(&mCurrentNodeIndex);
  archive->ReadUInt(&mNodeCount);
  mNodeCount = std::min(mNodeCount, static_cast<std::uint32_t>(nodeCount)); // TryGetNode checks against it alone

  scfa::RType* const pathTypeType = scfa::RTypeOf<moho::EPathType>();
  archive->Read(pathTypeType, &mPathType, ownerRef);

  scfa::RType* const continuationType = ResolvePathSplineContinuationType();
  archive->Read(continuationType, &mContinuation, ownerRef);
}

void CAiPathSpline::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  scfa::RType* const pathNodeVectorType = ResolveFastVectorCPathPointType();
  archive->Write(pathNodeVectorType, this, ownerRef);

  const std::size_t nodeCount = nodes.size();
  scfa::RType* const nodeType = scfa::RTypeOf<moho::CPathPoint>();
  for (std::size_t i = 0; i < nodeCount; ++i) {
    scfa::RRef nodeRef{};
    nodeRef.mObj = const_cast<CPathPoint*>(&nodes[i]);
    nodeRef.mType = nodeType;
    archive->PreCreatedPtr(nodeRef);
  }

  archive->WriteUInt(mCurrentNodeIndex);
  archive->WriteUInt(mNodeCount);

  scfa::RType* const pathTypeType = scfa::RTypeOf<moho::EPathType>();
  archive->Write(pathTypeType, &mPathType, ownerRef);

  scfa::RType* const continuationType = ResolvePathSplineContinuationType();
  archive->Write(continuationType, &mContinuation, ownerRef);
}

SCollisionInfoTypeInfo::SCollisionInfoTypeInfo()
{
  scfa::PreRegisterRType(typeid(SCollisionInfo), this);
}

/**
 * Frees the `RType` base's two `fa::vector<RField>` storage lanes (`bases_` and `fields_`), and conditionally deletes
 * `this`.
 */
SCollisionInfoTypeInfo::~SCollisionInfoTypeInfo() = default;

const char* SCollisionInfoTypeInfo::GetName() const
{
  return "SCollisionInfo";
}

void SCollisionInfoTypeInfo::Init()
{
  size_ = sizeof(SCollisionInfo);
  scfa::RType::Init();
  Finish();
}

ECollisionTypeTypeInfo::ECollisionTypeTypeInfo()
{
  scfa::PreRegisterRType(typeid(ECollisionType), this);
}

ECollisionTypeTypeInfo::~ECollisionTypeTypeInfo() = default;

const char* ECollisionTypeTypeInfo::GetName() const
{
  return "ECollisionType";
}

void ECollisionTypeTypeInfo::Init()
{
  size_ = sizeof(ECollisionType);
  scfa::RType::Init();
  Finish();
}

CPathPointTypeInfo::~CPathPointTypeInfo() = default;

const char* CPathPointTypeInfo::GetName() const
{
  return "CPathPoint";
}

void CPathPointTypeInfo::Init()
{
  size_ = sizeof(CPathPoint);
  scfa::RType::Init();
  Finish();
}

EPathPointStateTypeInfo::~EPathPointStateTypeInfo() = default;

const char* EPathPointStateTypeInfo::GetName() const
{
  return "EPathPointState";
}

void EPathPointStateTypeInfo::Init()
{
  size_ = sizeof(EPathPointState);
  scfa::RType::Init();
  Finish();
}

/**
 * Builds the reflected `fastvector<CPathPoint>` type name once from the
 * resolved `CPathPoint` element RTTI lane and returns it.
 */
const char* FastVectorCPathPointTypeInfo::GetName() const
{
  static const fa::string sName = scfa::STR_Printf("fastvector<%s>", scfa::RTypeOf<moho::CPathPoint>()->GetName());
  return sName.c_str();
}

/**
 * Formats vector lexical text and appends the runtime path-point count.
 */
fa::string FastVectorCPathPointTypeInfo::GetLexical(
  const scfa::RRef& ref
) const
{
  const fa::string base = scfa::RType::GetLexical(ref);
  return scfa::STR_Printf("%s, size=%d", base.c_str(), static_cast<int>(GetCount(ref.mObj)));
}

const scfa::RIndexed* FastVectorCPathPointTypeInfo::IsIndexed() const
{
  return this;
}

/**
 * Records the element byte-size (16 = `sizeof(scfa::fastvector< moho::CPathPoint>)`), version 1.
 */
void FastVectorCPathPointTypeInfo::Init()
{
  size_ = sizeof(scfa::core::FastVectorInline<moho::CPathPoint>);
  version_ = 1;
  serLoadFunc_ = &LoadFastVectorCPathPoint;
  serSaveFunc_ = &SaveFastVectorCPathPoint;
}

scfa::RRef FastVectorCPathPointTypeInfo::SubscriptIndex(
  void* obj,
  const int ind
) const
{
  scfa::RRef out{};
  out.mType = scfa::RTypeOf<moho::CPathPoint>();
  out.mObj = nullptr;
  if (!obj || ind < 0) {
    return out;
  }

  auto& vec = *static_cast<scfa::core::FastVectorInline<CPathPoint>*>(obj);
  if (vec.Data() == nullptr || static_cast<std::size_t>(ind) >= GetCount(obj)) {
    return out;
  }

  out.mObj = &vec[static_cast<std::size_t>(ind)];
  return out;
}

size_t FastVectorCPathPointTypeInfo::GetCount(
  void* obj
) const
{
  if (!obj) {
    return 0u;
  }

  return static_cast<const scfa::fastvector<CPathPoint>*>(obj)->size();
}

/**
 * Resizes one reflected `fastvector<CPathPoint>` lane and fills new slots
 * with zero vectors plus `PPS_7` state.
 */
void FastVectorCPathPointTypeInfo::SetCount(
  void* obj,
  const int count
) const
{
  if (!obj || count < 0) {
    return;
  }

  auto& vec = *static_cast<scfa::core::FastVectorInline<CPathPoint>*>(obj);
  CPathPoint fill{};
  fill.mPosition = moho::math::Vector3f{};
  fill.mDirection = moho::math::Vector3f{};
  fill.mState = PPS_7;
  vec.resize(static_cast<std::size_t>(count), fill);
}

/**
 * Loads path-point position/direction vectors and state enum lanes from a
 * read archive payload.
 */
void CPathPoint::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (archive == nullptr) {
    return;
  }

  scfa::RRef positionOwner{};
  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  SCFA_ASSERT(vectorType != nullptr);
  if (vectorType == nullptr) {
    return;
  }
  archive->Read(vectorType, &mPosition, positionOwner);

  scfa::RRef directionOwner{};
  archive->Read(vectorType, &mDirection, directionOwner);

  scfa::RRef stateOwner{};
  scfa::RType* const stateType = scfa::RTypeOf<moho::EPathPointState>();
  SCFA_ASSERT(stateType != nullptr);
  if (stateType == nullptr) {
    return;
  }
  archive->Read(stateType, &mState, stateOwner);
}

/**
 * Writes `CPathPoint` position/direction vectors and path-state enum lanes
 * into archive storage using reflected runtime types.
 */
void CPathPoint::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (archive == nullptr) {
    return;
  }

  scfa::RRef positionOwner{};
  scfa::RRef directionOwner{};
  scfa::RRef stateOwner{};

  scfa::RType* const vectorType = scfa::RTypeOf<moho::math::Vector3<float>>();
  SCFA_ASSERT(vectorType != nullptr);
  archive->Write(vectorType, &mPosition, positionOwner);
  archive->Write(vectorType, &mDirection, directionOwner);

  scfa::RType* const stateType = scfa::RTypeOf<moho::EPathPointState>();
  SCFA_ASSERT(stateType != nullptr);
  archive->Write(stateType, &mState, stateOwner);
}

void moho::register_SCollisionInfoTypeInfo()
{
  (void)AcquireSCollisionInfoTypeInfo();
}

void moho::register_ECollisionTypeTypeInfo()
{
  (void)AcquireECollisionTypeTypeInfo();
}

/**
 * Constructs/preregisters `EPathPointState` type info.
 */
void moho::register_EPathPointStateTypeInfo()
{
  (void)construct_EPathPointStateTypeInfo();
}

/**
 * Constructs/preregisters `CPathPoint` type info.
 */
void moho::register_CPathPointTypeInfo()
{
  (void)construct_CPathPointTypeInfo();
}

/**
 * Constructs/preregisters startup RTTI metadata for `scfa::fastvector<CPathPoint>`.
 */
void moho::register_FastVectorCPathPointType()
{
  (void)preregister_FastVectorCPathPointType();
}

namespace
{
  /**
   * `ECollisionTypePrimitiveSerializer`, `SCollisionInfoSerializer`,
   * `EPathPointStatePrimitiveSerializer`, and `CPathPointSerializer` are now
   * genuine namespace-scope globals (declared above), so their constructors
   * already run unconditionally at static-init time; this bootstrap no
   * longer needs to force them.
   */
  struct CPathPointReflectionBootstrap
  {
    CPathPointReflectionBootstrap()
    {
      moho::register_SCollisionInfoTypeInfo();
      moho::register_ECollisionTypeTypeInfo();
      moho::register_FastVectorCPathPointType();
      moho::register_EPathPointStateTypeInfo();
      moho::register_CPathPointTypeInfo();
    }
  };

  [[maybe_unused]] CPathPointReflectionBootstrap gCPathPointReflectionBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SCollisionInfoTypeInfo_9ee641,
  moho::register_SCollisionInfoTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_ECollisionTypeTypeInfo_9ee641,
  moho::register_ECollisionTypeTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_EPathPointStateTypeInfo_9ee641,
  moho::register_EPathPointStateTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_CPathPointTypeInfo_9ee641,
  moho::register_CPathPointTypeInfo
)

SCFA_PREREGISTER_INIT(
  register_FastVectorCPathPointType_9ee641,
  moho::register_FastVectorCPathPointType
)

SCFA_PREREGISTER_INIT(
  preregister_FastVectorCPathPointType_9ee641,
  preregister_FastVectorCPathPointType
)
SCFA_PREREGISTER_INIT(
  construct_EPathPointStateTypeInfo_9ee641,
  construct_EPathPointStateTypeInfo
)
SCFA_PREREGISTER_INIT(
  construct_CPathPointTypeInfo_9ee641,
  construct_CPathPointTypeInfo
)

namespace moho
{
  struct CAiPathSplineSerializer : scfa::SerSaveLoadHelper<CAiPathSpline>
  {};
} // namespace moho

namespace
{
  moho::CAiPathSplineSerializer gCAiPathSplineSerializer;
} // namespace

namespace moho
{
  struct SCollisionInfoSerializer : scfa::SerSaveLoadHelper<SCollisionInfo>
  {};
} // namespace moho

namespace
{
  moho::SCollisionInfoSerializer gSCollisionInfoSerializer;
} // namespace

namespace moho
{
  struct SContinueInfoSerializer : scfa::SerSaveLoadHelper<SContinueInfo>
  {};
} // namespace moho

namespace
{
  moho::SContinueInfoSerializer gSContinueInfoSerializer;
} // namespace
