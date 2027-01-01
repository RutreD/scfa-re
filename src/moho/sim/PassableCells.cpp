// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/PassableCells.h"

#include <cstdint>
#include <utility>

#include "moho/console/CConCommand.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  SPassableCellsUse gMoveSearchCells{"MOVESEARCH"};
  TConVar<bool> gTConVar_sim_MoveSearchTable(
    "sim_MoveSearchTable",
    "A unit that searches a free place to move to or to land on reads from a table where its footprint fits, instead "
    "of testing the ground under it at each cell (same answers).",
    &gMoveSearchCells.mOn
  );
  TConVar<bool> gTConVar_sim_MoveSearchTableCheck(
    "sim_MoveSearchTableCheck",
    "With sim_MoveSearchTable: every cell the table answers for is tested as well (MOVESEARCH mismatch lines; counts "
    "every 65,536 cells).",
    &gMoveSearchCells.mCheck
  );

  bool OCCUPY_IsCellPassable(
    const COGrid& grid,
    const SFootprint& footprint,
    const bool onWater,
    const SOCellPos& cell
  )
  {
    EOccupancyCaps occupancyCaps = OCCUPY_MobileCheck(footprint, *grid.sim->mMapData, cell);
    if (onWater) {
      const std::uint8_t masked = std::to_underlying(occupancyCaps) & ~std::to_underlying(EOccupancyCaps::OC_SUB);
      occupancyCaps = static_cast<EOccupancyCaps>(masked);
    }
    return std::to_underlying(OCCUPY_FootprintFits(grid, cell, footprint, occupancyCaps)) != 0u;
  }

  void SPassableCellsUse::Mismatch(
    const SOCellPos& cell,
    const char* const told
  )
  {
    if (++mMismatches <= 20u) {
      scfa::Warnf("%s mismatch: cell %d,%d, the table said: %s", mName, int{cell.x}, int{cell.z}, told);
    }
  }

  CPassableCells::CPassableCells(
    const COGrid& grid,
    const SFootprint& footprint,
    const bool onWater,
    SPassableCellsUse& use
  )
    : mGrid(grid)
    , mFootprint(footprint)
    , mUse(use)
    , mOnWater(onWater)
  {
    if (use.mOn && !IsSimWorkerThread()) {
      // The table only remembers what it worked out from the grid and the map.
      mTable.emplace(
        const_cast<COGrid&>(grid).mFootprintFits, grid, footprint, onWater ? EFitsAs::Swimmer : EFitsAs::Walker
      );
    }
  }

  bool CPassableCells::Passable(
    const SOCellPos& cell
  )
  {
    const int known = mTable ? mTable->Ask(cell.x, cell.z) : -1;
    if (mUse.mCheck && mTable) {
      Check(cell, known);
    }
    return known >= 0 ? known != 0 : OCCUPY_IsCellPassable(mGrid, mFootprint, mOnWater, cell);
  }

  void CPassableCells::Check(
    const SOCellPos& cell,
    const int known
  ) const
  {
    mUse.mTold += known >= 0 ? 1u : 0u;
    if (known >= 0 && (known != 0) != OCCUPY_IsCellPassable(mGrid, mFootprint, mOnWater, cell)) {
      mUse.Mismatch(cell, known != 0 ? "it fits" : "it doesn't fit");
    }
    if (++mUse.mAsked % 65536u == 0u) {
      scfa::Logf(
        "%s cells %llu, told by the table %llu, mismatches %llu, tiles worked out %llu\n",
        mUse.mName,
        static_cast<unsigned long long>(mUse.mAsked),
        static_cast<unsigned long long>(mUse.mTold),
        static_cast<unsigned long long>(mUse.mMismatches),
        static_cast<unsigned long long>(mGrid.mFootprintFits.Filled())
      );
    }
  }
} // namespace moho
