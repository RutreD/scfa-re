// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "GeomCamera3.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>

#include "legacy/containers/Vector.h"
#include "moho/sim/STIMap.h"
#include "platform/NanSign.h"

namespace moho
{
  /**
   * Declared in moho/math/QuaternionMath.h; that header is not included here because its header-scope yaw constants
   * would add dynamic initializers to this translation unit.
   */
  moho::math::Quaternionf*
  MatrixColumnsToQuatCanonical(const moho::math::Vector3f* matrixColumns, moho::math::Quaternionf* out) noexcept;

  /**
   * defined here, beside the camera that reads it, rather than in
   * moho/render/RCamManager.cpp, which registers its console variable; the
   * simulation links this file without the client's render code.
   */
  float cam_DefaultLOD = 1.0f;
} // namespace moho

namespace
{
  constexpr std::uint32_t kFrustumPlaneCount = 6;
  constexpr float kPerspectiveDefaultFovXRadians = 1.5707964f;
  constexpr float kPerspectiveDefaultFovYRadians = 1.5707964f;
  constexpr float kPerspectiveDefaultNearDepth = -10.0f;
  constexpr float kPerspectiveDefaultFarDepth = -10000.0f;
  constexpr float kPerspectiveDefaultAspect = 1.0f;

  const std::array<moho::Vector4f, kFrustumPlaneCount> kClipSpaceFrustumPlanes{
    moho::Vector4f{-1.0f, 0.0f, 0.0f, -1.0f},
    moho::Vector4f{1.0f, 0.0f, 0.0f, -1.0f},
    moho::Vector4f{0.0f, -1.0f, 0.0f, -1.0f},
    moho::Vector4f{0.0f, 1.0f, 0.0f, -1.0f},
    moho::Vector4f{0.0f, 0.0f, -1.0f, 0.0f},
    moho::Vector4f{0.0f, 0.0f, 1.0f, -1.0f},
  };

  /**
   * Builds a `GeomCamera3` derived matrix (`view`/`inverseView`) from a `VTransform`. Delegates to the real,
   * address-cited `VMatrix4::Set` (`MathReflection.cpp`) rather than a textbook quaternion-to- matrix formula.
   */
  [[nodiscard]] moho::VMatrix4 BuildMatrixFromTransform(
    const moho::VTransform& transform
  ) noexcept
  {
    moho::VMatrix4 matrix{};
    matrix.Set(transform.orient_, transform.pos_);
    return matrix;
  }

  [[nodiscard]] bool InvertMatrixGeneral(
    const moho::VMatrix4& matrix,
    moho::VMatrix4* const outInverse
  ) noexcept
  {
    if (!outInverse) {
      return false;
    }

    float augmented[4][8]{
      {matrix.r[0].x, matrix.r[0].y, matrix.r[0].z, matrix.r[0].w, 1.0f, 0.0f, 0.0f, 0.0f},
      {matrix.r[1].x, matrix.r[1].y, matrix.r[1].z, matrix.r[1].w, 0.0f, 1.0f, 0.0f, 0.0f},
      {matrix.r[2].x, matrix.r[2].y, matrix.r[2].z, matrix.r[2].w, 0.0f, 0.0f, 1.0f, 0.0f},
      {matrix.r[3].x, matrix.r[3].y, matrix.r[3].z, matrix.r[3].w, 0.0f, 0.0f, 0.0f, 1.0f},
    };

    for (std::size_t pivotColumn = 0; pivotColumn < 4; ++pivotColumn) {
      std::size_t pivotRow = pivotColumn;
      float pivotMagnitude = std::fabs(augmented[pivotRow][pivotColumn]);
      for (std::size_t row = pivotColumn + 1; row < 4; ++row) {
        const float candidateMagnitude = std::fabs(augmented[row][pivotColumn]);
        if (candidateMagnitude > pivotMagnitude) {
          pivotMagnitude = candidateMagnitude;
          pivotRow = row;
        }
      }

      if (pivotMagnitude == 0.0f) {
        return false;
      }

      if (pivotRow != pivotColumn) {
        for (std::size_t column = 0; column < 8; ++column) {
          std::swap(augmented[pivotColumn][column], augmented[pivotRow][column]);
        }
      }

      const float pivotValue = augmented[pivotColumn][pivotColumn];
      const float reciprocalPivot = 1.0f / pivotValue;
      for (std::size_t column = 0; column < 8; ++column) {
        augmented[pivotColumn][column] *= reciprocalPivot;
      }

      for (std::size_t row = 0; row < 4; ++row) {
        if (row == pivotColumn) {
          continue;
        }

        const float factor = augmented[row][pivotColumn];
        if (factor == 0.0f) {
          continue;
        }

        for (std::size_t column = 0; column < 8; ++column) {
          augmented[row][column] -= factor * augmented[pivotColumn][column];
        }
      }
    }

    outInverse->r[0] = {
      augmented[0][4],
      augmented[0][5],
      augmented[0][6],
      augmented[0][7],
    };
    outInverse->r[1] = {
      augmented[1][4],
      augmented[1][5],
      augmented[1][6],
      augmented[1][7],
    };
    outInverse->r[2] = {
      augmented[2][4],
      augmented[2][5],
      augmented[2][6],
      augmented[2][7],
    };
    outInverse->r[3] = {
      augmented[3][4],
      augmented[3][5],
      augmented[3][6],
      augmented[3][7],
    };
    return true;
  }

