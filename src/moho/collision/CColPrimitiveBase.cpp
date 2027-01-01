// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/math/AxisAlignedBounds.h"
#include "moho/collision/CColPrimitiveBase.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "scfa/core/utils/Global.h"
#include "legacy/math/X87Math.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/render/camera/VTransform.h"
#include "moho/math/GeomQueries.h"
#include "moho/math/Segment3.h"
#include "platform/NanSign.h"

namespace
{
  constexpr float kAxisLengthSqEpsilon = 1.0e-6f;
  constexpr float kSupportSelectionEpsilon = 1.0e-3f;

  [[nodiscard]] moho::math::Vector3f BuildBoxCenter(
    const moho::math::Box3f& box
  ) noexcept
  {
    return {box.Center[0], box.Center[1], box.Center[2]};
  }

  [[nodiscard]] moho::math::Vector3f BoxAxis(
    const moho::math::Box3f& box,
    const int axisIndex
  ) noexcept
  {
    return {box.Axis[axisIndex][0], box.Axis[axisIndex][1], box.Axis[axisIndex][2]};
  }

  /**
   * The axes projected at once, and what a comparison of their projections gives.
   */
  using fa::AxisLanes;
  constexpr int kAxesAtOnce = static_cast<int>(sizeof(AxisLanes) / sizeof(float));

  /**
   * One component of the next kAxesAtOnce axes. A template, so that only the width in use is compiled.
   */
  template <class Lanes>
  [[nodiscard]] Lanes GatherLanes(
    const moho::math::Vector3f* const axes,
    float moho::math::Vector3f::* const component
  ) noexcept
  {
    if constexpr (sizeof(Lanes) == sizeof(float)) {
      return axes[0].*component;
    } else {
      return {axes[0].*component, axes[1].*component, axes[2].*component, axes[3].*component};
    }
  }

  [[nodiscard]] bool AnyLane(
    const auto separated
  ) noexcept
  {
    if constexpr (kAxesAtOnce == 1) {
      return separated;
    } else {
      return __builtin_reduce_or(separated) != 0;
    }
  }

  /**
   * Projects both boxes onto the next kAxesAtOnce axes and stores how far their intervals overlap on each. False when
   * one of the axes separates the boxes. Which one doesn't matter, so the axes after it may be projected as well.
   */
  [[nodiscard]] bool OverlapOnAxes(
    const moho::math::Box3f& lhs,
    const moho::math::Box3f& rhs,
    const moho::math::Vector3f* const axes,
    float* const overlaps
  ) noexcept
  {
    const AxisLanes x = GatherLanes<AxisLanes>(axes, &moho::math::Vector3f::x);
    const AxisLanes y = GatherLanes<AxisLanes>(axes, &moho::math::Vector3f::y);
    const AxisLanes z = GatherLanes<AxisLanes>(axes, &moho::math::Vector3f::z);

    // The centres' projections are SSE, (y, z) then x. A radius is one x87 chain
    // stored once: the axes include near-degenerate cross products (two boxes a
    // fraction of a degree apart) whose own products are float denormals.
    const AxisLanes lhsCenter = (y * lhs.Center.y + z * lhs.Center.z) + x * lhs.Center.x;
    const AxisLanes rhsCenter = (y * rhs.Center.y + z * rhs.Center.z) + x * rhs.Center.x;
    const AxisLanes lhsRadius = fa::BoxRadiiOnAxesX87(&lhs.Center.x, x, y, z);
    const AxisLanes rhsRadius = fa::BoxRadiiOnAxesX87(&rhs.Center.x, x, y, z);
    const AxisLanes lhsMin = lhsCenter - lhsRadius;
    const AxisLanes lhsMax = lhsCenter + lhsRadius;
    const AxisLanes rhsMin = rhsCenter - rhsRadius;
    const AxisLanes rhsMax = rhsCenter + rhsRadius;
    if (AnyLane((lhsMin > rhsMax) | (rhsMin > lhsMax))) {
      return false;
    }
    // `comiss` selects, not fmin/fmax - an unordered compare keeps the rhs
    // bound (fmin/fmax would drop a NaN one), and equal bounds give the rhs
    // one (+0 against -0).
    const AxisLanes overlapMax = rhsMax > lhsMax ? lhsMax : rhsMax;
    const AxisLanes overlapMin = lhsMin > rhsMin ? lhsMin : rhsMin;
    const AxisLanes overlap = overlapMax - overlapMin;
    std::memcpy(overlaps, &overlap, sizeof(overlap));
    return true;
  }

