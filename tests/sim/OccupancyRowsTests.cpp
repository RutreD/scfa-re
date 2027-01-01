// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which cells of a path cluster a footprint can stand on, read a row at a time (sim_PathOccupancyRows): the same as
// asked cell by cell, on any ground, water, terrain type, occupation and footprint, also over the map's edge.
// And where a footprint fits, kept in tiles for the units that look for a free place in their formation
// (sim_FormationSlotTable): the same as asked place by place, whatever changes the ground in between.

#include "scfa/core/reflection/Reflection.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/FormationSlotSearch.h"
#include "moho/path/PathTables.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/FootprintFits.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"
#include "moho/sim/PassableCells.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "scfa/core/algorithms/Cluster.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "LoneUnit.h"
#include "NoRules.h"

namespace
{
  constexpr int kCells = 64;

  struct RowsAsCells : ::testing::Test
  {
    RowsAsCells()
    {
      mSim->mMapData = &mMap;
      mSim->mPathTables = reinterpret_cast<moho::PathTables*>(mPathTables->bytes); // of no map size
      mGrid = std::make_unique<moho::COGrid>(mSim);
    }

    ~RowsAsCells() override
    {
      moho::sim_PathOccupancyRows = true;
    }

    [[nodiscard]] int Pick(
      const int from,
      const int below
    )
    {
      return std::uniform_int_distribution<int>(from, below - 1)(mRandom);
    }

    /**
     * Another ground of `roughness` words, with water, blocking types and structures.
     */
    void NewGround(
      const int roughness
    )
    {
      moho::CHeightField& field = *mMap.mHeightField;
      const int base = Pick(0, 3) == 0 ? 65535 - 2 * roughness : Pick(0, 4000);
      for (int at = 0; at < field.width * field.height; ++at) {
        field.data[at] = static_cast<std::uint16_t>(std::max(0, base + Pick(0, roughness + 1)));
      }
      for (int at = 0; at < mMap.mTerrainType.width * mMap.mTerrainType.height; ++at) {
        mMap.mTerrainType.data[at] = static_cast<std::uint8_t>(Pick(0, 40) == 0 ? 7 : 1);
      }
      mMap.mBlocking[7] = Pick(0, 2) != 0 ? 1u : 0u;
      mMap.mWaterEnabled = Pick(0, 3) != 0 ? 1u : 0u;
      mMap.mWaterElevation = static_cast<float>(base + Pick(-roughness, 2 * roughness + 1)) / 128.0f;
      for (scfa::BitArray2D* const structures : {&mGrid->terrainOccupation, &mGrid->waterOccupation}) {
        structures->FillRect(0, 0, kCells, kCells, false);
        for (int i = 0; i < 12; ++i) {
          structures->FillRect(Pick(0, kCells), Pick(0, kCells), Pick(1, 6), Pick(1, 6), true);
        }
      }
    }

    /**
     * A footprint whose limits lie where this ground has words, so that equality is met as well.
     */
    [[nodiscard]] moho::SNamedFootprint NewFootprint(
      const int roughness
    )
    {
      moho::SNamedFootprint footprint;
      footprint.mSizeX = static_cast<std::uint8_t>(Pick(1, 12));
      footprint.mSizeZ = static_cast<std::uint8_t>(Pick(1, 12));
      footprint.mOccupancyCaps = static_cast<moho::EOccupancyCaps>(Pick(1, 16));
      footprint.mFlags = Pick(0, 4) == 0 ? moho::EFootprintFlags::FPFLAG_IgnoreStructures : moho::EFootprintFlags{};
      footprint.mMaxSlope = Pick(0, 5) == 0 ? 0.0f : static_cast<float>(Pick(0, roughness + 1)) / 128.0f;
      footprint.mMinWaterDepth = static_cast<float>(Pick(-roughness, roughness + 1)) / 128.0f;
      footprint.mMaxWaterDepth = static_cast<float>(Pick(-roughness, roughness + 1)) / 128.0f;
      return footprint;
    }

    std::mt19937 mRandom{7u};
    [[nodiscard]] bool FitsOn(
      const moho::SFootprint& footprint,
      const int x,
      const int z
    ) const
    {
      const moho::SOCellPos cell{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
      return std::to_underlying(moho::OCCUPY_FootprintFits(*mGrid, cell, footprint, moho::EOccupancyCaps::OC_ANY)) !=
        0u;
    }

    /**
     * What a unit that moves asks of a cell.
     */
    [[nodiscard]] bool WalksOn(
      const moho::SFootprint& footprint,
      const bool dives,
      const int x,
      const int z
    ) const
    {
      const moho::SOCellPos cell{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
      const auto left = std::to_underlying(moho::OCCUPY_MobileCheck(footprint, mMap, cell)) &
        ~(dives ? 0u : static_cast<unsigned>(std::to_underlying(moho::EOccupancyCaps::OC_SUB)));
      return std::to_underlying(
               moho::OCCUPY_FootprintFits(*mGrid, cell, footprint, static_cast<moho::EOccupancyCaps>(left))
             ) != 0u;
    }

    [[nodiscard]] bool FitsAs(
      const moho::EFitsAs as,
      const moho::SFootprint& footprint,
      const int x,
      const int z
    ) const
    {
      return as == moho::EFitsAs::Place ? FitsOn(footprint, x, z)
                                        : WalksOn(footprint, as == moho::EFitsAs::Walker, x, z);
    }

    /**
     * Changes the ground the way the game does: a structure comes or goes, a rectangle is flattened, a terrain type.
     */
    void ChangeGround()
    {
      const int x = Pick(-3, kCells);
      const int z = Pick(-3, kCells);
      const scfa::Rect2i rect{x, z, x + Pick(1, 9), z + Pick(1, 9)};
      const auto caps = Pick(0, 2) != 0 ? moho::EOccupancyCaps::OC_LAND : moho::EOccupancyCaps::OC_WATER;
      switch (Pick(0, 4)) {
      case 0:
        mGrid->ExecuteOccupy(caps, rect);
        break;
      case 1:
        mGrid->ReleaseOccupy(caps, rect);
        break;
      case 2: {
        const float elevation = static_cast<float>(mMap.mHeightField->data[Pick(0, 4000)]) / 128.0f;
        Flatten(scfa::Rect2i{std::max(x, 0), std::max(z, 0), std::max(x, 0) + 5, std::max(z, 0) + 5}, elevation);
        break;
      }
      default:
        NewType(std::max(x, 0), std::max(z, 0), Pick(0, 2) != 0 ? 7 : 1);
      }
    }

    /**
     * Writes heights, and mostly tells the table where, as the game does.
     */
    void Flatten(
      const scfa::Rect2i& rect,
      const float elevation
    )
    {
      const moho::CHeightField& field = *mMap.mHeightField;
      const std::uint64_t before = moho::HeightFieldRevision(&field);
      mMap.mHeightField->SetElevationRect(rect, &elevation);
      if (Pick(0, 4) != 0) {
        mGrid->mFootprintFits.ForgetHeights(field, before, rect);
      }
    }

    void NewType(
      const int x,
      const int z,
      const int type
    )
    {
      const std::uint32_t before = mMap.mTerrainTypeRevision;
      mMap.SetTerrainType(
        static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z), static_cast<std::uint8_t>(type)
      );
      if (Pick(0, 4) != 0) {
        mGrid->mFootprintFits.ForgetTypes(mMap, before, scfa::Rect2i{x, z, x + 1, z + 1});
      }
    }

    struct PathTablesStorage
    {
      alignas(moho::PathTables) std::byte bytes[sizeof(moho::PathTables)]{};
    };
    std::unique_ptr<PathTablesStorage> mPathTables = std::make_unique<PathTablesStorage>();
    std::unique_ptr<scfa::tests::SimStorage> mSimStorage = std::make_unique<scfa::tests::SimStorage>();
    moho::Sim* mSim = reinterpret_cast<moho::Sim*>(mSimStorage->bytes);
    moho::STIMap mMap{static_cast<std::uint32_t>(kCells), static_cast<std::uint32_t>(kCells)};
    std::unique_ptr<moho::COGrid> mGrid;
  };

