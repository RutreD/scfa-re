// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GroundSlope.h"

#include "moho/console/CConCommand.h"
#include "moho/render/GroundSlopePatch.h"
#include "moho/terrain/TerrainTessellation.h"

namespace moho
{
  int ren_GroundSlopeRelief = -1;

  TConVar<int> gTConVar_ren_GroundSlopeRelief(
    "ren_GroundSlopeRelief",
    "Direct3D 11, 12 and Vulkan: the ground's fine relief keeps its shape on slopes. As shipped, light loses what "
    "leans up or down a slope: over a third of it at 20 degrees, all of it at 45. -1 (default) on together with "
    "Ground depth (ren_TerrainTessellation), 0 as shipped, 1 on.",
    &ren_GroundSlopeRelief
  );
} // namespace moho

namespace moho::groundslope
{
  namespace
  {
    bool sBuilt = false;
  }

  void SetBuilt(
    const bool built
  ) noexcept
  {
    sBuilt = built;
  }

  const char* BasisTechnique() noexcept
  {
    const bool wanted = ren_GroundSlopeRelief < 0 ? ren_TerrainTessellation : ren_GroundSlopeRelief != 0;
    return sBuilt && wanted ? kTechnique : "TCreateBasis";
  }
} // namespace moho::groundslope
