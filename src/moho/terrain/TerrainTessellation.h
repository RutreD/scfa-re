// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/containers/String.h"

namespace moho
{
  class StratumMaterial;

  /**
   * Added in our engine implementation: what a terrain layer's albedo file name says it is: 1 for rock, sand, dirt
   * and the like, 0 for plant layers (grass, moss, ...), 0.5 when it says neither or both. 0 for an empty name.
   */
  [[nodiscard]] float TERRAIN_LayerRelief(const fa::string& path);

  /**
   * Added in our engine implementation: Direct3D 12 and Vulkan terrain tessellation
   * (terrain_tess.fx); off by default.
   */
  extern bool ren_TerrainTessellation;

  /**
   * Added in our engine implementation (ren_TerrainTessellation).
   */
  void TERRAIN_SetTessellationLayers(const StratumMaterial& strata);

  /**
   * Added in our engine implementation: the effect loader says what it built terrain.fx for.
   */
  void TERRAIN_SetTessellationBuilt(bool built);

  /**
   * Added in our engine implementation: rebuilds terrain.fx once the switch is on and it was built without.
   */
  bool TERRAIN_ApplyTessellationLive();
} // namespace moho