  /**
   * Returns the corner of the box lying furthest against `direction`. Starts at the centre and steps one extent along
   * each axis, subtracting where the axis projects positively and adding where it projects negatively.
   */
  [[nodiscard]] moho::math::Vector3f ComputeSupportPointAgainstDirection(
    const moho::math::Box3f& box,
    const moho::math::Vector3f& direction
  ) noexcept
  {
    moho::math::Vector3f support = BuildBoxCenter(box);
    for (int axisIndex = 0; axisIndex < 3; ++axisIndex) {
      const moho::math::Vector3f axis = BoxAxis(box, axisIndex);
      const float projection = (axis.y * direction.y + axis.z * direction.z) + axis.x * direction.x;
      const float extent = box.Extent[axisIndex];
      if (projection < -kSupportSelectionEpsilon) {
        support = support + axis * extent;
      } else if (axisIndex == 0 ? projection >= kSupportSelectionEpsilon : projection > kSupportSelectionEpsilon) {
        support = support - axis * extent;
      }
    }
    return support;
  }

  struct BoxBoxContactManifold
  {
    moho::math::Vector3f pointOnA;
    moho::math::Vector3f pointOnB;
    moho::math::Vector3f penetrationNormal;
    float penetrationDepth;
  };

  /**
   * Runs SAT overlap checks for two OBBs and returns witness points. Face-axis contacts also fill penetration
   * normal/depth; edge-axis contacts leave those lanes at zero, as in the original.
   */
  [[nodiscard]] bool ComputeBoxBoxContactManifold(
    const moho::math::Box3f& lhs,
    const moho::math::Box3f& rhs,
    BoxBoxContactManifold* outManifold
  ) noexcept
  {
    outManifold->penetrationNormal = moho::math::Vector3f::ZERO;
    outManifold->penetrationDepth = 0.0f;
    const moho::math::Vector3f lhsAxes[3] = {BoxAxis(lhs, 0), BoxAxis(lhs, 2), BoxAxis(lhs, 1)};
    const moho::math::Vector3f rhsAxes[3] = {BoxAxis(rhs, 0), BoxAxis(rhs, 2), BoxAxis(rhs, 1)};

    // Six face axes, then the nine cross products, and copies of the last one up to a whole step.
    constexpr int kFaceAxes = 6;
    constexpr int axisCount = 15;
    constexpr int kPaddedAxes = (axisCount + kAxesAtOnce - 1) / kAxesAtOnce * kAxesAtOnce;
    std::array<moho::math::Vector3f, kPaddedAxes> candidateAxes;
    std::array<float, kPaddedAxes> overlapAlongAxis;
    for (int axisIndex = 0; axisIndex < 3; ++axisIndex) {
      candidateAxes[axisIndex] = lhsAxes[axisIndex];
      candidateAxes[3 + axisIndex] = rhsAxes[axisIndex];
    }

    // The face axes separate most pairs that are apart, so the steps that hold nothing
    // else come before the cross products are formed.
    int axisStep = 0;
    for (; axisStep + kAxesAtOnce <= kFaceAxes; axisStep += kAxesAtOnce) {
      if (!OverlapOnAxes(lhs, rhs, &candidateAxes[axisStep], &overlapAlongAxis[axisStep])) {
        return false;
      }
    }
    for (int axisIndex = kFaceAxes; axisIndex < kPaddedAxes; ++axisIndex) {
      const int cross = std::min(axisIndex, axisCount - 1) - kFaceAxes;
      candidateAxes[axisIndex] = moho::math::Vector3f::Cross(lhsAxes[cross / 3], rhsAxes[cross % 3]);
    }
    for (; axisStep < kPaddedAxes; axisStep += kAxesAtOnce) {
      if (!OverlapOnAxes(lhs, rhs, &candidateAxes[axisStep], &overlapAlongAxis[axisStep])) {
        return false;
      }
    }

    constexpr float kMaximumContactDepth = 1.0e9f;
    float bestDepth = kMaximumContactDepth;
    moho::math::Vector3f bestAxis{};
    int bestAxisIndex = -1;
    bool hasBestAxis = false;
    for (int axisIndex = 0; axisIndex < axisCount; ++axisIndex) {
      const moho::math::Vector3f axis = candidateAxes[axisIndex];
      const float axisLengthSq = moho::math::Vector3f::LengthSq(axis);
      if (kAxisLengthSqEpsilon > axisLengthSq) {
        continue;
      }

      const float invAxisLength = 1.0f / moho::math::SqrtfBinary(axisLengthSq);
      const float normalizedOverlap = overlapAlongAxis[axisIndex] * invAxisLength;
      if (normalizedOverlap < bestDepth) {
        bestDepth = normalizedOverlap;
        // Each axis lane is scaled by the reciprocal on the x87 stack, not by
        // mulss.
        fa::ScaleVectorX87(&bestAxis.x, &axis.x, invAxisLength);
        bestAxisIndex = axisIndex;
        hasBestAxis = true;
      }
    }

    if (!hasBestAxis) {
      return false;
    }

    const moho::math::Vector3f centerDelta = BuildBoxCenter(rhs) - BuildBoxCenter(lhs);
    if ((centerDelta.z * bestAxis.z + centerDelta.x * bestAxis.x) + centerDelta.y * bestAxis.y > 0.0f) {
      bestAxis = -bestAxis;
    }

    if (bestAxisIndex <= 2) {
      outManifold->penetrationNormal = bestAxis;
      outManifold->penetrationDepth = bestDepth;
      const moho::math::Vector3f supportOnA = ComputeSupportPointAgainstDirection(lhs, -bestAxis);
      outManifold->pointOnB = supportOnA;
      outManifold->pointOnA = supportOnA - bestAxis * bestDepth;
      return true;
    }

    if (bestAxisIndex <= 5) {
      outManifold->penetrationNormal = bestAxis;
      outManifold->penetrationDepth = bestDepth;
      const moho::math::Vector3f supportOnA = ComputeSupportPointAgainstDirection(lhs, bestAxis);
      outManifold->pointOnA = supportOnA;
      outManifold->pointOnB = supportOnA + bestAxis * bestDepth;
      return true;
    }

    const int edgeAxisIndex = bestAxisIndex - 6;
    // The original edge/edge branch fills witness points only; its cleared
    // normal and depth remain zero even though the overlap test succeeds.
    const int lhsEdgeIndex = edgeAxisIndex / 3;
    const int rhsEdgeIndex = edgeAxisIndex % 3;

    const moho::math::Vector3f supportOnA = ComputeSupportPointAgainstDirection(lhs, bestAxis);
    const moho::math::Vector3f supportOnB = ComputeSupportPointAgainstDirection(rhs, -bestAxis);

    const moho::math::Vector3f lineAxisLhs = lhsAxes[lhsEdgeIndex];
    const moho::math::Vector3f lineAxisRhs = rhsAxes[rhsEdgeIndex];
    const moho::math::Vector3f crossNormalAndRhs = moho::math::Vector3f::Cross(bestAxis, lineAxisRhs);
    const float denominator =
      (lineAxisLhs.z * crossNormalAndRhs.z + lineAxisLhs.y * crossNormalAndRhs.y) + lineAxisLhs.x * crossNormalAndRhs.x;
    if (platform::Abs(denominator) < kAxisLengthSqEpsilon) {
      return false;
    }

    const float projectionB =
      (supportOnB.z * crossNormalAndRhs.z + supportOnB.y * crossNormalAndRhs.y) + crossNormalAndRhs.x * supportOnB.x;
    const float projectionA =
      (crossNormalAndRhs.x * supportOnA.x + crossNormalAndRhs.z * supportOnA.z) + supportOnA.y * crossNormalAndRhs.y;
    const float t = (projectionB - projectionA) / denominator;
    outManifold->pointOnA = supportOnA + lineAxisLhs * t;
    outManifold->pointOnB = outManifold->pointOnA + bestAxis * bestDepth;
    return true;
  }

} // namespace