  TEST_F(
    RowsAsCells,
    AnyGroundAndFootprint
  )
  {
    std::size_t open = 0;
    std::size_t closed = 0;
    for (int round = 0; round < 400; ++round) {
      const int roughness = std::array{0, 3, 60, 900}[static_cast<std::size_t>(round) % 4u];
      NewGround(roughness);
      for (int shape = 0; shape < 6; ++shape) {
        moho::SNamedFootprint footprint = NewFootprint(roughness);
        for (int place = 0; place < 12; ++place) {
          // Mostly the clusters the path tables read, and some over an edge of the map.
          const int x = Pick(0, 4) != 0 ? 8 * Pick(0, kCells / 8) : Pick(-12, kCells + 4);
          const int z = Pick(0, 4) != 0 ? 8 * Pick(0, kCells / 8) : Pick(-12, kCells + 4);
          scfa::HaStar::OccupationData cells{};
          scfa::HaStar::OccupationData rows{};
          moho::sim_PathOccupancyRows = false;
          moho::PATH_ReadOccupancy(*mGrid, footprint, x, z, cells);
          moho::sim_PathOccupancyRows = true;
          moho::PATH_ReadOccupancy(*mGrid, footprint, x, z, rows);
          for (std::size_t row = 0; row < 9u; ++row) {
            ASSERT_EQ(rows.mRows[row], cells.mRows[row])
              << "round " << round << " shape " << shape << " at " << x << "," << z << " row " << row;
            (cells.mRows[row] != 0u ? open : closed) += 1u;
          }
        }
      }
    }
    // Neither answer may be the only one seen.
    EXPECT_GT(open, 10000u);
    EXPECT_GT(closed, 10000u);
  }

  using FitsInTiles = RowsAsCells;

  TEST_F(
    FitsInTiles,
    ATileIsWhatEachCellSays
  )
  {
    constexpr std::array kWays{moho::EFitsAs::Place, moho::EFitsAs::Walker, moho::EFitsAs::Swimmer};
    std::size_t open = 0;
    std::size_t closed = 0;
    std::array<std::size_t, 3> apart{}; // cells on which a way of asking answers otherwise than `Place`
    for (int round = 0; round < 240; ++round) {
      const int roughness = std::array{0, 3, 60, 900}[static_cast<std::size_t>(round) % 4u];
      NewGround(roughness);
      for (int shape = 0; shape < 6; ++shape) {
        moho::SFootprint footprint = NewFootprint(roughness);
        if (shape == 0) {
          footprint.mSizeX = footprint.mSizeZ = 1u;
        } else if (shape == 1) {
          footprint.mSizeX = static_cast<std::uint8_t>(Pick(1, 32));
          footprint.mSizeZ = static_cast<std::uint8_t>(Pick(1, 32));
        } else if (shape < 4) {
          footprint.mSizeX = static_cast<std::uint8_t>(Pick(1, 4)); // as most units have
          footprint.mSizeZ = static_cast<std::uint8_t>(Pick(1, 4));
        }
        if (Pick(0, 12) == 0) {
          footprint.mOccupancyCaps = moho::EOccupancyCaps::OC_AIR;
        }
        const int x = Pick(-40, kCells + 20);
        const int z = Pick(-40, kCells + 20);
        for (std::size_t way = 0u; way < kWays.size(); ++way) {
          std::array<std::uint32_t, moho::CFootprintFits::kSide> tile;
          moho::OCCUPY_FitCells(footprint, kWays[way], *mGrid, x, z, tile);
          for (int row = 0; row < moho::CFootprintFits::kSide; ++row) {
            for (int column = 0; column < moho::CFootprintFits::kSide; ++column) {
              const bool fits = FitsAs(kWays[way], footprint, x + column, z + row);
              ASSERT_EQ((tile[static_cast<std::size_t>(row)] >> column) & 1u, fits ? 1u : 0u)
                << "round " << round << " shape " << shape << " way " << way << " at " << x + column << "," << z + row;
              (fits ? open : closed) += 1u;
              apart[way] += fits != FitsOn(footprint, x + column, z + row) ? 1u : 0u;
            }
          }
        }
      }
    }
    EXPECT_GT(open, 100000u);
    EXPECT_GT(closed, 100000u);
    EXPECT_GT(apart[1], 100u);
    EXPECT_GT(apart[2], 1000u);
  }

