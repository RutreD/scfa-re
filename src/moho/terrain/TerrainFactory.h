// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>

#include "moho/terrain/TerrainCommon.h"

namespace moho
{
  /**
   * Added in our engine implementation (issue #1415): the terrain's level of detail that is drawn, `graphics_Fidelity`
   * within the levels there are.
   */
  [[nodiscard]] std::int32_t TERRAIN_Fidelity() noexcept;

  /**
   * Terrain factory entrypoint used by world-view render paths.
   */
  class IRenTerrain
  {
  public:
    /**
     * Makes the terrain renderer for TERRAIN_Fidelity, with a line in the log.
     */
    [[nodiscard]] static std::unique_ptr<TerrainCommon> Create();

    /**
     * Runs the IRenTerrain destructor lane and conditionally frees the object
     * storage when the delete flag requests heap release.
     */
    static IRenTerrain* DeleteWithFlag(IRenTerrain* object, std::uint8_t deleteFlags) noexcept;
  };
} // namespace moho