  /**
   * `out[i] = dot(matrix.r[i], columnVector)` - applies `matrix` on the left to `columnVector` treated as a column.
   */
  [[nodiscard]] moho::Vector4f DotMatrixRows(
    const moho::VMatrix4& matrix,
    const moho::Vector4f& columnVector
  ) noexcept
  {
    return {
      (matrix.r[0].x * columnVector.x) + (matrix.r[0].y * columnVector.y) + (matrix.r[0].z * columnVector.z) +
        (matrix.r[0].w * columnVector.w),
      (matrix.r[1].x * columnVector.x) + (matrix.r[1].y * columnVector.y) + (matrix.r[1].z * columnVector.z) +
        (matrix.r[1].w * columnVector.w),
      (matrix.r[2].x * columnVector.x) + (matrix.r[2].y * columnVector.y) + (matrix.r[2].z * columnVector.z) +
        (matrix.r[2].w * columnVector.w),
      (matrix.r[3].x * columnVector.x) + (matrix.r[3].y * columnVector.y) + (matrix.r[3].z * columnVector.z) +
        (matrix.r[3].w * columnVector.w),
    };
  }

  [[nodiscard]] moho::math::Plane3f BuildNormalizedPlane(
    const moho::Vector4f& clipPlane,
    const moho::VMatrix4& matrix
  ) noexcept
  {
    // Extracts one world-space clipping plane from a combined view/projection
    // matrix (the standard Gribb/Hartmann technique). Plane extraction needs
    // `matrix` applied on the left to `clipPlane` as a column (`DotMatrixRows`,
    // above) - `operator*(vRow, M)`, this engine's point-transform convention,
    // is a DIFFERENT operation and silently combines matrix columns instead
    // of rows: confirmed live, using it here collapsed every plane except the
    // single-component near plane toward the matrix's (large-magnitude,
    // translation-derived) last row and produced near-duplicate,
    // wrongly-oriented planes - left/right both normalized to
    // ~(0.363, 0.845, -0.393) instead of being mirrored in x, which made the
    // tesselator's root-tile frustum test reject the whole terrain every
    // frame.
    const moho::Vector4f transformed = DotMatrixRows(matrix, clipPlane);
    const float reciprocalLength = 1.0f /
      std::sqrt((transformed.x * transformed.x) + (transformed.y * transformed.y) + (transformed.z * transformed.z));
    return {
      {transformed.x * reciprocalLength, transformed.y * reciprocalLength, transformed.z * reciprocalLength},
      platform::Minus(transformed.w) * reciprocalLength,
    };
  }

  struct ProjectionPoint
  {
    float x{};
    float y{};
    float z{};
  };

