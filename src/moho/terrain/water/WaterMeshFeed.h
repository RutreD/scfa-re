// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <atomic>
#include "moho/terrain/water/WaterlineGrid.h"

namespace moho
{
  class MeshRenderer;
}

/**
 * What the meshes of the frame do to the water simulation (docs/graphics/WATER_SIMULATION.md, "Sources"): the hulls
 * under way leave wakes (WaterHull.h), every body with a volume pushes the water by it (HullDisplacement.h). Render
 * only: nothing here reads or changes game state.
 */
namespace moho::water
{
  /**
   * Once per frame, after the mesh batch has been built and right before StepWaterSimulation: walks the batched units
   * and buildings and hands the simulation their sources.
   */
  void FeedWaterFromMeshes(MeshRenderer& renderer);

  /**
   * Apply the visible bodies' change in volume once, just before the solver consumes the sources.
   */
  void FeedWaterBodyStep();

  /**
   * In a close view, sample a fine pressure wave from the mesh's waterline. This does
   * not enter the queue of volume changes or displace the hull a second time.
   */
  bool InBowView(float x, float z);
  void NoteWetBow(const WetBow& bow);

  /**
   * Effects may tick on workers. Read only the last published detail fade.
   * Negative means the simulated ship effects are disabled.
   * The headless build also ticks emitters and has no water renderer.
   */
  inline std::atomic<float> gWakeParticleFade{-1.f};

  bool UseWaterSourceMask();
} // namespace moho::water
