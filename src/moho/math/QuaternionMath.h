// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace moho
{
  /**
   * Wraps an angle in radians into the signed range `[-pi, pi]` using a
   * modulo by `2*pi`, then applies one corrective wrap when needed.
   */
  [[nodiscard]] float NormalizeAngleSignedRadians(float angleRadians) noexcept;

  /**
   * `NormalizeAngleSignedRadians` as MSVC8 inlined it where the argument was still on the x87 stack: `_CIfmod` receives
   * the unrounded value, and the `< -pi` test reads the unrounded remainder.
   */
  [[nodiscard]] float NormalizeAngleSignedRadiansX87(double angleRadians) noexcept;

  /**
   * Modifies a quaternion in-place to represent a partial rotation around its own axis by the given angle (radians).
   */
  bool RotateQuatByAngle(moho::math::Quaternionf* quat, float rads);

  /**
   * Returns true when every quaternion lane differs by at most 1e-6 from the corresponding lane in `rhs`. Used by SLERP
   * to short-circuit interpolation when the endpoints are already coincident.
   */
  [[nodiscard]] bool QuatsNearEqual(const moho::math::Quaternionf& lhs, const moho::math::Quaternionf& rhs) noexcept;

  /**
   * Renormalizes a quaternion in place. If the magnitude is below 1e-6.
   */
  void NormalizeQuatInPlace(moho::math::Quaternionf* quat) noexcept;

  moho::math::Quaternionf* MatrixToQuat(const moho::math::Vector3f* matrixRows, moho::math::Quaternionf* out) noexcept;

  /**
   * Converts one 3x3 basis matrix (row lanes) into quaternion output using the canonical trace/dominant-axis branch
   * with scalar lane sign matching Lua HPR/prop creation paths.
   */
  moho::math::Quaternionf*
  MatrixRowsToQuatCanonical(const moho::math::Vector3f* matrixRows, moho::math::Quaternionf* out) noexcept;

  /**
   * Transposes one 3x3 matrix from column lanes into row lanes, then forwards
   * to `MatrixRowsToQuatCanonical`.
   */
  moho::math::Quaternionf*
  MatrixColumnsToQuatCanonical(const moho::math::Vector3f* matrixColumns, moho::math::Quaternionf* out) noexcept;

  /**
   * Clamps `amount` to `[0,1]`, flips one endpoint when needed for shortest hemisphere, performs normalized linear
   * interpolation, and writes into `out`.
   */
  moho::math::Quaternionf* QuatLERP(
    const moho::math::Quaternionf* q1,
    const moho::math::Quaternionf* q2,
    moho::math::Quaternionf* out,
    float amount
  ) noexcept;

  /**
   * Spherical linear interpolation between unit quaternions `q1` and `q2` with parameter `t` clamped to `[0, 1]`. Picks
   * the shortest arc, falls back to a normalized linear blend when the angle is small or the sin is non-finite.
   */
  moho::math::Quaternionf* SLERP(
    const moho::math::Quaternionf* q2,
    const moho::math::Quaternionf* q1,
    moho::math::Quaternionf* out,
    float t
  ) noexcept;

  /**
   * Extracts the forward-axis column from a quaternion's rotation matrix, builds a cross-add delta quaternion between
   * that forward axis and a reference vector, applies a partial rotation via RotateQuatByAngle.
   */
  void QuatFromVecRot(moho::math::Quaternionf* quat, const moho::math::Vector3f* refAxis, float rads);

  /**
   * Writes the scalar-first shortest-arc quaternion rotating normalised `v1` onto normalised `v2` (half-vector
   * construction).
   */
  moho::math::Quaternionf* QuatCrossAdd(
    moho::math::Quaternionf* dest,
    moho::math::Vector3f v1,
    moho::math::Vector3f v2,
    const moho::math::Vector3f& fallbackAxis
  );

  /**
   * Extracts one axis-angle representation from a quaternion, returning the
   * normalized axis in `axisOut` and angle (radians) in `angleRadiansOut`.
   */
  void QuatToAxisAndAngle(
    const moho::math::Quaternionf& quaternion,
    moho::math::Vector3f* axisOut,
    float* angleRadiansOut
  ) noexcept;

  /**
   * Converts one axis-angle vector into a quaternion by normalizing the vector, treating its length as the angle, and
   * writing `sin(angle/2)` into the xyz lanes with `cos(angle/2)` in w.
   */
  moho::math::Quaternionf*
  QuatFromAxisAngleVector(moho::math::Quaternionf* quat, moho::math::Vector3f axisAngle) noexcept;

  /**
   * Performs one axis-angle interpolation step from `currentOrientation` toward `goalOrientation` by at most
   * `turnStepRadians`.
   */
  moho::math::Quaternionf* BlendOrientationDeltaByMaxAngle(
    const moho::math::Quaternionf& goalOrientation,
    const moho::math::Quaternionf& currentOrientation,
    float turnStepRadians,
    bool* outNoStep,
    moho::math::Quaternionf* outOrientation
  ) noexcept;

  /**
   * Multiplies two row-major 3x3 matrices (`result = a * b`), each three
   * consecutive `moho::math::Vector3f` rows. `result` must not alias `a`/`b`.
   */
  moho::math::Vector3f* Multiply3x3RowMatrices(
    moho::math::Vector3f* result,
    const moho::math::Vector3f* a,
    const moho::math::Vector3f* b
  ) noexcept;

  /**
   * Builds a row-major 3x3 rotation matrix (three `moho::math::Vector3f` rows) from heading/pitch/roll Euler angles in
   * radians (`headingY * pitchX * rollZ`).
   */
  moho::math::Vector3f*
  BuildRotationMatrixFromEulerHPR(moho::math::Vector3f* outMatrix, float heading, float pitch, float roll) noexcept;

  /**
   * Expands a unit quaternion (engine scalar-first storage: `.w` scalar, `.x/.y/.z` imaginary) into a row-major 3x3
   * rotation matrix, written as three consecutive `moho::math::Vector3f` rows. Returns `outMatrix`.
   */
  moho::math::Vector3f* QuatToMatrix(const moho::math::Quaternionf* quat, moho::math::Vector3f* outMatrix) noexcept;

  /**
   * The orientation's local +Z (forward) axis: the third column of the matrix `QuatToMatrix` expands, the same lanes
   * `VAxes3::vZ` holds: x = 2(xz + wy), y = 2(yz - wx),  z = 1.
   */
  [[nodiscard]] inline moho::math::Vector3f QuatForwardAxis(
    const moho::math::Quaternionf& q
  ) noexcept
  {
    return moho::math::Vector3f{
      ((q.x * q.z) + (q.w * q.y)) * 2.0f,
      ((q.y * q.z) - (q.w * q.x)) * 2.0f,
      1.0f - (((q.x * q.x) + (q.y * q.y)) * 2.0f),
    };
  }

  /**
   * Expands `quat` into a row-major rotation matrix and multiplies `vec` by
   * its three rows, storing the rotated vector in `dest`.
   */
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);

  /**
   * Ordinary scalar-first Hamilton product: `.w` is the scalar, `(.x,.y,.z)` the imaginary lanes, `a` the left operand
   * and `b` the right one. This is the engine's real convention.
   */
  moho::math::Quaternionf MultiplyQuat(const moho::math::Quaternionf& a, const moho::math::Quaternionf& b) noexcept;

  /**
   * Builds the shortest-arc delta that rotates `currentUp` onto `targetNormal`, including the anti-parallel fallback
   * axis selection: when the two are exactly opposed the half-vector degenerates.
   */
  moho::math::Quaternionf* BuildTiltShortestArcDelta(
    const moho::math::Vector3f& targetNormal,
    moho::math::Quaternionf* outDelta,
    const moho::math::Vector3f& currentUp
  ) noexcept;

  /**
   * Ordinary scalar-first conjugate: keeps `.w`, negates `.x`/`.y`/`.z`.
   * Transcribed from `VTransform::Inverse`.
   */
  moho::math::Quaternionf ConjugateQuat(const moho::math::Quaternionf& q) noexcept;
  /**
   * @name Yaw rotations about +Y
   * The original computes each at start-up, in every file that includes its header, as `cos(angle / 2)` in `w` and
   * `axis * sin(angle / 2)` in the other lanes. The simulation steers units with them, so they are written here as the
   * bits of that result: no C library decides them, and none is called at start-up. A lane of `0 * sin` keeps the sign
   * of the sine.
   * @note `MathTypes.YawConstantsAreTheRotationsTheyName`
   * compares each lane with that computation, wherever the tests run:
   * [MathTypesTests.cpp](https://github.com/Draiget/scfa-re/blob/master/tests/math_types/MathTypesTests.cpp).
   * @{
   */

  /**
   * A quarter turn clockwise, seen from above: the angle is -1.5707964f.
   */
  inline constexpr moho::math::Quaternionf kQuatYawNeg90{0x1.6a09e6p-1f, -0.0f, -0x1.6a09e6p-1f, -0.0f};

  /**
   * A quarter turn counter-clockwise: the angle is 1.5707964f.
   */
  inline constexpr moho::math::Quaternionf kQuatYawPos90{0x1.6a09e6p-1f, 0.0f, 0x1.6a09e6p-1f, 0.0f};

  /**
   * An eighth turn clockwise: the angle is -0.78539819f.
   */
  inline constexpr moho::math::Quaternionf kQuatYawNeg45{0x1.d906bcp-1f, -0.0f, -0x1.87de2cp-2f, -0.0f};

  /**
   * An eighth turn counter-clockwise: the angle is 0.78539819f.
   */
  inline constexpr moho::math::Quaternionf kQuatYawPos45{0x1.d906bcp-1f, 0.0f, 0x1.87de2cp-2f, 0.0f};

  /**
   * @}
   */
} // namespace moho