  [[nodiscard]] ProjectionPoint ProjectFromInverseProjection(
    const moho::VMatrix4& inverseProjection,
    const float x,
    const float y,
    const float z
  ) noexcept
  {
    const float reciprocalW = 1.0f /
      ((inverseProjection.r[0].w * x) + (inverseProjection.r[1].w * y) + (inverseProjection.r[2].w * z) +
       inverseProjection.r[3].w);
    return {
      ((inverseProjection.r[0].x * x) + (inverseProjection.r[1].x * y) + (inverseProjection.r[2].x * z) +
       inverseProjection.r[3].x) *
        reciprocalW,
      ((inverseProjection.r[0].y * x) + (inverseProjection.r[1].y * y) + (inverseProjection.r[2].y * z) +
       inverseProjection.r[3].y) *
        reciprocalW,
      ((inverseProjection.r[0].z * x) + (inverseProjection.r[1].z * y) + (inverseProjection.r[2].z * z) +
       inverseProjection.r[3].z) *
        reciprocalW,
    };
  }

  [[nodiscard]] ProjectionPoint ProjectFromMatrix(
    const moho::VMatrix4& matrix,
    const float x,
    const float y,
    const float z
  ) noexcept
  {
    const float reciprocalW = 1.0f / ((matrix.r[0].w * x) + (matrix.r[1].w * y) + (matrix.r[2].w * z) + matrix.r[3].w);
    return {
      ((matrix.r[0].x * x) + (matrix.r[1].x * y) + (matrix.r[2].x * z) + matrix.r[3].x) * reciprocalW,
      ((matrix.r[0].y * x) + (matrix.r[1].y * y) + (matrix.r[2].y * z) + matrix.r[3].y) * reciprocalW,
      ((matrix.r[0].z * x) + (matrix.r[1].z * y) + (matrix.r[2].z * z) + matrix.r[3].z) * reciprocalW,
    };
  }

  [[nodiscard]] float Distance3(
    const ProjectionPoint& lhs,
    const ProjectionPoint& rhs
  ) noexcept
  {
    const float dx = lhs.x - rhs.x;
    const float dy = lhs.y - rhs.y;
    const float dz = lhs.z - rhs.z;
    return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
  }

  void InitializeFrustumStorage(
    moho::GeomCamera3* const camera
  )
  {
    const moho::math::Plane3f defaultPlane{};
    camera->solid1.ResizePlanes(kFrustumPlaneCount, defaultPlane);
    camera->solid2.ResizePlanes(kFrustumPlaneCount, defaultPlane);
  }

  [[nodiscard]] moho::VMatrix4 BuildLookAtMatrix(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    const moho::math::Vector3f& up
  ) noexcept
  {
    moho::math::Vector3f forward{eye.x - target.x, eye.y - target.y, eye.z - target.z};
    if (moho::math::Vector3f::Normalize(&forward) == 0.0f) {
      forward = {0.0f, 0.0f, 1.0f};
    }

    moho::math::Vector3f right = moho::math::Vector3f::Cross(up, forward);
    if (moho::math::Vector3f::Normalize(&right) == 0.0f) {
      right.x = (forward.z * forward.z) - (platform::Minus(forward.x) * forward.y);
      right.y = (platform::Minus(forward.x) * forward.x) - (forward.y * forward.z);
      right.z = (forward.y * forward.y) - (forward.z * forward.x);
      moho::math::Vector3f::Normalize(&right);
    }

    const moho::math::Vector3f correctedUp = moho::math::Vector3f::Cross(forward, right);

    moho::VMatrix4 matrix{};
    matrix.r[0] = {right.x, right.y, right.z, 0.0f};
    matrix.r[1] = {correctedUp.x, correctedUp.y, correctedUp.z, 0.0f};
    matrix.r[2] = {forward.x, forward.y, forward.z, 0.0f};
    matrix.r[3] = {eye.x, eye.y, eye.z, 1.0f};
    return matrix;
  }

