// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "moho/sim/COGrid.h"

namespace moho
{
  class CUnitMotion;
  class Sim;

  extern bool sim_MotionPrepass;
  extern bool sim_MotionPrepassCheck;

  /**
   * Added in our engine implementation (`sim_MotionPrepass`, 64-bit): parts of a unit's motion turn computed ahead on
   * the sim workers.
   *
   * Units and props only move in the grid when the beat's coordinates advance, after the task stages, so during
   * stage A the grid gather of `CUnitMotion::ProcessSurfaceCollisionFromLastMove` reads the same data in every unit's
   * turn unless a unit or prop is placed, removed, reshaped or warped in between. Before stage A the workers run that
   * gather for the units that made it in the tick before (`MOTION_NoteQuery`), so idle units cost nothing. A unit's
   * turn takes the prepared result only when its own box and flags are bit-identical to the prepared ones and no unit
   * or prop bounds or grid cell changed since, on the whole map (`gCollidePlacesVersion`) or, with
   * `sim_GatherAreaStamps`, in the blocks of cells the gather walked; else it gathers as before. Same results in the
   * same order, so it only saves work.
   */
  extern std::uint64_t gCollidePlacesVersion;

  /**
   * Runs the gathers for this tick's stage A on the workers. Call right before stage A.
   */
  void MOTION_PrepareStage(Sim& sim);

  /**
   * Drops what is left of the prepass and stops the grid's area stamps. Call right after stage A.
   */
  void MOTION_EndStage(Sim& sim);

  /**
   * Notes that `motion`'s unit gathers this tick, so the next tick prepares its gather.
   */
  void MOTION_NoteQuery(const CUnitMotion& motion);

  /**
   * How many units noted their gather this tick (always 0 on 32-bit).
   */
  [[nodiscard]] std::size_t MOTION_NotedQueries() noexcept;

  /**
   * Copies the prepared gather of `motion` into `out` when it is what `CollectEntitiesInBox(out, flags, box)` would
   * give now; returns false (and leaves `out` alone) otherwise.
   */
  [[nodiscard]] bool MOTION_TakeSurfaceHits(
    const CUnitMotion& motion,
    EEntityType flags,
    const moho::math::Box3f& box,
    scfa::core::FastVectorN<CollisionResult, 10>& out
  );
} // namespace moho
