// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: numbers only a faulty script gives (infinite, NaN, far off the map) end the
// walks over the grids instead of keeping the game in them. tools/lua-badcalls finds such calls in a real game.

#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <typeinfo>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/entity/Entity.h"
#include "moho/path/SNavGoal.h"
#include "moho/render/EBeamParam.h"
#include "moho/render/EEmitterCurve.h"
#include "moho/render/EEmitterParam.h"
#include "moho/sim/CInfluenceMap.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CSimArmyEconomyInfo.h"
#include "moho/sim/STIMap.h"
#include "scfa/core/reflection/Reflection.h"
#include "LoneUnit.h"

namespace
{
  using moho::math::Vector3f;

  constexpr float kInf = std::numeric_limits<float>::infinity();
  constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
  constexpr float kBadNumbers[] = {kInf, -kInf, kNaN, 1e38f, -1e38f};

  struct DestroyEntity
  {
    void operator()(
      moho::Entity* const entity
    ) const noexcept
    {
      entity->~Entity();
      ::operator delete(static_cast<void*>(entity), std::align_val_t{alignof(moho::Entity)});
    }
  };
  using GridEntity = std::unique_ptr<moho::Entity, DestroyEntity>;

  GridEntity EntityAt(
    moho::EntityOccupationManager& grid,
    const int cellX,
    const int cellZ
  )
  {
    void* const storage = ::operator new(sizeof(moho::Entity), std::align_val_t{alignof(moho::Entity)});
    GridEntity entity(::new (storage) moho::Entity(nullptr, moho::ENTITYTYPE_Unit));
    moho::CollisionShapeBase& shape = *entity;
    shape.mSpatialGrid = &grid;
    shape.mStartX = static_cast<std::uint16_t>(cellX);
    shape.mStartZ = static_cast<std::uint16_t>(cellZ);
    shape.mWidth = 1;
    shape.mHeight = 1;
    return entity;
  }

  [[nodiscard]] int LinkedNodes(
    const moho::EntityOccupationManager& grid
  )
  {
    int nodes = 0;
    for (int cell = 0; cell <= grid.mLastIndex; ++cell) {
      grid.ForEachUnitShape(cell, [&nodes](const moho::CollisionShapeBase*) {
        ++nodes;
      });
    }
    return nodes;
  }

  TEST(
    BadValues,
    ALineToNowhereEnds
  )
  {
    scfa::tests::SimStorage storage;
    auto* const sim = reinterpret_cast<moho::Sim*>(storage.bytes);
    const auto map = std::make_unique<moho::STIMap>(256u, 256u);
    sim->mMapData = map.get();
    moho::COGrid grid(sim);

    scfa::core::FastVectorN<moho::EntityLineCollision, 10> hits;
    const Vector3f middle{128.0f, 10.0f, 128.0f};
    for (const float x : kBadNumbers) {
      grid.GetEntityCollisionsInLine(hits, middle, Vector3f{x, 10.0f, 128.0f});
      grid.GetEntityCollisionsInLine(hits, middle, Vector3f{128.0f, 10.0f, x});
      for (const float z : kBadNumbers) {
        grid.GetEntityCollisionsInLine(hits, middle, Vector3f{x, x, z});
        EXPECT_EQ(hits.end_, hits.start_);
      }
    }
  }

  TEST(
    BadValues,
    ARayToNowhereEndsOnTheTerrain
  )
  {
    const moho::CHeightField field(65, 65);
    const float numbers[] = {0.0f, 1.0f, -0.5f, kInf, -kInf, kNaN, 1e38f, -1e38f, 1e-38f};
    int rays = 0;
    for (const float dirX : numbers) {
      for (const float dirY : {0.0f, -1.0f, kInf, kNaN}) {
        for (const float dirZ : numbers) {
          for (const float x : {32.0f, 0.0f, 64.0f, -1e38f, kInf, kNaN}) {
            for (const float length : {10.0f, 1e38f, kInf, kNaN}) {
              moho::GeomLine3 line{};
              line.pos = Vector3f{x, 5.0f, 32.0f};
              line.dir = Vector3f{dirX, dirY, dirZ};
              line.closest = 0.0f;
              line.farthest = length;
              (void)field.Intersection(line, nullptr);
              ++rays;
            }
          }
        }
      }
    }
    EXPECT_GT(rays, 7000);
  }