  [[nodiscard]] moho::VMatrix4 BuildD3DProjectionMatrixFov(
    const float fovXRadians,
    const float fovYRadians,
    const float nearDepth,
    const float farDepth,
    const float aspectRatio
  ) noexcept
  {
    const float tanHalfFovX = std::tan(fovXRadians * 0.5f);
    const float tanHalfFovY = std::tan(fovYRadians * 0.5f);

    float halfWidth = tanHalfFovX;
    float halfHeight = tanHalfFovX / aspectRatio;
    if ((tanHalfFovY * aspectRatio) <= tanHalfFovX) {
      halfHeight = tanHalfFovY;
      halfWidth = aspectRatio * halfHeight;
    }

    const float left = platform::Minus(halfWidth);
    const float right = halfWidth;
    const float bottom = platform::Minus(halfHeight);
    const float top = halfHeight;

    const float reciprocalWidth = 1.0f / (right - left);
    const float reciprocalHeight = 1.0f / (top - bottom);

    moho::VMatrix4 projectionMatrix{};
    projectionMatrix.r[2].x = platform::Minus((left + halfWidth) * reciprocalWidth);
    projectionMatrix.r[2].y = platform::Minus((bottom + halfHeight) * reciprocalHeight);
    projectionMatrix.r[2].z = farDepth / (nearDepth - farDepth);
    projectionMatrix.r[2].w = -1.0f;

    projectionMatrix.r[0].x = reciprocalWidth * 2.0f;
    projectionMatrix.r[0].y = 0.0f;
    projectionMatrix.r[0].z = 0.0f;
    projectionMatrix.r[0].w = 0.0f;

    projectionMatrix.r[1].x = 0.0f;
    projectionMatrix.r[1].y = reciprocalHeight * 2.0f;
    projectionMatrix.r[1].z = 0.0f;
    projectionMatrix.r[1].w = 0.0f;

    projectionMatrix.r[3].x = 0.0f;
    projectionMatrix.r[3].y = 0.0f;
    projectionMatrix.r[3].z = (nearDepth * farDepth) / (farDepth - nearDepth);
    projectionMatrix.r[3].w = 0.0f;
    return projectionMatrix;
  }
} // namespace

namespace moho
{
  /**
   * A box has eight corners; the projection carries every one of them.
   */
  constexpr int kProjectedCornerCount = 8;

  /**
   * Initializes camera state to identity view/projection defaults and seeds
   * both frustum solids with six planes.
   */
  GeomCamera3::GeomCamera3()
    : lodScale(1.0f)
  {
    tranform.orient_ = moho::math::Quaternionf::Identity();
    tranform.pos_ = {0.0f, 0.0f, 0.0f};
    viewport = VMatrix4::Identity();
    viewport.r[3] = {0.0f, 0.0f, 1.0f, 1.0f};

    InitializeFrustumStorage(this);
    const VTransform identityTransform{};
    Init(identityTransform, VMatrix4::Identity());
    // The seed is the live `cam_DefaultLOD` console variable, which
    // `SC_CameraScaleLOD` rewrites from the graphics-detail option (0.9 on
    // High), not a fixed 1.0.
    SetLODScale(cam_DefaultLOD);
  }

  /**
   * Initializes camera state and immediately derives view/projection frusta
   * from caller-provided transform and projection.
   */
  GeomCamera3::GeomCamera3(
    const VTransform& viewTransform,
    const scfa::gal::Matrix& projectionMatrix
  )
    : lodScale(1.0f)
  {
    tranform.orient_ = moho::math::Quaternionf::Identity();
    tranform.pos_ = {0.0f, 0.0f, 0.0f};
    viewport = VMatrix4::Identity();
    viewport.r[3] = {0.0f, 0.0f, 1.0f, 1.0f};

    InitializeFrustumStorage(this);
    Init(viewTransform, projectionMatrix);
  }

