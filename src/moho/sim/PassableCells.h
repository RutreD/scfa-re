// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>

#include "moho/sim/FootprintFits.h"

namespace moho
{
  class COGrid;
  struct SFootprint;
  struct SOCellPos;

  /**
   * Added in our engine implementation: one use of the table of where footprints fit, its switch and its check mode.
   */
  struct SPassableCellsUse
  {
    const char* mName;
    bool mOn = true;
    bool mCheck = false; // every answer of the table is tested as well
    std::uint64_t mAsked = 0u;
    std::uint64_t mTold = 0u;
    std::uint64_t mMismatches = 0u;

    /**
     * mCheck: logs that the table said `told` of the cell and was wrong.
     */
    void Mismatch(const SOCellPos& cell, const char* told);
  };
  extern SPassableCellsUse gMoveSearchCells; // sim_MoveSearchTable

  /**
   * Whether `footprint` may pass the cell: what the map and the structures leave it, a unit on the water without
   * `OC_SUB`.
   */
  [[nodiscard]] bool
  OCCUPY_IsCellPassable(const COGrid& grid, const SFootprint& footprint, bool onWater, const SOCellPos& cell);

  /**
   * Added in our engine implementation (sim_MoveSearchTable): `OCCUPY_IsCellPassable` for the cells of one search, from
   * the table of where a footprint fits when it can tell. The table belongs to the sim thread.
   */
  class CPassableCells
  {
  public:
    CPassableCells(const COGrid& grid, const SFootprint& footprint, bool onWater, SPassableCellsUse& use);

    [[nodiscard]] bool Passable(const SOCellPos& cell);

    /**
     * Whether no cell of `cells` is passable, as far as the table knows.
     */
    [[nodiscard]] bool NoneIn(
      const scfa::Rect2i& cells
    )
    {
      return mTable && mTable->NoneIn(cells);
    }

    [[nodiscard]] bool UsesTable() const noexcept
    {
      return mTable.has_value();
    }

  private:
    void Check(const SOCellPos& cell, int known) const;

    const COGrid& mGrid;
    const SFootprint& mFootprint;
    SPassableCellsUse& mUse;
    std::optional<CFootprintFits::CAsker> mTable;
    bool mOnWater;
  };
} // namespace moho
