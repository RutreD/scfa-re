// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/math/Box2.h"
#include "moho/math/Box3.h"
#include "moho/math/Circle2.h"
#include "moho/math/Line3.h"
#include "moho/math/Segment3.h"
#include "moho/math/Sphere3.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

/**
 * Added in our engine implementation (dedicated-server plan WPR.21): the
 * geometry queries the engine calls (intersection, distance and containment of
 * segments, lines, boxes, spheres and circles).
 */
namespace moho::math
{
  /**
   * Returns the number of intersection points (0, 1 or 2) and writes them to
   * `points`.
   */
  [[nodiscard]] int
  FindSegment3Box3(const Segment3f& segment, const Box3f& box, bool solid, Vector3f points[2]) noexcept;

  /**
   * Returns the number of intersection points (0, 1 or 2) and writes them to
   * `points`. ZeroThreshold is the constructor's Math<float>::ZERO_TOLERANCE.
   */
  [[nodiscard]] int FindSegment3Sphere3(const Segment3f& segment, const Sphere3f& sphere, Vector3f points[2]) noexcept;

  [[nodiscard]] bool TestBox3Sphere3(const Box3f& box, const Sphere3f& sphere) noexcept;

  /**
   * The swept test of a sphere moving at `velocity1` against a box moving at `velocity0`, up to `tMax`. On true,
   * `contactTime` and `contactPoint` hold the query's m_fContactTime and m_kContactPoint.
   */
  [[nodiscard]] bool FindBox3Sphere3(
    const Box3f& box,
    const Sphere3f& sphere,
    float tMax,
    const Vector3f& velocity0,
    const Vector3f& velocity1,
    float& contactTime,
    Vector3f& contactPoint
  ) noexcept;

  /**
   * Squared distance from `point` to `box`; `closestOnBox` is the query's
   * closest point on the box (m_kClosestPoint1).
   */
  [[nodiscard]] float
  SquaredDistanceVector3Box3(const Vector3f& point, const Box3f& box, Vector3f& closestOnBox) noexcept;

  /**
   * Squared distance from `point` to `segment`; `closestOnSegment` is the
   * query's m_kClosestPoint1.
   */
  [[nodiscard]] float
  SquaredDistanceVector3Segment3(const Vector3f& point, const Segment3f& segment, Vector3f& closestOnSegment) noexcept;

  /**
   * the squared distance.
   */
  [[nodiscard]] float DistanceVector3Segment3(const Vector3f& point, const Segment3f& segment) noexcept;

  [[nodiscard]] bool TestBox2Box2(const Box2f& box0, const Box2f& box1) noexcept;

  /**
   * IntrBox2Circle2<float>::Test: DistVector2Box2<float>::Get from the circle's
   * centre to the box, against the radius.
   */
  [[nodiscard]] bool TestBox2Circle2(const Box2f& box, const Circle2f& circle) noexcept;

  /**
   * IntrLine3Box3<float>::Test: the separating-axis test of an infinite line.
   */
  [[nodiscard]] bool TestLine3Box3(const Line3f& line, const Box3f& box) noexcept;

  [[nodiscard]] bool PointInBox3(const Vector3f& point, const Box3f& box) noexcept;

  /**
   * The axis-aligned box of `points`: unit axes, centre and extents from the
   * per-lane minimum and maximum.
   */
  [[nodiscard]] Box3f ContAlignedBox3(int quantity, const Vector3f* points) noexcept;
} // namespace moho::math
