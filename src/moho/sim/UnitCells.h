// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "moho/math/AxisAlignedBox3.h"
#include "moho/sim/CollisionShape.h"
#include "platform/PlatformDefines.h"

#if SCFA_ARCH_64BIT
namespace moho
{
  /**
   * Added in our engine implementation (`sim_GridUnitCells`): the units of each grid cell in one row of memory, in the
   * order of the cell's list, and every unit's bounds in one table. A search drops a unit that it has met in another
   * cell, one of an unwanted army or blueprint, or one out of reach, without reading the unit.
   *
   * Written by the sim thread alone, except for a unit's bounds while the beat's coordinates advance on the workers.
   */
  class CUnitCells
  {
  public:
    static constexpr std::uint32_t kNoPlace = CollisionShapeBase::kNoPlace;
    static constexpr std::uint16_t kKindUnknown = 0xFFFFu; // no blueprint, or an ordinal that doesn't fit
    static constexpr std::uint8_t kArmyUnknown = 63u;      // no army, or one past the 63 that have a bit

    /**
     * How a cell lies in the unit's rectangle of cells.
     */
    enum EMark : std::uint8_t
    {
      kFirstColumn = 1u << 0u,
      kFirstRow = 1u << 1u,
      kWraps = 1u << 2u, // the unit has cells past the grid's edge, which are cells of other rows
    };

    struct SUnit
    {
      std::uint32_t mPlace;
      std::uint16_t mKind; // its blueprint's ordinal
      std::uint8_t mArmy;
      std::uint8_t mMarks;
    };

    struct alignas(
      32
    ) SPlace
    {
      moho::math::AxisAlignedBox3f mBounds;
      CollisionShapeBase* mShape;
    };

    /**
     * The units past the grid's edge that a walk has met.
     */
    class CWrapped
    {
    public:
      /**
       * True the first time.
       */
      [[nodiscard]] bool Insert(
        const std::uint32_t place
      )
      {
        for (const std::uint32_t known : mPlaces) {
          if (known == place) {
            return false;
          }
        }
        mPlaces.push_back(place);
        return true;
      }

    private:
      std::vector<std::uint32_t> mPlaces;
    };

    [[nodiscard]] bool IsOn() const noexcept
    {
      return !mCells.empty();
    }

    /**
     * Starts with empty cells.
     */
    void Start(std::size_t cellCount);

    /**
     * Forgets everything; the units lose their places.
     */
    void Stop() noexcept;

    /**
     * Takes every unit out of the cells; they keep their places.
     */
    void ClearCells();

    /**
     * The unit as `Add` takes it, with a place of its own and its bounds, army and blueprint as they are now.
     */
    [[nodiscard]] SUnit Describe(CollisionShapeBase& shape);

    /**
     * Gives the unit's place back; it is in no cell any more.
     */
    void Forget(CollisionShapeBase& shape) noexcept;

    /**
     * Puts `unit` first in the cell.
     */
    void Add(int cell, const SUnit& unit);

    /**
     * Takes the unit at `place` out of the cell and returns the armies of the others, a bit each.
     */
    [[nodiscard]] std::uint64_t Remove(int cell, std::uint32_t place) noexcept;

    /**
     * Reads every unit's bounds, army and blueprint again.
     */
    void Refresh();

    void SetBounds(
      const CollisionShapeBase& shape,
      const moho::math::AxisAlignedBox3f& bounds
    ) noexcept
    {
      if (const std::uint32_t place = shape.Place(); place != kNoPlace) {
        mPlaces[place].mBounds = bounds;
      }
    }

    [[nodiscard]] const SPlace& PlaceOf(
      const SUnit& unit
    ) const noexcept
    {
      return mPlaces[unit.mPlace];
    }

    [[nodiscard]] bool HasUnits(
      const int cell
    ) const noexcept
    {
      return mCells[static_cast<std::size_t>(cell)].mCount != 0u;
    }

    void PrefetchCell(
      const int cell
    ) const noexcept
    {
      __builtin_prefetch(Units(mCells[static_cast<std::size_t>(cell)]));
    }

    /**
     * Calls `take` with each unit of the cell, in the order of its list.
     */
    template <class TTake>
    void Visit(
      const int cell,
      TTake&& take
    ) const
    {
      const SCell& units = mCells[static_cast<std::size_t>(cell)];
      const SUnit* const first = Units(units);
      for (std::uint32_t index = units.mCount; index != 0u; --index) {
        take(first[index - 1u]);
      }
    }

    /**
     * The same, without the units that the walk met in an earlier cell. `edge`: kFirstColumn when the cell lies in the
     * first column of the walked rectangle, kFirstRow when it lies in its first row.
     */
    template <class TTake>
    void VisitNew(
      const int cell,
      const std::uint8_t edge,
      CWrapped& wrapped,
      TTake&& take
    ) const
    {
      constexpr unsigned kFirst = kFirstColumn | kFirstRow;
      Visit(cell, [&](const SUnit& unit) {
        if ((unit.mMarks & kWraps) != 0u ? wrapped.Insert(unit.mPlace) : ((unit.mMarks | edge) & kFirst) == kFirst) {
          take(unit);
        }
      });
    }

  private:
    /**
     * A cell's row: blocks of four units from `mFirst` on, the unit that came last at the end.
     */
    struct SCell
    {
      std::uint32_t mFirst;
      std::uint32_t mCount : 24; // as many as there are places
      std::uint32_t mSize : 8;   // it has room for 4 << mSize units
    };
    struct alignas(
      32
    ) SBlock
    {
      SUnit mUnits[4];
    };

    [[nodiscard]] const SUnit* Units(
      const SCell& cell
    ) const noexcept
    {
      return mBlocks.data()[cell.mFirst].mUnits;
    }

    [[nodiscard]] std::uint32_t TakeRow(std::uint8_t size);
    void GiveRow(std::uint32_t first, std::uint8_t size);

    std::vector<SCell> mCells;
    std::vector<SBlock> mBlocks;
    std::vector<std::vector<std::uint32_t>> mFreeRows; // by size
    std::vector<SPlace> mPlaces;
    std::vector<std::uint32_t> mFreePlaces;
  };
} // namespace moho
#endif
