// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/TerrainFactory.h"

#include <algorithm>
#include <memory>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/terrain/HighFidelityTerrain.h"
#include "moho/terrain/LowFidelityTerrain.h"
#include "moho/terrain/MediumFidelityTerrain.h"

namespace moho
{
  std::int32_t TERRAIN_Fidelity() noexcept
  {
    return std::clamp<std::int32_t>(graphics_Fidelity, kLowTerrainFidelity, kHighTerrainFidelity);
  }

  /**
   * Makes the terrain renderer for `graphics_Fidelity`. Changed in our engine implementation (issue #1415): there
   * always is one, a number beyond the levels takes the nearest.
   */
  std::unique_ptr<TerrainCommon> IRenTerrain::Create()
  {
    const std::int32_t fidelity = TERRAIN_Fidelity();
    if (fidelity == kLowTerrainFidelity) {
      scfa::Logf("building low fidelity terrain");
      return std::make_unique<LowFidelityTerrain>();
    }
    if (fidelity == kMediumTerrainFidelity) {
      scfa::Logf("building medium fidelity terrain");
      return std::make_unique<MediumFidelityTerrain>();
    }
    scfa::Logf("building high fidelity terrain");
    return std::make_unique<HighFidelityTerrain>();
  }

  /**
   * Runs the IRenTerrain destructor lane and conditionally frees the object
   * storage when the delete flag requests heap release.
   */
  IRenTerrain* IRenTerrain::DeleteWithFlag(
    IRenTerrain* const object,
    const std::uint8_t deleteFlags
  ) noexcept
  {
    object->~IRenTerrain();
    if ((deleteFlags & 0x1u) != 0u) {
      ::operator delete(object);
    }
    return object;
  }
} // namespace moho

// Moved from scfa/core/utils/BoostWrappers.cpp (plan WPL.4): it deletes a render terrain.