  TEST(
    BadValues,
    AShapeLargerThanTheGridIsLinkedOnceIntoEachCell
  )
  {
    struct Case
    {
      std::uint16_t width, height;
      int cells;
    };
    for (const Case size : {
           Case{65535, 65535, 1024}, Case{65535, 1, 1024}, Case{65535, 16, 1024}, Case{2, 65535, 64}, Case{33, 33, 1024}
         }) {
      moho::EntityOccupationManager grid(128, 128);
      GridEntity entity = EntityAt(grid, 3, 5);
      moho::CollisionShapeBase& shape = *entity;
      shape.mWidth = size.width;
      shape.mHeight = size.height;
      shape.Add();
      EXPECT_EQ(LinkedNodes(grid), size.cells) << size.width << 'x' << size.height;
      entity.reset(); // takes it out of the grid
      EXPECT_EQ(LinkedNodes(grid), 0) << size.width << 'x' << size.height;
    }
  }

  TEST(
    BadValues,
    AShapeOverTheEdgeKeepsAllItsCells
  )
  {
    moho::EntityOccupationManager grid(128, 128);
    GridEntity entity = EntityAt(grid, 0, 0);
    moho::CollisionShapeBase& shape = *entity;
    shape.mWidth = static_cast<std::uint16_t>(grid.mWidth + 2); // wider than the grid, but not taller
    shape.mHeight = 2;
    shape.Add();
    EXPECT_EQ(LinkedNodes(grid), (grid.mWidth + 2) * 2);
    entity.reset(); // takes it out of the grid
    EXPECT_EQ(LinkedNodes(grid), 0);
  }

  /**
   * The cells AnyGoalEdgeCell asks about, as the 16-bit cells its callers make of them.
   */
  [[nodiscard]] std::vector<std::pair<std::int16_t, std::int16_t>> EdgeCells(
    const scfa::Rect2i& rect
  )
  {
    moho::SNavGoal goal;
    goal.mPos1 = rect;
    std::vector<std::pair<std::int16_t, std::int16_t>> cells;
    (void)moho::AnyGoalEdgeCell(goal, [&](const std::int32_t x, const std::int32_t z) {
      cells.emplace_back(static_cast<std::int16_t>(x), static_cast<std::int16_t>(z));
      return cells.size() > 1'000'000u;
    });
    return cells;
  }

