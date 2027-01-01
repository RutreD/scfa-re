// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/math/Box3.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3f.h"
#include "moho/ui/SDebugDecal.h"
#include "moho/ui/SDebugLine.h"
#include "moho/ui/SDebugScreenText.h"
#include "moho/ui/SDebugWorldText.h"

namespace moho
{
  class CHeightField;
  class CD3DPrimBatcher;
  struct GeomCamera3;
  class VTransform;

  class CDebugCanvas
  {
  public:
    /**
     * Initializes all debug-geometry/text/decal buffers to empty.
     */
    CDebugCanvas();

    /**
     * Releases all debug line/text/decal vector storage lanes.
     */
    ~CDebugCanvas();

    /**
     * Appends a polyline circle in world space to the debug line buffer.
     */
    void AddWireCircle(
      const moho::math::Vector3f& normal,
      const moho::math::Vector3f& center,
      float radius,
      std::uint32_t depth,
      std::uint32_t precision
    );

    /**
     * Emits one debug line segment from `p0` to `p1` with uniform endpoint depth/color.
     */
    void AddLine(const moho::math::Vector3f& p0, const moho::math::Vector3f& p1, std::uint32_t depth);

    /**
     * Draws a 10-step terrain-conforming line by sampling `heightField` between two XZ points.
     */
    void AddContouredLine(
      const moho::math::Vector2f& p0,
      const moho::math::Vector2f& p1,
      std::uint32_t depth,
      const CHeightField& heightField
    );

    /**
     * Emits a wire oval around `center` using axis basis vectors `axis1` and `axis2`.
     */
    void AddWireOval(
      const moho::math::Vector3f& center,
      const moho::math::Vector3f& axis1,
      const moho::math::Vector3f& axis2,
      std::uint32_t depth,
      std::uint32_t precision
    );

    /**
     * Emits ring-based wire sphere debug geometry around `center`.
     */
    void AddWireSphere(
      const moho::math::Vector3f& center,
      const moho::math::Vector3f& upAxis,
      float radius,
      std::uint32_t depth,
      int unused0 = 0,
      int unused1 = 0,
      int unused2 = 0
    );

    /**
     * Draws RGB orientation axes of length `axisLength` from `origin` rotated by `orientation`.
     */
    void
    AddWireCoords(const moho::math::Vector3f& origin, const moho::math::Quaternionf& orientation, float axisLength);

    /**
     * Wrapper that forwards transform orientation/position to the vector+quaternion axis draw lane.
     */
    void AddWireCoords(const VTransform& transform, float axisLength = 1.0f);

    /**
     * Emits 12 wireframe edges for an oriented box.
     */
    void AddWireBox(const moho::math::Box3f& box, std::uint32_t depth);

    /**
     * Draws a closed-form ballistic/parabolic arc in 0.1 time-step segments.
     */
    void AddParabolaClosedForm(
      const moho::math::Vector3f& endPoint,
      const moho::math::Vector3f& startPoint,
      float angle,
      float speed,
      float gravity
    );

    /**
     * Integrates a stepped ballistic arc using per-step velocity + acceleration
     * vectors and emits cyan line segments.
     */
    void AddParabolaStepped(
      const moho::math::Vector3f& velocityStep,
      const moho::math::Vector3f& startPoint,
      const moho::math::Vector3f& endPoint,
      const moho::math::Vector3f& accelerationStep
    );

    /**
     * Renders buffered debug lines/text/decals through the caller-provided
     * prim batcher and camera.
     */
    void Render(CD3DPrimBatcher* primBatcher, const GeomCamera3& camera, int viewportWidth, int viewportHeight) const;

    /**
     * Clears all debug draw/text/decal buffers while preserving vector capacity.
     */
    void Clear();

    /**
     * Appends one line segment to the debug line buffer.
     */
    void DebugDrawLine(const SDebugLine& line);

    /**
     * Builds one world-space text entry from position/text/style/depth lanes
     * and appends it to the debug world-text buffer.
     */
    void AddText(const moho::math::Vector3f& position, const char* text, std::int32_t style, std::uint32_t depth);

    /**
     * Appends one world-space text label to the debug text buffer.
     */
    void AddWorldText(const SDebugWorldText& text);

  public:
    fa::vector<SDebugLine> lines;
    fa::vector<SDebugWorldText> worldText;
    fa::vector<SDebugScreenText> screenText;
    fa::vector<SDebugDecal> decals;
    /**
     * Added in our engine implementation (DrawScreenTable, issue #780): text pinned at screen pixels (origin x, y),
     * drawn over the view; the axes are unused.
     */
    fa::vector<SDebugScreenText> pinnedText;
  };
} // namespace moho
