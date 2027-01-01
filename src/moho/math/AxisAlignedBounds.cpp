// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/math/AxisAlignedBounds.h"

#include <cmath>
#include <limits>

#include "moho/math/GeomQueries.h"

#include "scfa/core/utils/Global.h"
#include "platform/NanSign.h"

/**
 * Engine helpers around moho::math::AxisAlignedBox3f.
 */
namespace moho
{
  moho::math::AxisAlignedBox3f AxisAlignedBoundsFromBox(
    const moho::math::Box3f& box
  ) noexcept
  {
    moho::math::Vector3f vertices[8];
    box.ComputeVertices(vertices);
    const moho::math::Box3f aligned = moho::math::ContAlignedBox3(8, vertices);
    moho::math::AxisAlignedBox3f bounds{};
    for (int axis = 0; axis < 3; ++axis) {
      const float radius = (aligned.Axis[0][axis] * aligned.Extent[0] + aligned.Axis[1][axis] * aligned.Extent[1]) +
        aligned.Axis[2][axis] * aligned.Extent[2];
      bounds.Min[axis] = aligned.Center[axis] - radius;
      bounds.Max[axis] = aligned.Center[axis] + radius;
    }
    return bounds;
  }

  template <class T>
  [[nodiscard]] const T& Empty();

  template <>
  const moho::math::AxisAlignedBox3f& Empty<moho::math::AxisAlignedBox3f>()
  {
    static const float kPositiveInfinity = scfa::pInf;
    static const moho::math::AxisAlignedBox3f kEmpty{
      moho::math::Vector3f{kPositiveInfinity, kPositiveInfinity, kPositiveInfinity},
      moho::math::Vector3f{-kPositiveInfinity, -kPositiveInfinity, -kPositiveInfinity},
    };
    return kEmpty;
  }

  namespace
  {
    /**
     * Smallest positive normal float.
     */
    constexpr float kRaySlabMinDirMagnitude = std::numeric_limits<float>::min();

    void ClipAxis(
      const float origin,
      const float direction,
      const float boxMin,
      const float boxMax,
      float& tEnter,
      float& tExit
    ) noexcept
    {
      // unordered (NaN) direction skips the axis as well.
      if (!(platform::Abs(direction) >= kRaySlabMinDirMagnitude)) {
        return;
      }

      const float invDir = 1.0f / direction;
      float t0 = (boxMin - origin) * invDir;
      float t1 = (boxMax - origin) * invDir;

      // The exit bound keeps its old value only when the candidate is strictly
      // greater, so an unordered candidate is stored.
      if (direction <= 0.0f) {
        if (t1 > tEnter) {
          tEnter = t1;
        }
        tExit = (t0 > tExit) ? tExit : t0;
      } else {
        if (t0 > tEnter) {
          tEnter = t0;
        }
        tExit = (t1 > tExit) ? tExit : t1;
      }
    }
  } // namespace

  /**
   * Slab-clip a ray against an axis-aligned box. The ray state holds origin + direction + a running `[tEnter, tExit]`
   * interval; each axis with a non-degenerate direction component contributes a slab and trims the interval.
   */
  bool RayBoxSlabClip(
    RaySlabState& state,
    const moho::math::AxisAlignedBox3f& box
  ) noexcept
  {
    ClipAxis(state.originX, state.dirX, box.Min.x, box.Max.x, state.tEnter, state.tExit);
    ClipAxis(state.originY, state.dirY, box.Min.y, box.Max.y, state.tEnter, state.tExit);
    ClipAxis(state.originZ, state.dirZ, box.Min.z, box.Max.z, state.tEnter, state.tExit);
    return state.tExit >= state.tEnter;
  }
} // namespace moho
