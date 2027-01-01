// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_RayRefit`): when the ray-traced scene of a frame can be made by fitting the
// boxes of the last one round pieces that moved a little, which costs the card far less than building it anew. Rays
// meet the same things either way; only how fast they find them depends on the boxes, so the scene is built anew
// after some frames, and at once when a piece came, went or jumped.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace scfa::gal
{
  /**
   * How many frames in a row fit the last scene before it is built anew; 0: every changed scene is built.
   */
  inline int gRayRefits = 15;

  /**
   * A piece that moved further than this since the last frame, along one axis, has the scene built anew.
   */
  inline constexpr float kRayRefitFarthest = 2.0f;

  /**
   * One placed piece as the graphics card takes it, the same 64 bytes in Direct3D 12 and Vulkan.
   */
  struct RayPlacedPiece
  {
    float transform[3][4];
    std::uint8_t what[16]; // its number, mask, offset and flags, then the address of its geometry
  };
  static_assert(sizeof(RayPlacedPiece) == 64U);

  /**
   * Whether `now` places the pieces of `before`, in the same order, each no further than a small step away.
   */
  template <class Instance>
  [[nodiscard]] bool RayPiecesOnlyMoved(
    const Instance* const before,
    const Instance* const now,
    const std::size_t count
  ) noexcept
  {
    static_assert(sizeof(Instance) == sizeof(RayPlacedPiece));
    for (std::size_t index = 0U; index < count; ++index) {
      RayPlacedPiece was;
      RayPlacedPiece is;
      std::memcpy(&was, before + index, sizeof(was));
      std::memcpy(&is, now + index, sizeof(is));
      if (std::memcmp(was.what, is.what, sizeof(was.what)) != 0) {
        return false;
      }
      for (int axis = 0; axis < 3; ++axis) {
        // Written so that a place that is no number counts as a jump.
        if (!(std::fabs(is.transform[axis][3] - was.transform[axis][3]) <= kRayRefitFarthest)) {
          return false;
        }
      }
    }
    return true;
  }

  /**
   * How the scene of the last frames was made: built, or fitted `fitted` times since.
   */
  struct RaySceneAge
  {
    bool takesFits = false; // the last build left room for them
    int fitted = 0;

    /**
     * Whether one more frame may fit it.
     */
    [[nodiscard]] bool MayFit() const noexcept
    {
      return takesFits && fitted < gRayRefits;
    }
    void Built() noexcept
    {
      takesFits = gRayRefits > 0;
      fitted = 0;
    }
  };
} // namespace scfa::gal