namespace moho
{
  /**
   * Initializes one collision-primitive base runtime lane.
   */
  CColPrimitiveBase::CColPrimitiveBase() = default;

  /**
   * Initializes box primitive state from local box and stores local-center copy.
   */
  CColPrimitive<moho::math::Box3f>::CColPrimitive(
    const moho::math::Box3f& localBox
  )
    : mShape(localBox)
    , mLocalCenter(localBox.Center[0], localBox.Center[1], localBox.Center[2])
  {}

  /**
   * Computes the world-space AABB from center/basis/extents.
   */
  moho::math::AxisAlignedBox3f CColPrimitive<moho::math::Box3f>::GetBoundingBox() const
  {
    return moho::AxisAlignedBoundsFromBox(mShape);
  }

  /**
   * Box primitive has no sphere view and returns null.
   */
  const moho::math::Sphere3f* CColPrimitive<moho::math::Box3f>::GetSphere() const
  {
    return nullptr;
  }

  /**
   * Returns pointer to the box payload.
   */
  const moho::math::Box3f* CColPrimitive<moho::math::Box3f>::GetBox() const
  {
    return &mShape;
  }

  /**
   * Rotates the local center by the orientation (`MultQuadVec`), adds the world position, and takes the box axes from
   * `VAxes3::VAxes3(orient)`; they used to be open-coded here as a private basis build.
   */
  void CColPrimitive<moho::math::Box3f>::SetTransform(
    const VTransform& transform
  )
  {
    moho::math::Vector3f rotatedCenter{};
    MultQuadVec(&rotatedCenter, &mLocalCenter, &transform.orient_);
    mShape.Center.x = rotatedCenter.x + transform.pos_.x;
    mShape.Center.y = transform.pos_.y + rotatedCenter.y;
    mShape.Center.z = transform.pos_.z + rotatedCenter.z;

    const VAxes3 axes(transform.orient_);
    mShape.Axis[0] = axes.vX;
    mShape.Axis[1] = axes.vY;
    mShape.Axis[2] = axes.vZ;
  }

