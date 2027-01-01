// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/math/Vector2f.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Unit;
  class VTransform;
  struct RUnitBlueprintPhysics;

  /**
   * Collision reaction category stored in steering collision state.
   */
  enum ECollisionType : std::int32_t
  {
    COLLISIONTYPE_None = 0,
    COLLISIONTYPE_1 = 1,
    COLLISIONTYPE_2 = 2,
    COLLISIONTYPE_3 = 3,
    COLLISIONTYPE_4 = 4,
    COLLISIONTYPE_5 = 5,
  };

  /**
   * Path spline generation mode.
   */
  enum EPathType : std::int32_t
  {
    PT_0 = 0,
    PT_1 = 1,
    PT_2 = 2,
    PT_3 = 3,
    PT_4 = 4,
  };

  using EPathSplineType = EPathType;

  /**
   * Path point steering-state tag used by spline generation/update logic.
   */
  enum EPathPointState : std::int32_t
  {
    PPS_0 = 0,
    PPS_1 = 1,
    PPS_2 = 2,
    PPS_3 = 3,
    PPS_4 = 4,
    PPS_5 = 5,
    PPS_6 = 6,
    PPS_7 = 7,
    PPS_8 = 8,
  };

  struct CPathPoint
  {
    static scfa::RType* sType;

    /**
     * Loads path-point position/direction vectors and state enum lanes from a
     * read archive payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves path-point position/direction vectors and state enum lanes into
     * a write archive payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    moho::math::Vector3f mPosition;
    moho::math::Vector3f mDirection;
    EPathPointState mState;
  };

  struct SteeringParams
  {
    /**
     * Builds steering scalar/vector lanes from unit physics + attributes and a
     * source/destination/forward snapshot.
     */
    SteeringParams(
      Unit* unit,
      const moho::math::Vector3f& sourcePosition,
      const moho::math::Vector3f& destinationPosition,
      const moho::math::Vector3f& forwardVector,
      float speedLimit,
      bool skipDynamicLimits
    ) noexcept;

    /**
     * Added in our engine implementation (sim_UnitTicksAhead): the directions, the distance and the turn rates only.
     */
    SteeringParams(
      const RUnitBlueprintPhysics& physics,
      float turnMult,
      const moho::math::Vector3f& sourcePosition,
      const moho::math::Vector3f& destinationPosition,
      const moho::math::Vector3f& forwardVector
    ) noexcept;

    float mMaxSpeed;
    float mMaxReverseSpeed;
    float mMaxAcceleration;
    float mMaxBrake;
    float mMaxSteer;
    float mInvTurnRadius;
    float mTurnRate;
    float mTurnFacingRate;
    float mDeltaX;
    float mDeltaZ;
    moho::math::Vector2f mForwardXZ;
    float mDistance;
    float mDistanceSq;
    std::uint8_t mRotateOnSpot;
    float mRotateOnSpotThreshold;
  };

  /**
   * Builds one temporary `SteeringParams` snapshot from a transform origin,
   * destination vector, and transform-derived XZ forward lane.
   */
  [[nodiscard]]
  SteeringParams BuildSteeringParamsFromTransform(
    Unit* unit,
    const VTransform& transform,
    const moho::math::Vector3f& destination
  ) noexcept;

  /**
   * Added in our engine implementation (sim_UnitTicksAhead): the same from values, for a ground unit's step.
   */
  [[nodiscard]]
  SteeringParams BuildSteeringParamsFromTransform(
    const RUnitBlueprintPhysics& physics,
    float turnMult,
    const VTransform& transform,
    const moho::math::Vector3f& destination
  ) noexcept;

  /**
   * Rotates one XZ direction toward a target direction by at most the supplied
   * max turn angle, preserving source length semantics.
   */
  moho::math::Vector2f* RotateDirectionTowardTargetLimited(
    moho::math::Vector2f* outDirection,
    float maxTurnRadians,
    float sourceX,
    float sourceZ,
    float targetX,
    float targetZ
  ) noexcept;

  /**
   * Converts one XZ direction lane into a yaw-only quaternion orientation.
   */
  moho::math::Quaternionf* BuildHeadingQuaternionFromDirection2D(
    const moho::math::Vector2f* direction,
    moho::math::Quaternionf* outOrientation
  ) noexcept;

  struct SCollisionInfo
  {
    /**
     * The unit on collision course. It was an `SCollisionLink` look-alike read
     * through a `WeakPtr<IUnit>` cast.
     */
    WeakPtr<Unit> mUnit;
    moho::math::Vector3f mPos;
    ECollisionType mCollisionType;
    std::int32_t mTickGate; // used as sim-tick gate when mCollisionType == COLLISIONTYPE_1

    /**
     * Loads weak-unit link, collision position/type, and tick-gate state.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves weak-unit link, collision position/type, and tick-gate state.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  /**
   * Clears collision link/position/state values for steering collision info.
   */
  void ResetCollisionInfo(SCollisionInfo& info);

  /**
   * Continuation state for subsequent spline regeneration.
   */
  struct SContinueInfo
  {
    static scfa::RType* sType;

    moho::math::Vector3f mOldPosition;
    moho::math::Vector3f mOldDirection;
    moho::math::Vector3f mOldVelocity;
    EPathPointState mState;

    /**
     * Loads continuation vectors/state from archive lanes.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves continuation vectors/state into archive lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  using SPathSplineContinuationInfo = SContinueInfo;

  class CAiPathSpline
  {
  public:
    CAiPathSpline();

    ~CAiPathSpline();

    /**
     * Rebuilds/extends local steering path nodes from the current unit state.
     */
    int Update(Unit* unit, int updateMode);

    /**
     * Generates a path spline toward a target destination vector.
     */
    void Generate(Unit* unit, const moho::math::Vector3f& destination, int pathType, bool allowContinuation);

    /**
     * Loads path-spline node/state payload, tracks prebuilt node pointers, and
     * restores continuation lanes from archive data.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves path-spline node/state payload and pre-created node pointers into
     * the write archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Releases heap-backed node storage and restores inline buffer ownership.
     */
    void ResetNodesToInline();

    /**
     * Returns node pointer for an index if it is within `mNodeCount`; otherwise null.
     */
    [[nodiscard]]
    CPathPoint* TryGetNode(std::uint32_t index);

    [[nodiscard]]
    const CPathPoint* TryGetNode(std::uint32_t index) const;

  public:
    static scfa::RType* sType;

    scfa::core::FastVectorN<CPathPoint, 20> nodes;
    std::uint32_t mCurrentNodeIndex;
    std::uint32_t mNodeCount;
    EPathType mPathType;
    SContinueInfo mContinuation;
    std::uint32_t mTailWord; // semantic unresolved
  };

  class SCollisionInfoTypeInfo : public scfa::RType
  {
  public:
    /**
     * Preregisters `SCollisionInfo` RTTI so lookup resolves to this type helper.
     */
    SCollisionInfoTypeInfo();

    ~SCollisionInfoTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  class ECollisionTypeTypeInfo final : public scfa::REnumType
  {
  public:
    /**
     * Preregisters `ECollisionType` RTTI so lookup resolves to this enum helper.
     */
    ECollisionTypeTypeInfo();

    ~ECollisionTypeTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  class CPathPointTypeInfo : public scfa::RType
  {
  public:
    ~CPathPointTypeInfo() override;
    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Owns the reflected enum descriptor for `EPathPointState`.
   */
  class EPathPointStateTypeInfo final : public scfa::REnumType
  {
  public:
    ~EPathPointStateTypeInfo() override;
    [[nodiscard]] const char* GetName() const override;
    void Init() override;
  };

  struct CPathPointSerializer : scfa::SerSaveLoadHelper<CPathPoint>
  {};

  /**
   * Constructs and preregisters `EPathPointState` type-info.
   */
  void register_EPathPointStateTypeInfo();

  /**
   * Constructs/preregisters `SCollisionInfo` type-info.
   */
  void register_SCollisionInfoTypeInfo();

  /**
   * Constructs/preregisters `ECollisionType` enum type-info.
   */
  void register_ECollisionTypeTypeInfo();

  /**
   * Constructs and preregisters `CPathPoint` type-info.
   */
  void register_CPathPointTypeInfo();

  /**
   * Constructs/preregisters startup RTTI metadata for
   * `scfa::fastvector<CPathPoint>`.
   */
  void register_FastVectorCPathPointType();
} // namespace moho
