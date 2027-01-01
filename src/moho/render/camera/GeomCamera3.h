// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/gal/Matrix.h"
#include "scfa/core/containers/Rect2.h"
#include "moho/collision/CGeomSolid3.h"
#include "moho/math/VMatrix4.h"
#include "VTransform.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

namespace moho
{
  struct GeomLine3;

  struct GeomCamera3
  {
    VTransform tranform;
    scfa::gal::Matrix projection;
    scfa::gal::Matrix view;
    scfa::gal::Matrix viewProjection;
    scfa::gal::Matrix inverseProjection;
    scfa::gal::Matrix inverseView;
    scfa::gal::Matrix inverseViewProjection;
    CGeomSolid3 solid1; // 8-aligned
    CGeomSolid3 solid2;
    float lodScale;
    VMatrix4 viewport;

    /**
     * Initializes camera state to identity view/projection defaults and seeds
     * both frustum solids with six planes.
     */
    GeomCamera3();

    /**
     * The implicit copy: every member in order, the two solids through `CGeomSolid3`'s copy constructor. The padding is
     * not copied.
     */
    GeomCamera3(const GeomCamera3&) = default;

    /**
     * The implicit destructor: `solid2` then `solid1`, each `fastvector_n`
     * freeing a heap block and falling back to its inline window.
     */
    ~GeomCamera3() = default;

    /**
     * Initializes camera state and immediately derives view/projection frusta
     * from caller-provided transform and projection.
     */
    GeomCamera3(const VTransform& viewTransform, const scfa::gal::Matrix& projectionMatrix);

    /**
     * The implicit assignment: every member in order, the two solids through
     * `CGeomSolid3::operator=`.
     */
    GeomCamera3& operator=(const GeomCamera3&) = default;

    /**
     * Recomputes all derived camera matrices, clipping solids, and viewport
     * scaling coefficients.
     */
    void Init(const VTransform& viewTransform, const scfa::gal::Matrix& projectionMatrix);

    /**
     * float Updates LOD scale and rebuilds viewport rows used for distance/LOD conversions.
     */
    void SetLODScale(float value);

    /**
     * Applies a new camera transform while preserving current projection.
     */
    void Move(const VTransform& viewTransform);

    /**
     * Applies a new projection while preserving current camera transform.
     */
    void SetProjection(const scfa::gal::Matrix& projectionMatrix);

    /**
     * Converts one point in the caller-supplied screen rectangle into a world-space ray through the inverse
     * view-projection matrix. The four bounds are the same lanes `Project`'s bounds overload takes.
     */
    [[nodiscard]] GeomLine3 Unproject(
      const moho::math::Vector2f& screenPoint,
      float viewportX0,
      float viewportX1,
      float viewportY0,
      float viewportY1
    ) const;

    /**
     * Unprojects one point given in this camera's own viewport pixels, by forwarding {x, x + width, y + height, y} to
     * the bounds overload.
     */
    [[nodiscard]] GeomLine3 Unproject(const moho::math::Vector2f& screenPoint) const;

    /**
     * Projects one world point through view-projection and maps NDC to the
     * caller-provided screen rectangle bounds.
     */
    [[nodiscard]]
    moho::math::Vector2f Project(
      const moho::math::Vector3f& worldPoint,
      float viewportX0,
      float viewportX1,
      float viewportY0,
      float viewportY1
    ) const;

    /**
     * Projects one world point to current camera viewport coordinates.
     */
    [[nodiscard]] moho::math::Vector2f Project(const moho::math::Vector3f& worldPoint) const;

    /**
     * Converts one screen-space rectangle to a six-plane world-space frustum
     * solid used for culling/selection tests.
     */
    [[nodiscard]] CGeomSolid3 Unproject(const scfa::Rect2f& screenRect) const;

    /**
     * Reorients camera transform to look from `eye` toward `target` using
     * `up` as roll reference, then rebuilds derived matrices/solids.
     */
    void LookAt(const moho::math::Vector3f& eye, const moho::math::Vector3f& target, const moho::math::Vector3f& up);

    /**
     * int, int, float, float Builds one orthographic projection matrix from integer viewport extents and near/far depth
     * planes, then reinitializes camera state.
     */
    void ViewInitOrtho(std::int32_t viewportHeight, std::int32_t viewportWidth, float nearDepth, float farDepth);

    /**
     * float, float, float, float Rebuilds perspective projection through the original fixed-constant lane and
     * reinitializes camera state.
     */
    void ViewInitPerspective(float fovXRadians, float fovYRadians, float nearDepth, float farDepth);
  };

  /**
   * Builds one D3D-style perspective projection matrix from FOV, depth, and
   * aspect lanes and returns it by value.
   */
  [[nodiscard]]
  VMatrix4
  VEC_D3DProjectionMatrixFOV(float fovXRadians, float fovYRadians, float nearDepth, float farDepth, float aspectRatio);

  /**
   * Writes a right-handed view matrix built from `eye`/`target`/`up` vectors
   * into `dest` and returns `dest` for chaining callsites.
   */
  VMatrix4* VEC_LookAtMatrix(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    VMatrix4* dest,
    const moho::math::Vector3f& up
  );

  /**
   * Builds one camera view matrix from `eye`/`target`/`up` by transposing the orientation rows from `VEC_LookAtMatrix`
   * and composing translated row-3 lanes (`-dot(position, basisAxis)`).
   */
  VMatrix4* VEC_LookAtViewMatrix(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    VMatrix4* dest,
    const moho::math::Vector3f& up
  );

  /**
   * Builds the pixel-exact screen-space projection both world-space overlays push before they draw: an off-centre
   * orthographic matrix over (0,0)-(width,height) with the D3D half-texel shift folded into the translation row.
   */
  [[nodiscard]] inline VMatrix4 MakeViewportPixelProjection(
    const GeomCamera3& camera
  ) noexcept
  {
    const float width = static_cast<float>(static_cast<std::int32_t>(camera.viewport.r[3].z));
    const float height = static_cast<float>(static_cast<std::int32_t>(camera.viewport.r[3].w));
    constexpr float kLeftEdge = -0.0f;
    constexpr float kTopEdge = -0.0f;

    VMatrix4 projection{};
    projection.r[0] = Vector4f{2.0f / width, 0.0f, 0.0f, 0.0f};
    projection.r[1] = Vector4f{0.0f, 2.0f / (kTopEdge - height), 0.0f, 0.0f};
    projection.r[2] = Vector4f{0.0f, 0.0f, -0.5f, 0.0f};
    projection.r[3] =
      Vector4f{(width / (kLeftEdge - width)) - (1.0f / width), (height / height) + (1.0f / height), 0.5f, 1.0f};
    return projection;
  }

  /**
   * Encloses eight points in one axis-aligned box. Seeds min and max from the first point rather than from infinities,
   * which is why the caller always hands it a full set.
   */
  moho::math::AxisAlignedBox3f*
  EncloseCornerSet(moho::math::AxisAlignedBox3f* outBox, const moho::math::Vector3f* corners);

  /**
   * Projects an axis-aligned box through a 4x4 matrix and returns the box that encloses the result. All eight corners
   * are carried through individually, each with its own perspective divide, because a projected box is not a box.
   */
  moho::math::AxisAlignedBox3f* ProjectBoxByMatrix(
    const VMatrix4* matrix,
    const moho::math::AxisAlignedBox3f* box,
    moho::math::AxisAlignedBox3f* outBox
  );

} // namespace moho