  TEST_F(
    FitsInTiles,
    AnAskedCellIsWhatTheGroundSays
  )
  {
    std::size_t known = 0;
    std::size_t unknown = 0;
    std::array<std::size_t, 2> answers{};
    std::size_t none = 0;
    for (int round = 0; round < 30; ++round) {
      const int roughness = std::array{0, 3, 60}[static_cast<std::size_t>(round) % 3u];
      NewGround(roughness);
      mGrid->mFootprintFits.ForgetAll();
      std::array<moho::SFootprint, 4> shapes{
        NewFootprint(roughness), NewFootprint(roughness), NewFootprint(roughness), NewFootprint(roughness)
      };
      for (moho::SFootprint& shape : shapes) {
        shape.mSizeX = static_cast<std::uint8_t>(Pick(1, 4));
        shape.mSizeZ = static_cast<std::uint8_t>(Pick(1, 4));
      }
      shapes[0].mSizeX = shapes[0].mSizeZ = 1u;
      shapes[1].mSizeX = shapes[1].mSizeZ = 1u;
      for (int look = 0; look < 2000; ++look) {
        if (Pick(0, 400) == 0) {
          ChangeGround();
        }
        const auto as = std::array{
          moho::EFitsAs::Place, moho::EFitsAs::Walker, moho::EFitsAs::Swimmer
        }[static_cast<std::size_t>(Pick(0, 3))];
        const moho::SFootprint& footprint = shapes[static_cast<std::size_t>(Pick(0, 4))];
        moho::CFootprintFits::CAsker asker(mGrid->mFootprintFits, *mGrid, footprint, as);
        const int fromX = Pick(-100, kCells + 70);
        const int fromZ = Pick(-100, kCells + 70);
        const scfa::Rect2i around{fromX, fromZ, fromX + Pick(0, 80), fromZ + Pick(0, 80)};
        if (asker.NoneIn(around)) {
          ++none;
          for (int cellZ = around.z0; cellZ < around.z1; ++cellZ) {
            for (int cellX = around.x0; cellX < around.x1; ++cellX) {
              ASSERT_FALSE(FitsAs(as, footprint, cellX, cellZ)) << "round " << round << " look " << look;
            }
          }
        }
        int x = Pick(-70, kCells + 70);
        int z = Pick(-70, kCells + 70);
        for (int cell = 0; cell < 40; ++cell, x += Pick(-1, 2), z += Pick(-1, 2)) {
          const int told = asker.Ask(x, z);
          if (told < 0) {
            ++unknown;
            continue;
          }
          const int fits = FitsAs(as, footprint, x, z) ? 1 : 0;
          ASSERT_EQ(told, fits) << "round " << round << " look " << look << " at " << x << "," << z;
          ++known;
          ++answers[static_cast<std::size_t>(fits)];
        }
      }
    }
    EXPECT_GT(known, 100000u);
    EXPECT_GT(unknown, 1000u);
    EXPECT_GT(none, 100u);
    EXPECT_GT(answers[0], 1000u);
    EXPECT_GT(answers[1], 1000u);
  }

  TEST_F(
    FitsInTiles,
    ATileFewAskForIsNotWorkedOut
  )
  {
    NewGround(3);
    moho::CFootprintFits& table = mGrid->mFootprintFits;
    table.ForgetAll();
    const moho::SFootprint footprint = NewFootprint(3);
    const auto asksUntilTold = [&] {
      int asks = 1;
      while (moho::CFootprintFits::CAsker(table, *mGrid, footprint, moho::EFitsAs::Walker).Ask(5, 5) < 0 &&
             asks < 100) {
        ++asks;
      }
      return asks;
    };
    const std::uint64_t before = table.Filled();
    const int first = asksUntilTold();
    EXPECT_GT(first, 1);
    EXPECT_LT(first, 100);
    EXPECT_EQ(table.Filled(), before + 1u);
    EXPECT_EQ(asksUntilTold(), 1);

    // The count starts again after the ground changed.
    table.Forget(scfa::Rect2i{5, 5, 6, 6});
    EXPECT_EQ(asksUntilTold(), first);

    // A write the table was told of leaves the tiles elsewhere; one it only sees by the revision leaves none.
    (void)asksUntilTold();
    const float elevation = 20.0f;
    const moho::CHeightField& field = *mMap.mHeightField;
    const std::uint64_t heights = moho::HeightFieldRevision(&field);
    mMap.mHeightField->SetElevationRect(scfa::Rect2i{50, 50, 52, 52}, &elevation);
    table.ForgetHeights(field, heights, scfa::Rect2i{50, 50, 52, 52});
    EXPECT_EQ(asksUntilTold(), 1);
    const std::uint32_t types = mMap.mTerrainTypeRevision;
    mMap.SetTerrainType(50u, 50u, 7u);
    table.ForgetTypes(mMap, types, scfa::Rect2i{50, 50, 51, 51});
    EXPECT_EQ(asksUntilTold(), 1);
    mMap.mHeightField->SetElevationRect(scfa::Rect2i{50, 50, 52, 52}, &elevation);
    EXPECT_EQ(asksUntilTold(), first);
    mMap.SetTerrainType(50u, 50u, 1u);
    EXPECT_EQ(asksUntilTold(), first);

    // One look counts once for all its cells of a tile, and Read works a tile out at once.
    moho::CFootprintFits::CAsker asker(table, *mGrid, footprint, moho::EFitsAs::Walker);
    for (int x = -30; x < 0; ++x) {
      EXPECT_EQ(asker.Ask(x, 40), -1);
    }
    EXPECT_EQ(asker.Ask(-65, 0), -1);
    EXPECT_EQ(asker.Ask(0, kCells + 64), -1);
  }