  /**
   * Writes the primitive's LOCAL center to caller output. So `mShape` is the world-space volume the grid and collision
   * queries use, and `mLocalCenter` is the untransformed offset this accessor exposes.
   */
  moho::math::Vector3f* CColPrimitive<moho::math::Box3f>::GetCenter(
    moho::math::Vector3f* outCenter
  ) const
  {
    *outCenter = mLocalCenter;
    return outCenter;
  }

  /**
   * Copies caller center into the primitive's LOCAL center. The world-space `mShape.Center` is derived from it by
   * `SetTransform`, never written here.
   */
  const moho::math::Vector3f* CColPrimitive<moho::math::Box3f>::SetCenter(
    const moho::math::Vector3f* center
  )
  {
    mLocalCenter = *center;
    return center;
  }

  /**
   * Tests segment-vs-box and fills first hit point, separation direction, and distance from line start.
   *
   * The outputs are written direction, distance, position, in that order.
   */
  bool CColPrimitive<moho::math::Box3f>::CollideLine(
    const moho::math::Vector3f* lineStart,
    const moho::math::Vector3f* lineEnd,
    CollisionSegmentResult* outResult
  ) const
  {
    const moho::math::Segment3f segment = moho::math::MakeSegment3fFromEndpoints(*lineStart, *lineEnd);
    moho::math::Vector3f points[2];
    if (moho::math::FindSegment3Box3(segment, mShape, false, points) == 0) {
      return false;
    }
    const moho::math::Vector3f& hit = points[0];

    // `NormalizeVectorInto` -- zero only at length 0.
    moho::math::Vector3f direction{};
    NormalizeVectorInto(&direction, BuildBoxCenter(mShape) - hit);
    outResult->direction = direction;
    outResult->distanceFromLineStart = moho::math::SqrtfBinary(moho::math::Vector3f::LengthSq(hit - *lineStart));
    outResult->position = hit;
    return true;
  }

