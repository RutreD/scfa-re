// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "moho/sim/SFootprint.h"
#include "scfa/core/containers/Rect2.h"

namespace moho
{
  class CHeightField;
  class COGrid;
  class STIMap;

  /**
   * Added in our engine implementation: which way of asking whether a footprint fits on a cell a table answers.
   */
  enum class EFitsAs : std::uint8_t
  {
    Place,  // `OCCUPY_FootprintFits` with `OC_ANY`
    Walker, // the same after `OCCUPY_MobileCheck`, which asks for the terrain around a footprint of one cell too
    Swimmer // as a walker that can't dive: `OC_SUB` is left out
  };

  /**
   * Added in our engine implementation (sim_FormationSlotTable, sim_MoveSearchTable): where on the map a footprint fits
   * (one of `EFitsAs` leaves it a layer), as bits, for the tiles of 32 by 32 cells that were asked for. A tile is
   * worked out when it is read, and again after its ground changed. Sim thread only.
   */
  class CFootprintFits
  {
  public:
    static constexpr std::int32_t kSide = 32;   // cells of a tile's side
    static constexpr std::int32_t kMargin = 64; // cells around the map that can be asked for; nothing fits there
    static constexpr std::int32_t kLongestSide = 31;

    /**
     * Reads `rows` rows of `count` cells (at most 64) from (`x`, `z`): bit n of a row is the cell `x` + n. False when
     * the table can't answer, or with `knownOnly` when a tile would have to be worked out.
     */
    [[nodiscard]] bool Read(
      const COGrid& grid,
      const SFootprint& footprint,
      std::int32_t x,
      std::int32_t z,
      std::uint32_t count,
      std::uint32_t rows,
      std::uint64_t* fits,
      bool knownOnly
    );

    /**
     * Structures came to or left `cells`: forgets the tiles with a place that touches them.
     */
    void Forget(const scfa::Rect2i& cells);

    /**
     * `field`, which had the revision `before`, got other heights at the corners `corners` and nowhere else: forgets
     * the tiles they touch, so that not every tile is lost to the new revision.
     */
    void ForgetHeights(const CHeightField& field, std::uint64_t before, const scfa::Rect2i& corners);

    /**
     * The same for `map`, which got other terrain types on `cells`.
     */
    void ForgetTypes(const STIMap& map, std::uint32_t before, const scfa::Rect2i& cells);

    void ForgetAll() noexcept;

    /**
     * How many tiles were worked out since the start.
     */
    [[nodiscard]] std::uint64_t Filled() const noexcept
    {
      return mFilled;
    }

    using Tile = std::array<std::uint32_t, kSide>;

    /**
     * Added in our engine implementation (sim_MoveSearchTable): asks for one cell after the other, which mostly lie in
     * the same tile. A tile that few asked for since its ground changed isn't worked out.
     */
    class CAsker
    {
    public:
      CAsker(CFootprintFits& table, const COGrid& grid, const SFootprint& footprint, EFitsAs as);

      /**
       * 1 when the footprint fits on the cell, 0 when it doesn't, -1 when the table can't tell.
       */
      [[nodiscard]] int Ask(
        const std::int32_t x,
        const std::int32_t z
      )
      {
        const auto fromX = static_cast<std::uint32_t>(x + kMargin);
        const auto fromZ = static_cast<std::uint32_t>(z + kMargin);
        if (fromX >= mEndX || fromZ >= mEndZ) {
          return -1;
        }
        const std::uint32_t place = fromZ / kTile * mTilesX + fromX / kTile;
        if (place != mPlace) {
          mPlace = place;
          mTile = mTable.TileOf(mShape, place, mGrid);
        }
        return mTile != nullptr ? static_cast<int>(((*mTile)[fromZ % kTile] >> (fromX % kTile)) & 1u) : -1;
      }

      /**
       * Whether the footprint surely fits on no cell of `cells`: none of their tiles has a place for it. False when the
       * table doesn't know all of them yet.
       */
      [[nodiscard]] bool NoneIn(const scfa::Rect2i& cells);

    private:
      static constexpr auto kTile = static_cast<std::uint32_t>(kSide);

      CFootprintFits& mTable;
      const COGrid& mGrid;
      const Tile* mTile = nullptr;
      std::size_t mShape = 0u;
      std::uint32_t mPlace = ~std::uint32_t{0u};
      std::uint32_t mTilesX = 0u;
      std::uint32_t mEndX = 0u; // 0: the table can't answer for this map or footprint
      std::uint32_t mEndZ = 0u;
    };

  private:
    struct SShape
    {
      SFootprint footprint;
      EFitsAs as;
      // By place: 0, or one more than the index in mTiles, with kEmpty when the footprint fits nowhere in it, or with
      // kAsked how many askers wanted it.
      std::vector<std::uint32_t> tiles;
    };
    static constexpr std::uint32_t kAsked = 0x80000000u;
    static constexpr std::uint32_t kEmpty = 0x40000000u;
    static constexpr std::uint32_t kAsksToFill = 8u;

    /**
     * What the tiles were worked out from, but for the structures.
     */
    struct SGround
    {
      const CHeightField* field = nullptr;
      std::uint64_t heights = 0u;
      std::uint32_t types = 0u;
      std::int32_t width = 0;
      std::int32_t height = 0;
      float water = 0.0f;

      [[nodiscard]] bool operator==(const SGround&) const = default;
    };

    /**
     * Whether the table can answer for this map and footprint; forgets all tiles when they are of another ground.
     */
    [[nodiscard]] bool Prepare(const COGrid& grid, const SFootprint& footprint);
    /**
     * The index in mShapes, a new one for a footprint that wasn't asked for yet.
     */
    [[nodiscard]] std::size_t ShapeOf(const SFootprint& footprint, EFitsAs as);
    [[nodiscard]] const Tile* TileOf(std::size_t shape, std::uint32_t place, const COGrid& grid);
    /**
     * Works the tile of `place` out and returns what `tiles` holds for it from now on.
     */
    std::uint32_t Fill(SShape& shape, std::size_t place, const COGrid& grid);

    SGround mGround;
    std::int32_t mTilesX = 0;
    std::int32_t mTilesZ = 0;
    std::vector<SShape> mShapes;
    std::size_t mLastShape = 0u;
    std::vector<Tile> mTiles;
    std::vector<std::uint32_t> mFree;
    std::uint64_t mFilled = 0u;
  };

  /**
   * Added in our engine implementation: the cells of a tile of `CFootprintFits` from (`x`, `z`) on which `footprint`
   * fits, asked as `as`. For maps without water bodies and sides of 1 to 31 cells.
   */
  void OCCUPY_FitCells(
    const SFootprint& footprint,
    EFitsAs as,
    const COGrid& grid,
    std::int32_t x,
    std::int32_t z,
    std::array<std::uint32_t, CFootprintFits::kSide>& fits
  );
} // namespace moho