  TEST_F(
    FitsInTiles,
    ATileFollowsItsGround
  )
  {
    std::size_t known = 0;
    for (int round = 0; round < 40; ++round) {
      const int roughness = std::array{3, 60}[static_cast<std::size_t>(round) % 2u];
      NewGround(roughness);
      mGrid->mFootprintFits.ForgetAll();
      const std::array<moho::SFootprint, 3> shapes{
        NewFootprint(roughness), NewFootprint(roughness), NewFootprint(roughness)
      };
      for (int step = 0; step < 60; ++step) {
        if (Pick(0, 3) == 0) {
          ChangeGround();
        }
        const moho::SFootprint& footprint = shapes[static_cast<std::size_t>(Pick(0, 3))];
        const int widest = Pick(0, 2) == 0 ? 9 : 65; // the small ones often lie in tiles that were read before
        const auto count = static_cast<std::uint32_t>(Pick(1, widest));
        const auto rows = static_cast<std::uint32_t>(Pick(1, widest));
        const int x = Pick(-64, kCells + 64 - static_cast<int>(count) + 1);
        const int z = Pick(-64, kCells + 64 - static_cast<int>(rows) + 1);
        std::array<std::uint64_t, 64> fits;
        moho::CFootprintFits& table = mGrid->mFootprintFits;
        if (table.Read(*mGrid, footprint, x, z, count, rows, fits.data(), true)) {
          ++known;
        } else {
          ASSERT_TRUE(table.Read(*mGrid, footprint, x, z, count, rows, fits.data(), false));
        }
        for (std::uint32_t row = 0u; row < rows; ++row) {
          std::uint64_t tested = 0u;
          for (std::uint32_t column = 0u; column < count; ++column) {
            tested |= FitsOn(footprint, x + static_cast<int>(column), z + static_cast<int>(row))
              ? std::uint64_t{1u} << column
              : std::uint64_t{0u};
          }
          ASSERT_EQ(fits[row], tested) << "round " << round << " step " << step << " from " << x << "," << z << " row "
                                       << row;
        }
      }
    }
    EXPECT_GT(known, 100u); // or the tiles are never kept
  }

  TEST_F(
    FitsInTiles,
    APlaceToMoveToIsTheSameWithTheTable
  )
  {
    scfa::tests::NoRules rules;
    mSim->mRules = &rules;
    mSim->mOGrid = mGrid.get();
    mMap.mPlayableRect = scfa::Rect2i{6, 2, kCells - 3, kCells};
    moho::RUnitBlueprint blueprint{nullptr, moho::RResId{}};
    const std::unique_ptr<moho::Unit> unit = scfa::tests::LoneUnit();
    unit->SimulationRef = mSim;
    unit->BluePrint = &blueprint;
    std::array<int, 3> ends{}; // nowhere, where it wanted to go, elsewhere
    for (int round = 0; round < 90; ++round) {
      const int roughness = std::array{0, 60, 900}[static_cast<std::size_t>(round) % 3u];
      NewGround(roughness);
      static_cast<moho::SFootprint&>(blueprint.mFootprint) = NewFootprint(roughness);
      blueprint.mFootprint.mSizeX = static_cast<std::uint8_t>(Pick(1, 5));
      blueprint.mFootprint.mSizeZ = static_cast<std::uint8_t>(Pick(1, 5));
      blueprint.Air.CanFly = Pick(0, 3) == 0;
      if (Pick(0, 4) == 0) {
        // Open in one corner only, which a search from afar reaches with its last rings or not at all.
        mGrid->terrainOccupation.FillRect(0, 0, kCells, kCells, true);
        mGrid->waterOccupation.FillRect(0, 0, kCells, kCells, true);
        mGrid->terrainOccupation.FillRect(0, 0, 9, 9, false);
        mGrid->waterOccupation.FillRect(0, 0, 9, 9, false);
        mGrid->mFootprintFits.ForgetAll();
      }
      // Cells that others reserved, and the unit's own, some of them twice.
      mGrid->mOccupation.FillRect(0, 0, kCells, kCells, false);
      for (int i = 0; i < 10; ++i) {
        mGrid->mOccupation.FillRect(Pick(0, kCells), Pick(0, kCells), Pick(1, 9), Pick(1, 9), true);
      }
      const int ownX = Pick(0, kCells - 4);
      const int ownZ = Pick(0, kCells - 4);
      unit->mReservedOgridRect =
        Pick(0, 3) == 0 ? scfa::Rect2i{} : scfa::Rect2i{ownX, ownZ, ownX + Pick(1, 5), ownZ + Pick(1, 5)};
      unit->mVarDat.mLayerMask = Pick(0, 2) == 0 ? moho::LAYER_Water : moho::LAYER_Land;
      const auto reserved = [&] {
        const scfa::BitArray2D& bits = mGrid->mOccupation;
        return std::vector<std::int32_t>(bits.ptr, bits.ptr + bits.size);
      };
      mGrid->OccupyRect(unit->mReservedOgridRect);
      const std::vector<std::int32_t> start = reserved();
      for (int search = 0; search < 60; ++search) {
        if (Pick(0, 20) == 0) {
          ChangeGround();
        }
        const int flags = Pick(0, 3) == 0 ? Pick(1, 5) : 0;
        const bool wholeMap = Pick(0, 2) != 0;
        // Often where the unit stands, whose reserved cells don't count for itself.
        const bool whereItIs = Pick(0, 4) == 0;
        const float atX = static_cast<float>(whereItIs ? 2 * ownX + Pick(0, 8) : Pick(-8, 2 * kCells + 8)) * 0.5f;
        const float atZ = static_cast<float>(whereItIs ? 2 * ownZ + Pick(0, 8) : Pick(-8, 2 * kCells + 8)) * 0.5f;
        const scfa::Rect2f skirt =
          Pick(0, 2) == 0 ? scfa::Rect2f{} : scfa::Rect2f{atX - 2.0f, atZ - 2.0f, atX + 2.0f, atZ + 2.0f};
        // Without the table, then with it; each also leaves the reserved cells in the same state.
        std::array<moho::math::Vector3f, 2> places;
        std::array<bool, 2> found{};
        std::array<std::vector<std::int32_t>, 2> after;
        for (const std::size_t withTable : {0u, 1u}) {
          std::copy(start.begin(), start.end(), mGrid->mOccupation.ptr);
          places[withTable] = moho::math::Vector3f{atX, 5.0f, atZ};
          scfa::Rect2f around = skirt;
          moho::gMoveSearchCells.mOn = withTable != 0u;
          found[withTable] = unit->PrepareMove(flags, &places[withTable], &around, wholeMap);
          after[withTable] = reserved();
        }
        ASSERT_EQ(found[0], found[1]) << "round " << round << " search " << search;
        ASSERT_EQ(places[0].x, places[1].x) << "round " << round << " search " << search;
        ASSERT_EQ(places[0].y, places[1].y) << "round " << round << " search " << search;
        ASSERT_EQ(places[0].z, places[1].z) << "round " << round << " search " << search;
        ASSERT_EQ(after[0], after[1]) << "round " << round << " search " << search;
        ++ends[!found[0] ? 0u : places[0].x == atX && places[0].z == atZ ? 1u : 2u];
      }
    }
    for (const int times : ends) {
      EXPECT_GT(times, 300);
    }
    unit->mReservedOgridRect = scfa::Rect2i{};
    unit->SimulationRef = nullptr;
    unit->BluePrint = nullptr;
    mSim->mRules = nullptr;
    mSim->mOGrid = nullptr;
  }