  /**
   * Runs OBB-vs-OBB SAT and copies its contact normal/depth, including the
   * original zero-valued edge-axis contact result.
   */
  bool CColPrimitive<moho::math::Box3f>::CollideBox(
    const moho::math::Box3f* box,
    CollisionResult* outResult
  ) const
  {
    BoxBoxContactManifold manifold{};
    if (!ComputeBoxBoxContactManifold(mShape, *box, &manifold)) {
      return false;
    }

    outResult->direction = manifold.penetrationNormal;
    outResult->penetrationDepth = manifold.penetrationDepth;
    return true;
  }

  /**
   * Tests sphere-vs-box overlap and fills penetration direction/depth.
   */
  bool CColPrimitive<moho::math::Box3f>::CollideSphere(
    const moho::math::Sphere3f* sphere,
    CollisionResult* outResult
  ) const
  {
    moho::math::Vector3f closestOnBox;
    const float squaredDistance = moho::math::SquaredDistanceVector3Box3(sphere->Center, mShape, closestOnBox);
    if (!(sphere->Radius * sphere->Radius > squaredDistance)) {
      return false;
    }

    const moho::math::Vector3f center = BuildBoxCenter(mShape);
    const moho::math::Vector3f sphereToBox = sphere->Center - center;
    moho::math::Vector3f direction{};
    NormalizeVectorInto(&direction, sphereToBox);

    outResult->direction = direction;
    outResult->penetrationDepth = sphere->Radius - moho::math::SqrtfBinary(squaredDistance);
    return true;
  }

  /**
   * Returns true when point lies inside oriented box extents.
   */
  bool CColPrimitive<moho::math::Box3f>::PointInShape(
    const moho::math::Vector3f* point
  ) const
  {
    return moho::math::PointInBox3(*point, mShape);
  }

  /**
   * Initializes sphere primitive state from local center/radius.
   */
  CColPrimitive<moho::math::Sphere3f>::CColPrimitive(
    const moho::math::Vector3f& localCenter,
    const float radius
  )
    : mShape(localCenter, radius)
    , mLocalCenter(localCenter)
  {}

  /**
   * Returns the axis-aligned bounds of `{center, radius}`.
   */
  moho::math::AxisAlignedBox3f CColPrimitive<moho::math::Sphere3f>::GetBoundingBox() const
  {
    const float radius = mShape.Radius;
    return {
      moho::math::Vector3f{mShape.Center.x - radius, mShape.Center.y - radius, mShape.Center.z - radius},
      moho::math::Vector3f{mShape.Center.x + radius, mShape.Center.y + radius, mShape.Center.z + radius},
    };
  }

  /**
   * Returns pointer to the sphere payload.
   */
  const moho::math::Sphere3f* CColPrimitive<moho::math::Sphere3f>::GetSphere() const
  {
    return &mShape;
  }

  /**
   * Sphere primitive has no box view and returns null.
   */
  const moho::math::Box3f* CColPrimitive<moho::math::Sphere3f>::GetBox() const
  {
    return nullptr;
  }

  /**
   * Rotates the local center by the orientation (`MultQuadVec`) and adds the
   * world position.
   */
  void CColPrimitive<moho::math::Sphere3f>::SetTransform(
    const VTransform& transform
  )
  {
    moho::math::Vector3f rotatedCenter{};
    MultQuadVec(&rotatedCenter, &mLocalCenter, &transform.orient_);
    mShape.Center.x = transform.pos_.x + rotatedCenter.x;
    mShape.Center.y = transform.pos_.y + rotatedCenter.y;
    mShape.Center.z = transform.pos_.z + rotatedCenter.z;
  }

  /**
   * Writes the primitive's LOCAL center to caller output. `mShape` (the world-space sphere) is written by
   * `SetTransform`.
   */
  moho::math::Vector3f* CColPrimitive<moho::math::Sphere3f>::GetCenter(
    moho::math::Vector3f* outCenter
  ) const
  {
    *outCenter = mLocalCenter;
    return outCenter;
  }