  /**
   * Recomputes all derived camera matrices, clipping solids, and viewport
   * scaling coefficients.
   */
  void GeomCamera3::Init(
    const VTransform& viewTransform,
    const scfa::gal::Matrix& projectionMatrix
  )
  {
    tranform = viewTransform;

    const VTransform inverseTransform = viewTransform.Inverse();
    view = BuildMatrixFromTransform(inverseTransform);
    projection = projectionMatrix;
    inverseView = BuildMatrixFromTransform(viewTransform);

    if (!InvertMatrixGeneral(projectionMatrix, &inverseProjection)) {
      inverseProjection = VMatrix4::Identity();
    }

    viewProjection = VMatrix4::Multiply(view, projection);
    inverseViewProjection = VMatrix4::Multiply(inverseProjection, inverseView);

    InitializeFrustumStorage(this);
    for (std::size_t planeIndex = 0; planeIndex < kFrustumPlaneCount; ++planeIndex) {
      const Vector4f& clipPlane = kClipSpaceFrustumPlanes[planeIndex];
      solid1.planes_[planeIndex] = BuildNormalizedPlane(clipPlane, projection);
      solid2.planes_[planeIndex] = BuildNormalizedPlane(clipPlane, viewProjection);
    }

    const ProjectionPoint leftNear = ProjectFromInverseProjection(inverseProjection, -1.0f, 0.0f, 0.0f);
    const ProjectionPoint rightNear = ProjectFromInverseProjection(inverseProjection, 1.0f, 0.0f, 0.0f);
    const ProjectionPoint leftFar = ProjectFromInverseProjection(inverseProjection, -1.0f, 0.0f, 1.0f);
    const ProjectionPoint rightFar = ProjectFromInverseProjection(inverseProjection, 1.0f, 0.0f, 1.0f);

    const float nearWidth = Distance3(leftNear, rightNear);
    const float farWidth = Distance3(leftFar, rightFar);
    const float widthSlope = (farWidth - nearWidth) / (leftFar.z - leftNear.z);
    const float widthIntercept = nearWidth - (leftNear.z * widthSlope);

    // `viewportRowSource` is a covector (an interpolant row, like a plane), not
    // a point - `DotMatrixRows` (matrix-applied-on-the-left) is required here.
    // `operator*(vRow, M)` looks superficially plausible here (it is the
    // "obvious" way to combine a Vector4f with a VMatrix4) but is the
    // point-transform convention and produces a different vector: it blends
    // `view`'s ROW 2/ROW 3 directly, which makes `widthIntercept`'s near-zero
    // magnitude (a real, near-clip-scale constant) swallow `view.row3` - the
    // camera's own world-space translation - instead of combining with `view`'s
    // Z-column the way `viewSpaceZ(worldPoint)` actually does. The bug was
    // invisible near the world origin (both conventions agree when
    // `view.row2 == view`'s Z-column, which happens only when `view`'s rotation
    // block is symmetric) and only shows up once the camera sits far from
    // `(0,0,0)`, exactly this map's situation (world span 0-1024, camera around
    // world Z~950): `GetIntersectionResult` (`CTesselator.cpp`) never returned
    // `kAccept` because the resulting `viewport.r[1]`-based depth estimate was
    // structurally blind to the camera's actual distance from scene content,
    // not just from the origin.
    const Vector4f viewportRowSource{0.0f, 0.0f, widthSlope, widthIntercept};
    viewport.r[0] = DotMatrixRows(view, viewportRowSource);

    const float reciprocalViewportDepth = 1.0f / viewport.r[3].z;
    viewport.r[2] = viewport.r[0];
    viewport.r[2] *= reciprocalViewportDepth;

    viewport.r[1] = viewport.r[0];
    viewport.r[1] *= lodScale;
  }

  /**
   * float Updates LOD scale and rebuilds viewport rows used for distance/LOD conversions.
   */
  void GeomCamera3::SetLODScale(
    const float value
  )
  {
    lodScale = value;

    const float reciprocalViewportDepth = 1.0f / viewport.r[3].z;
    viewport.r[2] = viewport.r[0];
    viewport.r[2] *= lodScale;
    viewport.r[2] *= reciprocalViewportDepth;

    viewport.r[1] = viewport.r[0];
    viewport.r[1] *= lodScale;
  }

  /**
   * Applies a new camera transform while preserving current projection.
   */
  void GeomCamera3::Move(
    const VTransform& viewTransform
  )
  {
    Init(viewTransform, projection);
  }

  /**
   * Applies a new projection while preserving current camera transform.
   */
  void GeomCamera3::SetProjection(
    const scfa::gal::Matrix& projectionMatrix
  )
  {
    Init(tranform, projectionMatrix);
  }

  /**
   * See the declaration - unprojects one point of the caller-supplied screen
   * rectangle into a world-space ray.
   */
  GeomLine3 GeomCamera3::Unproject(
    const moho::math::Vector2f& screenPoint,
    const float viewportX0,
    const float viewportX1,
    const float viewportY0,
    const float viewportY1
  ) const
  {
    const float ndcX = (((screenPoint.x - viewportX0) / (viewportX1 - viewportX0)) * 2.0f) - 1.0f;
    const float ndcY = (((screenPoint.y - viewportY0) / (viewportY1 - viewportY0)) * 2.0f) - 1.0f;

    const ProjectionPoint nearPoint = ProjectFromMatrix(inverseViewProjection, ndcX, ndcY, 0.0f);
    const ProjectionPoint farPoint = ProjectFromMatrix(inverseViewProjection, ndcX, ndcY, 1.0f);

    GeomLine3 line{};
    line.pos = {nearPoint.x, nearPoint.y, nearPoint.z};
    line.dir = {
      farPoint.x - nearPoint.x,
      farPoint.y - nearPoint.y,
      farPoint.z - nearPoint.z,
    };
    line.farthest = moho::math::Vector3f::Normalize(&line.dir);
    line.closest = 0.0f;
    return line;
  }

