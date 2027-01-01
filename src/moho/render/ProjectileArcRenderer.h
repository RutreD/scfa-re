// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/Vector3.h"
#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Map.h"

namespace moho
{
  class CD3DPrimBatcher;
  class CWldSession;

  /**
   * Gates the whole arc pass from `CUIWorldView::Render`. Typed `bool`, not
   * `int32_t`: `register_SimConVar_UI_RenProjectileArcs` constructs a
   * `TConVar<bool>` over this storage, not `TConVar<int>`.
   */
  extern bool UI_RenProjectileArcs;
  struct GeomCamera3;

  /**
   * How many trail samples one projectile keeps inline before the vector spills
   * to the heap.
   */
  inline constexpr std::size_t kProjectileArcInlineSamples = 256;

  /**
   * One projectile's screen trail, the mapped value of the arc table.
   */
  struct ProjectileArcTrack
  {
    /**
     * Set when the owning projectile was seen this frame. The draw pass clears
     * it after emitting the trail, and any track still clear at the end of the
     * pass has its key queued for erase.
     */
    bool mActive = false;

    /**
     * Screen-trail sample positions, oldest first.
     */
    scfa::fastvector_n<moho::math::Vector3f, kProjectileArcInlineSamples> mSamples{};

    /**
     * Frames since the last sample was appended.
     */
    std::int32_t mTicksSinceSample = 0;

    /**
     * The projectile's position this frame, drawn as the trail's leading end.
     */
    moho::math::Vector3f mLatestPosition{};

    /**
     * Whether the projectile is near enough to draw its trail at all.
     */
    bool mVisible = false;

    ProjectileArcTrack() = default;

    /**
     * Copies one track field by field, rebinding the destination's sample vector onto its own inline buffer before
     * copying the elements across.
     */
    ProjectileArcTrack(
      const ProjectileArcTrack& other
    )
    {
      *this = other;
    }

    ProjectileArcTrack& operator=(
      const ProjectileArcTrack& other
    )
    {
      if (this != &other) {
        mActive = other.mActive;
        mSamples.InitInlineAndCopyFrom(other.mSamples);
        mTicksSinceSample = other.mTicksSinceSample;
        mLatestPosition = other.mLatestPosition;
        mVisible = other.mVisible;
      }
      return *this;
    }
  };

  static_assert(alignof(ProjectileArcTrack) == 8, "ProjectileArcTrack must be 8-aligned");

  /**
   * Arc tracks keyed by entity id. Head node, so the map object starts.
   */
  using ProjectileArcTable = fa::map<std::int32_t, ProjectileArcTrack>;

  /**
   * Draws the screen-space trail behind every in-flight projectile, gated on the `UI_RenProjectileArcs` CVar by the
   * caller. Two passes.
   */
  void
  RenderProjectileArcs(CWldSession* session, GeomCamera3* camera, CD3DPrimBatcher* primBatcher, float tickFraction);
} // namespace moho