  /**
   * Copies caller center into the primitive's LOCAL center.
   */
  const moho::math::Vector3f* CColPrimitive<moho::math::Sphere3f>::SetCenter(
    const moho::math::Vector3f* center
  )
  {
    mLocalCenter = *center;
    return center;
  }

  /**
   * Tests segment-vs-sphere and fills first hit point, separation direction, and distance from line start.
   */
  bool CColPrimitive<moho::math::Sphere3f>::CollideLine(
    const moho::math::Vector3f* lineStart,
    const moho::math::Vector3f* lineEnd,
    CollisionSegmentResult* outResult
  ) const
  {
    const moho::math::Segment3f segment = moho::math::MakeSegment3fFromEndpoints(*lineStart, *lineEnd);
    moho::math::Vector3f points[2];
    if (moho::math::FindSegment3Sphere3(segment, mShape, points) == 0) {
      return false;
    }
    const moho::math::Vector3f& hit = points[0];

    // `NormalizeVectorInto` -- zero only at length 0.
    moho::math::Vector3f direction{};
    NormalizeVectorInto(&direction, mShape.Center - hit);
    outResult->direction = direction;
    outResult->distanceFromLineStart = moho::math::SqrtfBinary(moho::math::Vector3f::LengthSq(hit - *lineStart));
    outResult->position = hit;
    return true;
  }

  /**
   * Tests box-vs-sphere overlap and fills penetration direction/depth. `Find`'s time limit is this translation unit's
   * copy of `scfa::pInf`, not `FLT_MAX`. Here moho::math::TestBox3Sphere3 and moho::math::FindBox3Sphere3.
   */
  bool CColPrimitive<moho::math::Sphere3f>::CollideBox(
    const moho::math::Box3f* box,
    CollisionResult* outResult
  ) const
  {
    if (!moho::math::TestBox3Sphere3(*box, mShape)) {
      return false;
    }

    const moho::math::Vector3f boxCenter{box->Center[0], box->Center[1], box->Center[2]};
    const moho::math::Vector3f boxToSphere = boxCenter - mShape.Center;
    moho::math::Vector3f direction{};
    NormalizeVectorInto(&direction, boxToSphere);
    outResult->direction = direction;

    float contactTime = 0.0f;
    moho::math::Vector3f contactPoint;
    if (
      moho::math::FindBox3Sphere3(
        *box, mShape, scfa::pInf, moho::math::Vector3f::ZERO, moho::math::Vector3f::ZERO, contactTime, contactPoint
      )
    ) {
      const moho::math::Vector3f sphereToContact = contactPoint - mShape.Center;
      outResult->penetrationDepth =
        mShape.Radius - moho::math::SqrtfBinary(moho::math::Vector3f::LengthSq(sphereToContact));
    }
    return true;
  }

  /**
   * Tests sphere-vs-sphere overlap and fills penetration direction/depth.
   */
  bool CColPrimitive<moho::math::Sphere3f>::CollideSphere(
    const moho::math::Sphere3f* sphere,
    CollisionResult* outResult
  ) const
  {
    const moho::math::Vector3f delta = sphere->Center - mShape.Center;
    const float combinedRadius = sphere->Radius + mShape.Radius;
    const float squaredDistance = (delta.z * delta.z + delta.x * delta.x) + delta.y * delta.y;
    if (!(combinedRadius * combinedRadius > squaredDistance)) {
      return false;
    }

    moho::math::Vector3f direction{};
    NormalizeVectorInto(&direction, delta);
    outResult->direction = direction;
    outResult->penetrationDepth = combinedRadius - moho::math::SqrtfBinary(squaredDistance);
    return true;
  }

  /**
   * Returns true when point lies strictly inside sphere.
   */
  bool CColPrimitive<moho::math::Sphere3f>::PointInShape(
    const moho::math::Vector3f* point
  ) const
  {
    const moho::math::Vector3f delta = *point - mShape.Center;
    const float squaredDistance = (delta.x * delta.x + delta.z * delta.z) + delta.y * delta.y;
    return mShape.Radius * mShape.Radius > squaredDistance;
  }

} // namespace moho