  /**
   * Unprojects one point expressed in this camera's own viewport pixels.
   */
  GeomLine3 GeomCamera3::Unproject(
    const moho::math::Vector2f& screenPoint
  ) const
  {
    return Unproject(
      screenPoint,
      viewport.r[3].x,
      viewport.r[3].x + viewport.r[3].z,
      viewport.r[3].y + viewport.r[3].w,
      viewport.r[3].y
    );
  }

  /**
   * Projects one world point through view-projection and maps NDC into the
   * caller-provided viewport bounds.
   */
  moho::math::Vector2f GeomCamera3::Project(
    const moho::math::Vector3f& worldPoint,
    const float viewportX0,
    const float viewportX1,
    const float viewportY0,
    const float viewportY1
  ) const
  {
    const float reciprocalW = 1.0f /
      ((viewProjection.r[0].w * worldPoint.x) + (viewProjection.r[1].w * worldPoint.y) +
       (viewProjection.r[2].w * worldPoint.z) + viewProjection.r[3].w);

    const float projectedX = ((viewProjection.r[0].x * worldPoint.x) + (viewProjection.r[1].x * worldPoint.y) +
                              (viewProjection.r[2].x * worldPoint.z) + viewProjection.r[3].x) *
      reciprocalW;
    const float projectedY = ((viewProjection.r[0].y * worldPoint.x) + (viewProjection.r[1].y * worldPoint.y) +
                              (viewProjection.r[2].y * worldPoint.z) + viewProjection.r[3].y) *
      reciprocalW;

    return {
      (((viewportX1 - viewportX0) * (projectedX - -1.0f)) * 0.5f) + viewportX0,
      (((viewportY1 - viewportY0) * (projectedY - -1.0f)) * 0.5f) + viewportY0,
    };
  }

  /**
   * Projects one world point into current camera viewport coordinates.
   */
  moho::math::Vector2f GeomCamera3::Project(
    const moho::math::Vector3f& worldPoint
  ) const
  {
    return Project(
      worldPoint, viewport.r[3].x, viewport.r[3].x + viewport.r[3].z, viewport.r[3].y + viewport.r[3].w, viewport.r[3].y
    );
  }

  /**
   * Converts one screen-space rectangle into a world-space frustum solid.
   */
  CGeomSolid3 GeomCamera3::Unproject(
    const scfa::Rect2f& screenRect
  ) const
  {
    const float viewportX = viewport.r[3].x;
    const float viewportY = viewport.r[3].y;
    const float viewportWidth = viewport.r[3].z;
    const float viewportHeight = viewport.r[3].w;

    const float ndcX0 = (((screenRect.x0 - viewportX) / viewportWidth) * 2.0f) - 1.0f;
    const float ndcX1 = (((screenRect.x1 - viewportX) / viewportWidth) * 2.0f) - 1.0f;
    const float ndcY0 = (((screenRect.z0 - viewportY) / viewportHeight) * 2.0f) - 1.0f;
    const float ndcY1 = (((screenRect.z1 - viewportY) / viewportHeight) * 2.0f) - 1.0f;

    const std::array<Vector4f, kFrustumPlaneCount> clipRectFrustumPlanes{
      Vector4f{-1.0f, 0.0f, 0.0f, ndcX0},
      Vector4f{1.0f, 0.0f, 0.0f, platform::Minus(ndcX1)},
      Vector4f{0.0f, -1.0f, 0.0f, platform::Minus(ndcY1)},
      Vector4f{0.0f, 1.0f, 0.0f, ndcY0},
      Vector4f{0.0f, 0.0f, -1.0f, 0.0f},
      Vector4f{0.0f, 0.0f, 1.0f, -1.0f},
    };

    CGeomSolid3 solid;
    solid.ResizePlanes(kFrustumPlaneCount, moho::math::Plane3f{});
    for (std::size_t planeIndex = 0; planeIndex < kFrustumPlaneCount; ++planeIndex) {
      solid.planes_[planeIndex] = BuildNormalizedPlane(clipRectFrustumPlanes[planeIndex], viewProjection);
    }

    return solid;
  }