  /**
   * A land unit on even ground that is closed by structures wherever `Open` wasn't called, for its searches of a place.
   */
  struct PlaceSearch : RowsAsCells
  {
    PlaceSearch()
    {
      moho::CHeightField& field = *mMap.mHeightField;
      std::fill_n(field.data, field.width * field.height, std::uint16_t{2560});
      std::fill_n(mMap.mTerrainType.data, mMap.mTerrainType.width * mMap.mTerrainType.height, std::uint8_t{1});
      mSim->mRules = &mRules;
      mSim->mOGrid = mGrid.get();
      mUnit->SimulationRef = mSim;
      mUnit->BluePrint = &mBlueprint;
      mUnit->mVarDat.mLayerMask = moho::LAYER_Land;
      mBlueprint.mFootprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND;
      mBlueprint.mFootprint.mMaxSlope = 0.5f;
    }

    ~PlaceSearch() override
    {
      moho::gMoveSearchCells.mOn = true;
      mUnit->mReservedOgridRect = scfa::Rect2i{};
      mUnit->SimulationRef = nullptr;
      mUnit->BluePrint = nullptr;
      mSim->mRules = nullptr;
      mSim->mOGrid = nullptr;
    }

    /**
     * Closes the map and forgets every tile, for a unit of `side` cells.
     */
    void Close(
      const int side
    )
    {
      mSide = side;
      mBlueprint.mFootprint.mSizeX = mBlueprint.mFootprint.mSizeZ = static_cast<std::uint8_t>(side);
      mGrid->terrainOccupation.FillRect(0, 0, kCells, kCells, true);
      mGrid->mOccupation.FillRect(0, 0, kCells, kCells, false);
      mUnit->mReservedOgridRect = scfa::Rect2i{};
      mGrid->mFootprintFits.ForgetAll();
    }

    /**
     * Room for the unit on one cell only.
     */
    void Open(
      const int x,
      const int z
    )
    {
      mGrid->terrainOccupation.FillRect(x, z, mSide, mSide, false);
      mGrid->mFootprintFits.ForgetAll();
    }

    /**
     * Whether the table knows that there is no place up to `reach` cells from the cell.
     */
    [[nodiscard]] bool KnowsNone(
      const int x,
      const int z,
      const int reach
    )
    {
      moho::CFootprintFits::CAsker asker(mGrid->mFootprintFits, *mGrid, mBlueprint.mFootprint, moho::EFitsAs::Walker);
      return asker.NoneIn(scfa::Rect2i{x - reach, z - reach, x + reach + 1, z + reach + 1});
    }

    /**
     * Works out all tiles of the map and those around it.
     */
    void KnowAll()
    {
      moho::CFootprintFits::CAsker asker(mGrid->mFootprintFits, *mGrid, mBlueprint.mFootprint, moho::EFitsAs::Walker);
      for (int z = -64; z < kCells + 64; z += 32) {
        for (int x = -64; x < kCells + 64; x += 32) {
          for (int ask = 0; ask < 8; ++ask) { // a tile is worked out for the eighth look that asks
            moho::CFootprintFits::CAsker look(
              mGrid->mFootprintFits, *mGrid, mBlueprint.mFootprint, moho::EFitsAs::Walker
            );
            static_cast<void>(look.Ask(x, z));
          }
          ASSERT_NE(asker.Ask(x, z), -1) << "tile at " << x << "," << z;
        }
      }
    }

    /**
     * Searches from the cell. The cell of the place, or -1000,-1000 without one.
     */
    [[nodiscard]] std::array<int, 2> Search(
      const int x,
      const int z,
      const int step
    )
    {
      const float half = static_cast<float>(mSide) * 0.5f;
      moho::math::Vector3f place{static_cast<float>(x) + half, 0.0f, static_cast<float>(z) + half};
      scfa::Rect2f noSkirt{};
      if (!mUnit->PrepareMove(step, &place, &noSkirt, true)) {
        return kNowhere;
      }
      return {static_cast<int>(place.x - half), static_cast<int>(place.z - half)};
    }

    [[nodiscard]] std::vector<std::int32_t> Reserved() const
    {
      const scfa::BitArray2D& bits = mGrid->mOccupation;
      return std::vector<std::int32_t>(bits.ptr, bits.ptr + bits.size);
    }

    static constexpr std::array<int, 2> kNowhere{-1000, -1000};
    scfa::tests::NoRules mRules;
    moho::RUnitBlueprint mBlueprint{nullptr, moho::RResId{}};
    std::unique_ptr<moho::Unit> mUnit = scfa::tests::LoneUnit();
    int mSide = 1;
  };