  TEST(
    BadValues,
    TheEdgeOfAGoalWithoutBoundsEnds
  )
  {
    constexpr int kLowest = std::numeric_limits<int>::min();
    constexpr int kHighest = std::numeric_limits<int>::max();
    for (const scfa::Rect2i rect :
         {scfa::Rect2i{kLowest, kLowest, kHighest, kHighest},
          scfa::Rect2i{-1'000'000'000, 5, 5, 5},
          scfa::Rect2i{5, 5, 5, kHighest}}) {
      const auto cells = EdgeCells(rect);
      EXPECT_GE(cells.size(), 65536u);
      EXPECT_LE(cells.size(), 4u * 65540u);
    }
  }

  TEST(
    BadValues,
    TheEdgeOfAGoalIsAskedInTheSameOrder
  )
  {
    using Cells = std::vector<std::pair<std::int16_t, std::int16_t>>;
    EXPECT_EQ(EdgeCells({1, 1, 3, 3}), (Cells{{1, 1}, {1, 2}, {1, 3}, {2, 1}, {2, 3}, {3, 1}, {3, 2}, {3, 3}}));
    EXPECT_EQ(EdgeCells({4, 7, 4, 8}), (Cells{{4, 7}, {4, 8}}));
    EXPECT_EQ(EdgeCells({4, 7, 6, 7}), (Cells{{4, 7}, {5, 7}, {6, 7}}));
    EXPECT_TRUE(EdgeCells({4, 7, 3, 7}).empty());
  }

  class ThreatMap : public ::testing::Test
  {
  protected:
    static constexpr int kSide = 8;
    static constexpr int kCellSize = 32;
    moho::CInfluenceMap map;

    void SetUp() override
    {
      map.mWidth = kSide;
      map.mHeight = kSide;
      map.mGridSize = kCellSize;
      map.mTotal = kSide * kSide;
      map.mMapEntries.resize(kSide * kSide);
      for (int cell = 0; cell < map.mTotal; ++cell) {
        map.mMapEntries[static_cast<std::size_t>(cell)].threat.overallInfluence = static_cast<float>(cell + 1);
      }
    }

    [[nodiscard]] float Rect(
      const int x,
      const int z,
      const int radius
    ) const
    {
      return map.GetThreatRect(x, z, radius, false, moho::THREATTYPE_Overall, -1);
    }
  };

  TEST_F(
    ThreatMap,
    AHugeRingIsTheWholeMap
  )
  {
    constexpr float kAll = 64.0f * 65.0f / 2.0f;
    EXPECT_EQ(Rect(4, 4, kSide), kAll);
    EXPECT_EQ(Rect(4, 4, 2'000'000'000), kAll);
    EXPECT_EQ(Rect(0, 0, std::numeric_limits<int>::max()), kAll);

    fa::vector<moho::SPositionThreat> samples;
    map.GetThreatsAroundPosition(
      samples, Vector3f{0.0f, 0.0f, 0.0f}, std::numeric_limits<int>::max(), false, moho::THREATTYPE_Overall, -1
    );
    ASSERT_EQ(samples.size(), 64u);
    EXPECT_EQ(samples.begin()->threat, 64.0f);
  }

  TEST_F(
    ThreatMap,
    ARingSumsTheCellsAroundIt
  )
  {
    for (int z = -2; z < kSide + 2; ++z) {
      for (int x = -2; x < kSide + 2; ++x) {
        for (int radius = -1; radius < 4; ++radius) {
          float sum = 0.0f;
          for (int cellZ = z - radius; cellZ <= z + radius; ++cellZ) {
            for (int cellX = x - radius; cellX <= x + radius; ++cellX) {
              if (cellX >= 0 && cellX < kSide && cellZ >= 0 && cellZ < kSide) {
                sum += static_cast<float>(cellX + cellZ * kSide + 1);
              }
            }
          }
          EXPECT_EQ(Rect(x, z, radius), sum) << x << ' ' << z << ' ' << radius;
        }
      }
    }
  }

  /**
   * The simulation's own list of sources (src/sim_sources.cmake) once left the beam's out: `SetBeamParam` worked in the
   * game and raised an error on a game server and in headless.
   */
  TEST(
    BadValues,
    ScriptsCanNameTheParametersOfEveryEffect
  )
  {
    EXPECT_NO_THROW((void)scfa::LookupRType(typeid(moho::EBeamParam)));
    EXPECT_NO_THROW((void)scfa::LookupRType(typeid(moho::EEmitterParam)));
    EXPECT_NO_THROW((void)scfa::LookupRType(typeid(moho::EEmitterCurve)));
  }

  TEST(
    BadValues,
    StorageOfNoResourceIsEnergys
  )
  {
    // Two in a row: a read past the first one's storage would find the second's numbers.
    moho::SEconTotals totals[2]{};
    totals[0].mMaxStorage = {.ENERGY = 7, .MASS = 11};
    totals[1].mStored.ENERGY = 1000.0f;
    totals[1].mStored.MASS = 1000.0f;
    EXPECT_EQ(totals[0].MaxStorageOf(moho::ECON_ENERGY), 7.0);
    EXPECT_EQ(totals[0].MaxStorageOf(moho::ECON_MASS), 11.0);
    EXPECT_EQ(totals[0].MaxStorageOf(static_cast<moho::EEconResource>(2)), 7.0);
  }
} // namespace
