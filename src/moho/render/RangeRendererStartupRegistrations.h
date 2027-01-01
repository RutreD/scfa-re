// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho
{
  /**
   * Console-variable state for the range-ring renderer.
   *
   * The engine exposes the whole range-ring pass through seven console
   * variables that are bound to these globals by the static-initialiser
   * registrations in `RangeRendererStartupRegistrations.cpp`.
   */

  /**
   * Draw range rings for the current selection.
   */
  extern bool range_RenderSelected;

  /**
   * Draw range rings for the hovered/highlighted unit.
   */
  extern bool range_RenderHighlighted;

  /**
   * Draw range rings for the pending build placement.
   */
  extern bool range_RenderBuild;

  /**
   * Fill ring interiors instead of drawing outlines only.
   */
  extern bool range_Fill;

  /**
   * Inner ring thickness coefficient (default 1/1024).
   */
  extern float range_InnerThicknessCoeff;

  /**
   * Outer ring thickness coefficient (default 1/1024).
   */
  extern float range_OuterThicknessCoeff;

  /**
   * Draws the current selection's rings at the cursor, so that a UI mod can ask for the engine's real ring geometry
   * there, as `range_RenderBuild` gives it for a building being placed.
   */
  extern bool range_RenderSelectedAtCursor;

  /**
   * Draws the selection's *reclaim* reach at the cursor, which is a different
   * radius from the build-range overlay: `CUnitReclaimTask` (TASKSTATE_Waiting)
   * rejects a target when
   *
   *   rawDistance - MaxFootprintExtent(self) - MaxFootprintExtent(target)
   *     > Economy.MaxBuildDistance
   *
   * and `MaxFootprintExtent` is `max(mSizeX, mSizeZ)` - the *whole* footprint,
   * not its half-extent. So measured from its own centre a unit reclaims out to
   * `MaxBuildDistance + max(mSizeX, mSizeZ)`, which for a 5x5 factory is 10
   * against an engineer's 6 even though both blueprints leave
   * `MaxBuildDistance` at the engine default of 5.
   */
  extern bool range_RenderReclaimAtCursor;

  /**
   * Draws the attack range of the unit under the cursor - one ring, the widest
   * weapon profile that unit actually carries, in the military red - so a
   * modifier key can answer "how far does that thing shoot" without selecting
   * it.
   *
   * This is not `range_RenderHighlighted`, which it neither replaces nor
   * changes. That flag drives the engine's own hovered-unit pass, which draws
   * *every* profile the hovered unit matches and only for the focus army's own
   * units. This one draws a single ring and does not filter by army, because a
   * player hovering something they have not selected is usually asking about a
   * threat.
   */
  extern bool range_RenderHoveredAttack;

  /**
   * FAF FA-Binary-Patches #149 (range ring stencil overflow), extended to the
   * outlines: `func_RenderRings` draws fill rings and outline bands 127 at a
   * time with a stencil flush after each batch, so 128 or more overlapping
   * rings merge without ring outlines inside the merged area (#149) and
   * without gaps in the outer outline (the edge loop #149 left alone). Default
   * true; false keeps the original 1000-payload batches and single passes.
   * Render only.
   */
  extern bool range_StencilFlush;

  /**
   * Performance switch: `func_RenderRings` drops the ring volumes "Cast" would
   * draw with no effect on the image - those outside the camera's view of the
   * ring slab, and, with `range_StencilFlush`, the fills and outlines that only
   * reach parts of the view another single fill already holds (zoomed in on a
   * large selection, nearly all of them). Default true; false casts every
   * volume as the original does. Render only.
   */
  extern bool range_ViewCull;

  /**
   * Merge allied Radar, Sonar, Omni, and CounterIntel range rings into active overlays (0=off, 1=buildings,
   * 2=all).
   */
  extern int range_RenderAlliedIntel;

  extern bool ren_Ranges;

} // namespace moho