  TEST_F(
    PlaceSearch,
    ThePlaceOnTheLastRingIsFound
  )
  {
    // The place is in a tile that the 15th ring reaches first, and all tiles are known: a table that is asked about 14
    // rings says that there is none.
    constexpr int kRings = 15;
    for (const int side : {1, 2, 3}) {
      for (const int flags : {1, 2, 3, 0}) {
        const int step = flags != 0 ? flags : 2 * side;
        for (const int ahead : {1, -1}) {
          for (const int across : {-kRings, -4, 0, kRings}) {
            for (const bool alongX : {true, false}) {
              const std::array<int, 2> place{ahead > 0 ? 32 : 31, 32};
              const std::array<int, 2> from{place[0] - ahead * kRings * step, place[1] - across * step};
              const std::array<int, 2> beyond{from[0] - ahead * step, from[1]};
              const auto cell = [&](const std::array<int, 2>& at) {
                return alongX ? at : std::array<int, 2>{at[1], at[0]};
              };
              const auto [x, z] = cell(from);
              const auto [farX, farZ] = cell(beyond);
              SCOPED_TRACE(::testing::Message() << "side " << side << " step " << flags << " from " << x << "," << z);
              Close(side);
              Open(cell(place)[0], cell(place)[1]);
              ASSERT_NO_FATAL_FAILURE(KnowAll());
              ASSERT_TRUE(KnowsNone(x, z, (kRings - 1) * step));
              ASSERT_FALSE(KnowsNone(x, z, kRings * step));
              for (const bool withTable : {false, true}) {
                moho::gMoveSearchCells.mOn = withTable;
                EXPECT_EQ(Search(x, z, flags), cell(place)) << "with the table: " << withTable;
                EXPECT_EQ(Search(farX, farZ, flags), kNowhere) << "with the table: " << withTable;
              }
            }
          }
        }
      }
    }
  }

  TEST_F(
    PlaceSearch,
    TheOwnReservedCellsAreFreeAndComeBack
  )
  {
    constexpr int kX = 20;
    constexpr int kZ = 40;
    for (const int side : {1, 2, 4}) {
      for (const bool known : {false, true}) {
        for (const bool withTable : {false, true}) {
          SCOPED_TRACE(
            ::testing::Message() << "side " << side << " known " << known << " with the table " << withTable
          );
          moho::gMoveSearchCells.mOn = withTable;
          const std::array<int, 2> place{kX, kZ};
          const auto expect = [&](const int x, const int z, const std::array<int, 2>& found, const char* const what) {
            const std::vector<std::int32_t> before = Reserved();
            EXPECT_EQ(Search(x, z, 1), found) << what;
            EXPECT_EQ(Reserved(), before) << what;
          };

          // The one place there is, reserved by the unit itself.
          Close(side);
          Open(kX, kZ);
          if (known) {
            ASSERT_NO_FATAL_FAILURE(KnowAll());
          }
          mUnit->mReservedOgridRect = scfa::Rect2i{kX, kZ, kX + side, kZ + side};
          mGrid->OccupyRect(mUnit->mReservedOgridRect);
          ASSERT_TRUE(mGrid->IsRectOccupied(mUnit->mReservedOgridRect));
          expect(kX, kZ, place, "it stands there");
          expect(kX + 9, kZ - 5, place, "nine rings away");
          expect(kX + 15, kZ, place, "on the last ring");
          expect(kX + 16, kZ, kNowhere, "out of reach");

          // Another unit holds a part of it, a cell the own reservation doesn't cover.
          const scfa::Rect2i other{kX, kZ, kX + 1, kZ + 1};
          mGrid->VacateRect(mUnit->mReservedOgridRect);
          mUnit->mReservedOgridRect = scfa::Rect2i{kX + 1, kZ, kX + 1 + side, kZ + side};
          mGrid->OccupyRect(mUnit->mReservedOgridRect);
          mGrid->OccupyRect(other);
          expect(kX, kZ, kNowhere, "it stands there, another holds a cell");
          expect(kX + 9, kZ - 5, kNowhere, "nine rings away, another holds a cell");

          // No place at all: with known tiles the search ends before its first ring.
          mGrid->terrainOccupation.FillRect(0, 0, kCells, kCells, true);
          mGrid->mFootprintFits.ForgetAll();
          if (known) {
            ASSERT_NO_FATAL_FAILURE(KnowAll());
          }
          ASSERT_EQ(KnowsNone(kX, kZ, 15), known);
          expect(kX, kZ, kNowhere, "no place");
        }
      }
    }
  }

  TEST_F(
    FitsInTiles,
    EveryKindOfChangeReachesEveryTile
  )
  {
    // The whole map is known before each change, so a tile that isn't told keeps its old answer.
    constexpr int kSpan = kCells + 64;
    std::array<int, 5> felt{}; // changes by kind after which the footprint fits elsewhere
    for (int round = 0; round < 300; ++round) {
      // An even, empty ground on which the footprint fits everywhere.
      NewGround(0);
      moho::CHeightField& field = *mMap.mHeightField;
      std::fill_n(field.data, field.width * field.height, std::uint16_t{2560});
      std::fill_n(mMap.mTerrainType.data, mMap.mTerrainType.width * mMap.mTerrainType.height, std::uint8_t{1});
      mMap.mBlocking[7] = 1u;
      for (scfa::BitArray2D* const structures : {&mGrid->terrainOccupation, &mGrid->waterOccupation}) {
        structures->FillRect(0, 0, kCells, kCells, false);
      }
      mGrid->mFootprintFits.ForgetAll();
      const bool onWater = Pick(0, 2) != 0;
      const auto caps = onWater ? moho::EOccupancyCaps::OC_WATER : moho::EOccupancyCaps::OC_LAND;
      mMap.mWaterEnabled = 1u;
      mMap.mWaterElevation = onWater ? 22.0f : 19.0f; // the ground is at 20
      moho::SFootprint footprint{};
      footprint.mSizeX = static_cast<std::uint8_t>(Pick(1, 32));
      footprint.mSizeZ = static_cast<std::uint8_t>(Pick(1, 32));
      footprint.mOccupancyCaps = caps;
      footprint.mMaxSlope = 0.5f;
      footprint.mMinWaterDepth = 1.0f;
      footprint.mMaxWaterDepth = 0.5f;
      const auto whole = [&](const bool fromTiles) {
        std::vector<std::uint64_t> fits;
        for (int z = -32; z < kSpan - 32; z += 32) {
          for (int x = -32; x < kSpan - 32; x += 32) {
            std::array<std::uint64_t, 32> rows{};
            if (fromTiles) {
              EXPECT_TRUE(mGrid->mFootprintFits.Read(*mGrid, footprint, x, z, 32u, 32u, rows.data(), false));
            } else {
              std::array<std::uint32_t, moho::CFootprintFits::kSide> tile;
              moho::OCCUPY_FitCells(footprint, moho::EFitsAs::Place, *mGrid, x, z, tile);
              std::copy(tile.begin(), tile.end(), rows.begin());
            }
            fits.insert(fits.end(), rows.begin(), rows.end());
          }
        }
        return fits;
      };
      const int x = Pick(0, kCells - 4);
      const int z = Pick(0, kCells - 4);
      const scfa::Rect2i rect{x, z, x + Pick(1, 5), z + Pick(1, 5)};
      std::vector<std::uint64_t> before = whole(true);
      for (int kind = 0; kind < 5; ++kind) {
        switch (kind) {
        case 0:
          mGrid->ExecuteOccupy(caps, rect);
          break;
        case 1:
          mGrid->ReleaseOccupy(caps, rect);
          break;
        case 2: {
          Flatten(rect, 29.0f);
          break;
        }
        case 3:
          NewType((x + 30) % kCells, z, 7);
          break;
        default:
          mMap.mWaterElevation = onWater ? 19.0f : 22.0f;
          break;
        }
        std::vector<std::uint64_t> now = whole(true);
        ASSERT_EQ(now, whole(false)) << "round " << round << " kind " << kind << " at " << x << "," << z;
        felt[static_cast<std::size_t>(kind)] += now != before ? 1 : 0;
        before = std::move(now);
      }
    }
    for (const int times : felt) {
      EXPECT_GT(times, 250); // of 300
    }
  }