  /**
   * Builds one D3D-style perspective projection matrix from caller FOV/depth
   * lanes and returns it by value.
   */
  VMatrix4 VEC_D3DProjectionMatrixFOV(
    const float fovXRadians,
    const float fovYRadians,
    const float nearDepth,
    const float farDepth,
    const float aspectRatio
  )
  {
    return BuildD3DProjectionMatrixFov(fovXRadians, fovYRadians, nearDepth, farDepth, aspectRatio);
  }

  VMatrix4* VEC_LookAtMatrix(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    VMatrix4* const dest,
    const moho::math::Vector3f& up
  )
  {
    *dest = BuildLookAtMatrix(eye, target, up);
    return dest;
  }

  /**
   * Builds one camera view matrix from `eye`/`target`/`up` by transposing the orientation rows from `VEC_LookAtMatrix`
   * and composing translated row-3 lanes (`-dot(position, basisAxis)`).
   */
  VMatrix4* VEC_LookAtViewMatrix(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    VMatrix4* const dest,
    const moho::math::Vector3f& up
  )
  {
    VMatrix4 lookAt{};
    const VMatrix4* const source = VEC_LookAtMatrix(eye, target, &lookAt, up);

    const float m00 = source->r[0].x;
    const float m01 = source->r[0].y;
    const float m02 = source->r[0].z;
    const float m10 = source->r[1].x;
    const float m11 = source->r[1].y;
    const float m12 = source->r[1].z;
    const float m20 = source->r[2].x;
    const float m21 = source->r[2].y;
    const float m22 = source->r[2].z;
    const float m30 = source->r[3].x;
    const float m31 = source->r[3].y;
    const float m32 = source->r[3].z;

    dest->r[0].x = m00;
    dest->r[0].y = m10;
    dest->r[0].z = m20;
    dest->r[0].w = 0.0f;

    dest->r[1].x = m01;
    dest->r[1].y = m11;
    dest->r[1].z = m21;
    dest->r[1].w = 0.0f;

    dest->r[2].x = m02;
    dest->r[2].y = m12;
    dest->r[2].z = m22;
    dest->r[2].w = 0.0f;

    dest->r[3].x = platform::Minus((m32 * m02) + (m31 * m01) + (m30 * m00));
    dest->r[3].y = platform::Minus((m32 * m12) + (m31 * m11) + (m30 * m10));
    dest->r[3].z = platform::Minus((m32 * m22) + (m31 * m21) + (m30 * m20));
    dest->r[3].w = 1.0f;

    return dest;
  }

  /**
   * Reorients the camera transform from eye/target/up and re-initializes all
   * derived camera state using current projection.
   */
  void GeomCamera3::LookAt(
    const moho::math::Vector3f& eye,
    const moho::math::Vector3f& target,
    const moho::math::Vector3f& up
  )
  {
    const VMatrix4 lookAtMatrix = BuildLookAtMatrix(eye, target, up);

    // The three basis rows are copied into a 3x3 and handed to
    // `MatrixColumnsToQuatCanonical`, which transposes them and runs the shared
    // trace/dominant-axis conversion.
    VTransform viewTransform{};
    const moho::math::Vector3f basis[3] = {
      {lookAtMatrix.r[0].x, lookAtMatrix.r[0].y, lookAtMatrix.r[0].z},
      {lookAtMatrix.r[1].x, lookAtMatrix.r[1].y, lookAtMatrix.r[1].z},
      {lookAtMatrix.r[2].x, lookAtMatrix.r[2].y, lookAtMatrix.r[2].z},
    };
    (void)MatrixColumnsToQuatCanonical(basis, &viewTransform.orient_);
    viewTransform.pos_ = {lookAtMatrix.r[3].x, lookAtMatrix.r[3].y, lookAtMatrix.r[3].z};

    Init(viewTransform, projection);
  }

