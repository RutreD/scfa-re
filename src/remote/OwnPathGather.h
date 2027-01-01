// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/PathLane.h"

namespace moho
{
  class Sim;
} // namespace moho

namespace scfa::remote
{
  /**
   * Gathers planned land-unit corner paths for every army bit set in `armyMask`, reading navigator fields directly
   * (never calling checksum-folding accessors such as `GetTargetPos`). Clears `outPaths[army]` for each set bit.
   */
  void GatherArmyPaths(
    const moho::Sim& sim,
    std::uint32_t armyMask,
    std::vector<wire::SPathPoint>& scratchRoute,
    std::array<std::vector<wire::SUnitPath>, wire::CDecalRoutes::kArmies>& outPaths
  );
} // namespace scfa::remote