  TEST_F(
    FitsInTiles,
    ARectangleOfTerrainTypesReachesEveryTile
  )
  {
    moho::CHeightField& field = *mMap.mHeightField;
    std::fill_n(field.data, field.width * field.height, std::uint16_t{2560});
    mMap.mBlocking[7] = 1u;
    moho::SFootprint footprint{};
    footprint.mSizeX = footprint.mSizeZ = 3u;
    footprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND;
    footprint.mMaxSlope = 0.5f;
    const auto cellsThatFit = [&] {
      int fit = 0;
      for (int z = 0; z < kCells; ++z) {
        std::uint64_t row = 0u;
        EXPECT_TRUE(mGrid->mFootprintFits.Read(*mGrid, footprint, 0, z, kCells, 1u, &row, false));
        for (int x = 0; x < kCells; ++x) {
          const bool fits = ((row >> x) & 1u) != 0u;
          EXPECT_EQ(fits, FitsOn(footprint, x, z)) << "at " << x << "," << z;
          fit += fits ? 1 : 0;
        }
      }
      return fit;
    };
    const int everywhere = cellsThatFit();
    EXPECT_GT(everywhere, 3000);
    mMap.SetTerrainTypeRect(scfa::Rect2i{20, 30, 24, 33}, 7);
    EXPECT_EQ(cellsThatFit(), everywhere - 7 * 6) << "a footprint asks for the types at its corners and under it";
    mMap.SetTerrainTypeRect(scfa::Rect2i{20, 30, 24, 33}, 1);
    EXPECT_EQ(cellsThatFit(), everywhere);
    mMap.SetTerrainTypeRect(scfa::Rect2i{5, 5, 5, 9}, 7); // no cell
    mMap.SetTerrainTypeRect(scfa::Rect2i{-9, -9, 0, 200}, 7);
    EXPECT_EQ(cellsThatFit(), everywhere);
    mMap.SetTerrainTypeRect(scfa::Rect2i{-9, -9, 200, 200}, 7);
    EXPECT_EQ(cellsThatFit(), 0);
  }

  TEST_F(
    FitsInTiles,
    AChangeNobodyToldIsSeenAfterOneThatWas
  )
  {
    // The change that is told comes second and far from the other: the table must not take it for the only one.
    moho::CHeightField& field = *mMap.mHeightField;
    moho::CFootprintFits& table = mGrid->mFootprintFits;
    moho::SFootprint footprint{};
    footprint.mSizeX = footprint.mSizeZ = 3u;
    footprint.mOccupancyCaps = moho::EOccupancyCaps::OC_LAND;
    footprint.mMaxSlope = 0.5f;
    const auto closedCells = [&] {
      int closed = 0;
      for (int z = 0; z < kCells; ++z) {
        std::uint64_t row = 0u;
        EXPECT_TRUE(table.Read(*mGrid, footprint, 0, z, kCells, 1u, &row, false));
        for (int x = 0; x < kCells; ++x) {
          const bool fits = ((row >> x) & 1u) != 0u;
          EXPECT_EQ(fits, FitsOn(footprint, x, z)) << "at " << x << "," << z;
          closed += fits ? 0 : 1;
        }
      }
      return closed;
    };
    mMap.mBlocking[7] = 1u;
    std::fill_n(field.data, field.width * field.height, std::uint16_t{2560});
    table.ForgetAll();
    const int atTheEdge = closedCells();

    const auto raise = [&](const int at, const bool told) {
      const std::uint64_t before = moho::HeightFieldRevision(&field);
      const scfa::Rect2i corners{at, at, at + 4, at + 4};
      const float elevation = 29.0f;
      field.SetElevationRect(corners, &elevation);
      if (told) {
        table.ForgetHeights(field, before, corners);
      }
    };
    raise(10, false);
    raise(50, true);
    const int afterHeights = closedCells();
    EXPECT_GT(afterHeights, atTheEdge);

    const auto block = [&](const int x, const bool told) {
      const std::uint32_t before = mMap.mTerrainTypeRevision;
      mMap.SetTerrainType(static_cast<std::uint32_t>(x), 30u, 7u);
      if (told) {
        table.ForgetTypes(mMap, before, scfa::Rect2i{x, 30, x + 1, 31});
      }
    };
    block(10, false);
    block(50, true);
    EXPECT_GT(closedCells(), afterHeights);
  }