  /**
   * int, int, float, float Builds orthographic projection lanes and reinitializes camera state with the current
   * transform.
   */
  void GeomCamera3::ViewInitOrtho(
    const std::int32_t viewportHeight,
    const std::int32_t viewportWidth,
    const float nearDepth,
    const float farDepth
  )
  {
    const float left = static_cast<float>(-viewportWidth) * 0.5f;
    const float right = static_cast<float>(viewportWidth) * 0.5f;
    const float bottom = static_cast<float>(-viewportHeight) * 0.5f;
    const float top = static_cast<float>(viewportHeight) * 0.5f;

    VMatrix4 orthographicProjection{};
    orthographicProjection.r[0].x = 2.0f / (right - left);
    orthographicProjection.r[1].y = 2.0f / (top - bottom);
    orthographicProjection.r[2].z = 1.0f / (platform::Minus(farDepth) - platform::Minus(nearDepth));
    orthographicProjection.r[3].x = ((left + right) / (left - right)) - (1.0f / static_cast<float>(viewportWidth));
    orthographicProjection.r[3].y = ((bottom + top) / (bottom - top)) + (1.0f / static_cast<float>(viewportHeight));
    orthographicProjection.r[3].z =
      platform::Minus(nearDepth) / (platform::Minus(nearDepth) - platform::Minus(farDepth));
    orthographicProjection.r[3].w = 1.0f;

    Init(tranform, orthographicProjection);
  }

  /**
   * float, float, float, float Rebuilds perspective projection through the original fixed-constant lane and
   * reinitializes camera state.
   */
  void GeomCamera3::ViewInitPerspective(
    float fovXRadians,
    float fovYRadians,
    float nearDepth,
    float farDepth
  )
  {
    (void)fovXRadians;
    (void)fovYRadians;
    (void)nearDepth;
    (void)farDepth;

    const VMatrix4 perspectiveProjection = VEC_D3DProjectionMatrixFOV(
      kPerspectiveDefaultFovXRadians,
      kPerspectiveDefaultFovYRadians,
      kPerspectiveDefaultNearDepth,
      kPerspectiveDefaultFarDepth,
      kPerspectiveDefaultAspect
    );
    Init(tranform, perspectiveProjection);
  }
  /**
   * Encloses eight points in one axis-aligned box.
   */
  moho::math::AxisAlignedBox3f* EncloseCornerSet(
    moho::math::AxisAlignedBox3f* const outBox,
    const moho::math::Vector3f* const corners
  )
  {
    // Seeded from corner 0 - there is no infinity sentinel, so an empty set is
    // not representable here.
    outBox->Min = corners[0];
    outBox->Max = corners[0];

    for (int index = 1; index < kProjectedCornerCount; ++index) {
      const moho::math::Vector3f& corner = corners[index];
      outBox->Min.X() = std::min(outBox->Min.X(), corner.X());
      outBox->Min.Y() = std::min(outBox->Min.Y(), corner.Y());
      outBox->Min.Z() = std::min(outBox->Min.Z(), corner.Z());
      outBox->Max.X() = std::max(outBox->Max.X(), corner.X());
      outBox->Max.Y() = std::max(outBox->Max.Y(), corner.Y());
      outBox->Max.Z() = std::max(outBox->Max.Z(), corner.Z());
    }

    return outBox;
  }

  /**
   * Projects an axis-aligned box through a 4x4 matrix and encloses the result. Each corner is the row vector
   * `(x, y, z, 1)` times the matrix: component c of the result is `r[0][c] * x + r[1][c] * y + r[2][c] * z + r[3][c]`.
   */
  moho::math::AxisAlignedBox3f* ProjectBoxByMatrix(
    const VMatrix4* const matrix,
    const moho::math::AxisAlignedBox3f* const box,
    moho::math::AxisAlignedBox3f* const outBox
  )
  {
    moho::math::Vector3f corners[kProjectedCornerCount]{};
    for (int index = 0; index < kProjectedCornerCount; ++index) {
      const float x = ((index & 1) != 0) ? box->Max.X() : box->Min.X();
      const float y = ((index & 2) != 0) ? box->Max.Y() : box->Min.Y();
      const float z = ((index & 4) != 0) ? box->Max.Z() : box->Min.Z();

      const ProjectionPoint projected = ProjectFromMatrix(*matrix, x, y, z);
      corners[index] = moho::math::Vector3f(projected.x, projected.y, projected.z);
    }

    return EncloseCornerSet(outBox, corners);
  }

} // namespace moho
