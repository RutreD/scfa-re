// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "moho/containers/SCoordsVec2.h"
#include "moho/math/Vector3f.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"

namespace moho
{
  /**
   * The last ring that the search for a formation slot looks at: it ends with the ring in which it made 2000 tries.
   */
  [[nodiscard]] consteval std::int32_t FORMATION_LastSlotRing()
  {
    std::int32_t ring = 0;
    for (std::int32_t tries = 0; tries < 2000; tries += 8 * ring) {
      ++ring;
    }
    return ring;
  }
  inline constexpr std::int32_t kLastSlotRing = FORMATION_LastSlotRing();

  /**
   * Walks the square rings `first` to `last` around `from`, column by column, and stops at the first place for which
   * `isFree(dx, dz, place)` holds.
   */
  template <class IsFree>
  [[nodiscard]] bool FORMATION_WalkSlotRings(
    const SCoordsVec2& from,
    const std::int32_t first,
    const std::int32_t last,
    const IsFree& isFree,
    SCoordsVec2& slot
  )
  {
    for (std::int32_t radius = first; radius <= last; ++radius) {
      for (std::int32_t dx = -radius; dx <= radius; ++dx) {
        const std::int32_t step = (dx == -radius || dx == radius) ? 1 : radius * 2;
        for (std::int32_t dz = -radius; dz <= radius; dz += step) {
          const SCoordsVec2 candidate{static_cast<float>(dx) + from.x, static_cast<float>(dz) + from.z};
          if (isFree(dx, dz, candidate)) {
            slot = candidate;
            return true;
          }
        }
      }
    }
    return false;
  }

  /**
   * Added in our engine implementation (sim_FormationSlotTable): which places of the rings around one position a
   * footprint fits on, from `CFootprintFits`.
   */
  class CFormationSlotCells
  {
  public:
    /**
     * False when the table can't answer for these places, or with `knownOnly` when it would have to work something out.
     */
    [[nodiscard]] bool Read(
      CFootprintFits& table,
      const COGrid& grid,
      const SFootprint& footprint,
      const SCoordsVec2& from,
      const bool knownOnly
    )
    {
      constexpr float kFarthest = 30000.0f; // a cell is a 16-bit number
      if (!(from.x > -kFarthest && from.x < kFarthest && from.z > -kFarthest && from.z < kFarthest)) {
        return false;
      }
      // A place's cell comes from its own rounded sum, so two places can share a cell and leave the next one out.
      for (std::size_t i = 0u; i < kPlaces; ++i) {
        const float offset = static_cast<float>(static_cast<std::int32_t>(i) - kLastSlotRing);
        const SOCellPos cell = footprint.ToCellPos(moho::math::Vector3f{offset + from.x, 0.0f, offset + from.z});
        mColumns[i] = cell.x;
        mRows[i] = cell.z;
      }
      const std::int32_t x = mColumns.front();
      const std::int32_t z = mRows.front();
      const std::int32_t count = mColumns.back() - x + 1;
      const std::int32_t rows = mRows.back() - z + 1;
      if (
        count < 1 || rows < 1 || count > 64 || rows > 64 ||
        !table.Read(
          grid,
          footprint,
          x,
          z,
          static_cast<std::uint32_t>(count),
          static_cast<std::uint32_t>(rows),
          mFits.data(),
          knownOnly
        )
      ) {
        return false;
      }
      mAny = false;
      for (std::int32_t row = 0; row < rows; ++row) {
        mAny = mAny || mFits[static_cast<std::size_t>(row)] != 0u;
      }
      return true;
    }

    /**
     * Whether the footprint fits on any of the places.
     */
    [[nodiscard]] bool Any() const noexcept
    {
      return mAny;
    }

    [[nodiscard]] bool Fits(
      const std::int32_t dx,
      const std::int32_t dz
    ) const noexcept
    {
      const std::int32_t column = mColumns[static_cast<std::size_t>(dx + kLastSlotRing)] - mColumns.front();
      const std::int32_t row = mRows[static_cast<std::size_t>(dz + kLastSlotRing)] - mRows.front();
      return ((mFits[static_cast<std::size_t>(row)] >> column) & 1u) != 0u;
    }

  private:
    static constexpr std::size_t kPlaces = 2u * static_cast<std::size_t>(kLastSlotRing) + 1u;
    std::array<std::int32_t, kPlaces> mColumns;
    std::array<std::int32_t, kPlaces> mRows;
    std::array<std::uint64_t, 64> mFits;
    bool mAny = false;
  };

  /**
   * The first free place of the rings around `from`: `footprint` fits on it, and `isFree(place)` holds. With `table`
   * only the places it fits on are looked at.
   */
  template <class IsFree>
  [[nodiscard]] bool FORMATION_FindSlotAround(
    const COGrid& grid,
    CFootprintFits* const table,
    const SFootprint& footprint,
    const SCoordsVec2& from,
    const IsFree& isFree,
    SCoordsVec2& slot
  )
  {
    const auto tested = [&](std::int32_t, std::int32_t, const SCoordsVec2& place) {
      return std::to_underlying(footprint.FitsAt(place, grid)) != 0u && isFree(place);
    };
    if (table == nullptr) {
      return FORMATION_WalkSlotRings(from, 1, kLastSlotRing, tested, slot);
    }

    // Two rings of tests cost less than a tile that nobody asked for yet.
    constexpr std::int32_t kTestedRings = 2;
    CFormationSlotCells cells;
    std::int32_t first = 1;
    if (!cells.Read(*table, grid, footprint, from, true)) {
      if (FORMATION_WalkSlotRings(from, 1, kTestedRings, tested, slot)) {
        return true;
      }
      first = kTestedRings + 1;
      if (!cells.Read(*table, grid, footprint, from, false)) {
        return FORMATION_WalkSlotRings(from, first, kLastSlotRing, tested, slot);
      }
    }
    return cells.Any() &&
      FORMATION_WalkSlotRings(
             from, first, kLastSlotRing, [&](const std::int32_t dx, const std::int32_t dz, const SCoordsVec2& place) {
      return cells.Fits(dx, dz) && isFree(place);
    }, slot
      );
  }
} // namespace moho