  TEST_F(
    FitsInTiles,
    FootprintsThatDifferInOneThingShareNoTile
  )
  {
    std::array<int, 7> apart{}; // by field: the two fit on other cells
    for (int round = 0; round < 1400; ++round) {
      NewGround(3);
      mGrid->mFootprintFits.ForgetAll();
      const moho::SFootprint one = NewFootprint(3);
      const moho::SFootprint two = NewFootprint(3);
      moho::SFootprint mixed = one;
      const auto field = static_cast<std::size_t>(round) % apart.size();
      switch (field) {
      case 0:
        mixed.mSizeX = two.mSizeX;
        break;
      case 1:
        mixed.mSizeZ = two.mSizeZ;
        break;
      case 2:
        mixed.mOccupancyCaps = two.mOccupancyCaps;
        break;
      case 3:
        mixed.mFlags = two.mFlags;
        break;
      case 4:
        mixed.mMaxSlope = two.mMaxSlope;
        break;
      case 5:
        mixed.mMinWaterDepth = two.mMinWaterDepth;
        break;
      default:
        mixed.mMaxWaterDepth = two.mMaxWaterDepth;
        break;
      }
      std::array<std::array<std::uint32_t, moho::CFootprintFits::kSide>, 2> tiles;
      for (const std::size_t at : {0u, 1u}) {
        const moho::SFootprint& footprint = at == 0u ? one : mixed;
        moho::OCCUPY_FitCells(footprint, moho::EFitsAs::Place, *mGrid, 0, 0, tiles[at]);
        std::array<std::uint64_t, 32> rows{};
        ASSERT_TRUE(mGrid->mFootprintFits.Read(*mGrid, footprint, 0, 0, 32u, 32u, rows.data(), false));
        ASSERT_TRUE(std::equal(rows.begin(), rows.end(), tiles[at].begin())) << "round " << round;
      }
      apart[field] += tiles[0] != tiles[1] ? 1 : 0;
    }
    for (const int times : apart) {
      EXPECT_GT(times, 3); // of 200
    }
  }

  TEST_F(
    FitsInTiles,
    AsksForNothingItCannotAnswer
  )
  {
    std::array<std::uint64_t, 64> fits;
    moho::SFootprint footprint = NewFootprint(3);
    const auto reads = [&](const int x, const int z) {
      return mGrid->mFootprintFits.Read(*mGrid, footprint, x, z, 8u, 8u, fits.data(), false);
    };
    EXPECT_TRUE(reads(-64, -64));
    EXPECT_FALSE(reads(-65, 0));
    EXPECT_FALSE(reads(0, -65));
    EXPECT_FALSE(reads(kCells + 64, 0));
    EXPECT_FALSE(reads(0, kCells + 64));
    footprint.mSizeX = 32u;
    EXPECT_FALSE(reads(0, 0));
    footprint.mSizeX = 0u;
    EXPECT_FALSE(reads(0, 0));
  }

  TEST_F(
    FitsInTiles,
    TheSameFormationSlotAsWithoutThem
  )
  {
    std::size_t none = 0;
    std::size_t close = 0;
    std::size_t distant = 0;
    for (int round = 0; round < 160; ++round) {
      const int roughness = std::array{0, 3, 60, 900}[static_cast<std::size_t>(round) % 4u];
      NewGround(roughness);
      mGrid->mFootprintFits.ForgetAll();
      const std::array<moho::SFootprint, 2> shapes{NewFootprint(roughness), NewFootprint(roughness)};
      const std::uint32_t taken = std::array{0u, 2u, 10u, 200u}[static_cast<std::size_t>(Pick(0, 4))];
      for (int search = 0; search < 60; ++search) {
        if (Pick(0, 8) == 0) {
          ChangeGround();
        }
        const moho::SFootprint& footprint = shapes[static_cast<std::size_t>(Pick(0, 2))];
        moho::SCoordsVec2 from{
          static_cast<float>(Pick(-30 * 256, (kCells + 30) * 256)) / 256.0f,
          static_cast<float>(Pick(-30 * 256, (kCells + 30) * 256)) / 256.0f
        };
        if (Pick(0, 3) == 0) {
          from = {std::floor(from.x), std::floor(from.z)}; // sums that lie between two cells
        }
        switch (Pick(0, 60)) {
        case 0:
          from.x = std::numeric_limits<float>::quiet_NaN();
          break;
        case 1:
          from.z = 40000.0f;
          break;
        case 2:
          from.x = -300.0f;
          break;
        default:
          break;
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> asked[2];
        moho::SCoordsVec2 slots[2]{{-1.0f, -1.0f}, {-1.0f, -1.0f}};
        bool found[2]{};
        for (const std::size_t way : {0u, 1u}) {
          const auto isFree = [&](const moho::SCoordsVec2& place) {
            asked[way].emplace_back(std::bit_cast<std::uint32_t>(place.x), std::bit_cast<std::uint32_t>(place.z));
            const std::uint32_t number =
              std::bit_cast<std::uint32_t>(place.x) * 7919u + std::bit_cast<std::uint32_t>(place.z) * 31u;
            return taken == 0u || (number >> 12) % taken == 1u;
          };
          found[way] = moho::FORMATION_FindSlotAround(
            *mGrid, way == 0u ? nullptr : &mGrid->mFootprintFits, footprint, from, isFree, slots[way]
          );
        }
        ASSERT_EQ(found[0], found[1]) << "round " << round << " search " << search << " " << from.x << "," << from.z;
        ASSERT_EQ(std::bit_cast<std::uint32_t>(slots[0].x), std::bit_cast<std::uint32_t>(slots[1].x));
        ASSERT_EQ(std::bit_cast<std::uint32_t>(slots[0].z), std::bit_cast<std::uint32_t>(slots[1].z));
        ASSERT_EQ(asked[0], asked[1]); // the unit's own tests see the same places in the same order
        const float distance = std::max(std::abs(slots[0].x - from.x), std::abs(slots[0].z - from.z));
        (!found[0] ? none : distance < 2.5f ? close : distant) += 1u;
      }
    }
    EXPECT_GT(none, 500u);
    EXPECT_GT(close, 300u);
    EXPECT_GT(distant, 200u);
  }

  TEST(
    FormationSlotRings,
    EndWithTheRingOfTheTwoThousandthTry
  )
  {
    std::int32_t tries = 0;
    moho::SCoordsVec2 slot{};
    const auto count = [&](std::int32_t, std::int32_t, const moho::SCoordsVec2&) {
      ++tries;
      return false;
    };
    EXPECT_FALSE(moho::FORMATION_WalkSlotRings({0.0f, 0.0f}, 1, moho::kLastSlotRing - 1, count, slot));
    EXPECT_LT(tries, 2000);
    EXPECT_FALSE(moho::FORMATION_WalkSlotRings({0.0f, 0.0f}, moho::kLastSlotRing, moho::kLastSlotRing, count, slot));
    EXPECT_EQ(tries, 2024);
  }
} // namespace
