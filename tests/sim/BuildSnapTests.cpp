// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which places Snap Blocked Buildings offers for a building whose place another one takes (moho/ui/BuildSnap.h), and
// who gains adjacency from whom. What a session does with them is in BuildPlacementTests.cpp.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ui/BuildSnap.h"

namespace
{
  using moho::build_snap::Adjacent;
  using moho::build_snap::Gains;
  using moho::build_snap::Neighbour;
  using moho::build_snap::Places;
  using moho::build_snap::Shift;
  using scfa::Rect2f;

  /**
   * A square skirt around a middle on the build grid: FAF's skirts start at half cells.
   */
  [[nodiscard]] Rect2f Square(
    const float x,
    const float z,
    const float size
  )
  {
    const float half = size * 0.5f;
    return {x - half + 0.5f, z - half + 0.5f, x + half + 0.5f, z + half + 0.5f};
  }

  [[nodiscard]] Rect2f Moved(
    const Rect2f& rect,
    const Shift shift
  )
  {
    return {rect.x0 + shift.x, rect.z0 + shift.z, rect.x1 + shift.x, rect.z1 + shift.z};
  }

  /**
   * Where a building of `size` goes with the cursor at `x`, `z`: the middle of the best place, or the cell it picked.
   */
  [[nodiscard]] Shift Goes(
    const float size,
    const float x,
    const float z,
    const std::vector<Neighbour>& neighbours
  )
  {
    const Shift cell{std::rint(x), std::rint(z)};
    const std::vector<Shift> places = Places(Square(cell.x, cell.z, size), {x - cell.x, z - cell.z}, neighbours);
    return places.empty() ? cell : Shift{cell.x + places.front().x, cell.z + places.front().z};
  }

  constexpr float kSmall = 2.0f; // an extractor, a storage, a tech 1 generator
  constexpr float kLarge = 8.0f; // a factory, a tech 3 generator
} // namespace

TEST(
  BuildSnap,
  AFreePlaceIsNeverChanged
)
{
  const std::vector<Neighbour> generator{{Square(0.0f, 0.0f, kLarge), true}};
  EXPECT_EQ(Goes(kSmall, 6.0f, 0.0f, generator), (Shift{6.0f, 0.0f})) << "a gap of a cell";
  EXPECT_EQ(Goes(kSmall, 5.0f, 0.0f, generator), (Shift{5.0f, 0.0f})) << "beside it, off the places without a gap";
  EXPECT_EQ(Goes(kSmall, 5.0f, -4.0f, generator), (Shift{5.0f, -4.0f})) << "past the corner";
  EXPECT_TRUE(Places(Square(0.0f, 0.0f, kLarge), {}, {}).empty());
}

TEST(
  BuildSnap,
  TheCursorDecidesTheSide
)
{
  const std::vector<Neighbour> extractor{{Square(0.0f, 0.0f, kSmall), true}};
  EXPECT_EQ(Goes(kLarge, 3.2f, 0.4f, extractor).x, 5.0f);
  EXPECT_EQ(Goes(kLarge, -2.1f, 0.3f, extractor).x, -5.0f);
  EXPECT_EQ(Goes(kLarge, 0.2f, 3.1f, extractor).z, 5.0f);
  EXPECT_EQ(Goes(kLarge, 0.2f, -3.1f, extractor).z, -5.0f);
}

TEST(
  BuildSnap,
  TwoNeighboursThatGainWinOverOneAsFarAway
)
{
  const std::vector<Neighbour> extractors{{Square(0.0f, 0.0f, kSmall), true}, {Square(10.0f, 0.0f, kSmall), true}};
  const Shift place = Goes(kLarge, 4.4f, 0.0f, extractors);
  EXPECT_EQ(place.x, 5.0f);
  EXPECT_TRUE(Adjacent(Square(place.x, place.z, kLarge), extractors[0].skirt));
  EXPECT_TRUE(Adjacent(Square(place.x, place.z, kLarge), extractors[1].skirt));
}

TEST(
  BuildSnap,
  WithoutAnythingToGainItGoesFlushBesideWhatIsInTheWay
)
{
  const std::vector<Neighbour> generator{{Square(0.0f, 0.0f, kSmall), false}};
  EXPECT_EQ(Goes(kSmall, 0.9f, 0.0f, generator), (Shift{2.0f, 0.0f}));

  // One to gain from comes first, a little further off too.
  const std::vector<Neighbour> both{{Square(0.0f, 0.0f, kSmall), false}, {Square(2.0f, 4.0f, kSmall), true}};
  EXPECT_EQ(Goes(kSmall, 0.9f, 0.2f, both), (Shift{2.0f, 2.0f}));
}

/**
 * The picture this came from: storages in any order of clicks leave no gap around a generator.
 */
TEST(
  BuildSnap,
  EveryPlaceAroundABuildingIsFilledWhateverTheOrder
)
{
  struct SRing
  {
    float mBig;
    float mSmall;
    int mFits;
  };
  std::mt19937 random(7);
  for (const SRing ring : {SRing{8.0f, 2.0f, 16}, SRing{2.0f, 2.0f, 4}, SRing{6.0f, 2.0f, 12}, SRing{8.0f, 8.0f, 4}}) {
    for (int game = 0; game < 40; ++game) {
      const Rect2f big = Square(0.0f, 0.0f, ring.mBig);
      std::vector<Neighbour> neighbours{{big, true}};
      std::uniform_real_distribution<float> cursor(-ring.mBig * 0.5f - 0.9f, ring.mBig * 0.5f + 0.9f);
      for (int click = 0; click < 400; ++click) {
        const float x = cursor(random);
        const float z = cursor(random);
        const Shift cell{std::rint(x), std::rint(z)};
        const Rect2f wanted = Square(cell.x, cell.z, ring.mSmall);
        const std::vector<Shift> places = Places(wanted, {x - cell.x, z - cell.z}, neighbours);
        if (!places.empty() && Adjacent(Moved(wanted, places.front()), big)) {
          neighbours.push_back({Moved(wanted, places.front()), false});
        }
      }
      ASSERT_EQ(static_cast<int>(neighbours.size()) - 1, ring.mFits) << ring.mSmall << " around " << ring.mBig;
    }
  }
}

/**
 * The last gap is on the far side of the generator the cursor is on: it comes before a place that gives nothing. With
 * none left the building goes flush beside what is there.
 */
TEST(
  BuildSnap,
  TheLastFreePlaceAroundOneIsTakenFromItsOtherSideToo
)
{
  std::vector<Neighbour> ring{{Square(0.0f, 0.0f, kLarge), true}};
  for (const float at : {-3.0f, -1.0f, 1.0f, 3.0f}) {
    for (const auto& [x, z] : {std::pair{at, -5.0f}, std::pair{at, 5.0f}, std::pair{-5.0f, at}, std::pair{5.0f, at}}) {
      if (x != 5.0f || z != 3.0f) {
        ring.push_back({Square(x, z, kSmall), false});
      }
    }
  }
  ASSERT_EQ(ring.size(), 16u);
  EXPECT_EQ(Goes(kSmall, -3.4f, -3.3f, ring), (Shift{5.0f, 3.0f}));

  ring.push_back({Square(5.0f, 3.0f, kSmall), false});
  const Shift second = Goes(kSmall, -5.0f, 0.8f, ring);
  EXPECT_EQ(second, (Shift{-7.0f, 1.0f}));
}

TEST(
  BuildSnap,
  NoPlaceOverlapsAnythingAndEachTouchesANeighbour
)
{
  std::mt19937 random(11);
  std::uniform_real_distribution<float> where(0.0f, 40.0f);
  std::uniform_int_distribution<int> kind(1, 4);
  std::uniform_int_distribution<int> coin(0, 1);
  int offered = 0;
  for (int game = 0; game < 4000; ++game) {
    std::vector<Neighbour> neighbours;
    for (int count = 0; count < 6; ++count) {
      const Rect2f skirt =
        Square(std::rint(where(random)), std::rint(where(random)), 2.0f * static_cast<float>(kind(random)));
      if (std::ranges::none_of(neighbours, [&skirt](const Neighbour& other) {
        return other.skirt.Overlaps(skirt);
      })) {
        neighbours.push_back({skirt, coin(random) == 1});
      }
    }
    const float x = where(random);
    const float z = where(random);
    const Shift cell{std::rint(x), std::rint(z)};
    const Rect2f wanted = Square(cell.x, cell.z, 2.0f * static_cast<float>(kind(random)));
    const bool blocked = std::ranges::any_of(neighbours, [&wanted](const Neighbour& other) {
      return other.skirt.Overlaps(wanted);
    });
    const std::vector<Shift> places = Places(wanted, {x - cell.x, z - cell.z}, neighbours);
    ASSERT_TRUE(blocked || places.empty());
    for (const Shift shift : places) {
      ++offered;
      const Rect2f place = Moved(wanted, shift);
      ASSERT_TRUE(std::ranges::none_of(neighbours, [&place](const Neighbour& other) {
        return other.skirt.Overlaps(place);
      }));
      ASSERT_TRUE(std::ranges::any_of(neighbours, [&place](const Neighbour& other) {
        return Adjacent(place, other.skirt);
      }));
      ASSERT_EQ(std::rint(shift.x), shift.x);
      ASSERT_EQ(std::rint(shift.z), shift.z);
    }
  }
  EXPECT_GT(offered, 1000);
}

/**
 * Naval factories, walls and small defences begin at whole cells, all others at half ones.
 */
TEST(
  BuildSnap,
  BesideASkirtHalfACellOffHalfACellStaysAndCounts
)
{
  const Rect2f navalFactory{0.0f, 0.0f, 12.0f, 15.0f};
  const std::vector<Neighbour> neighbours{{navalFactory, true}};
  for (const auto& [x, z] :
       {std::pair{11.6f, 6.0f}, std::pair{0.2f, 6.0f}, std::pair{6.0f, 14.4f}, std::pair{6.0f, 0.3f}}) {
    const Shift place = Goes(kSmall, x, z, neighbours);
    const Rect2f skirt = Square(place.x, place.z, kSmall);
    EXPECT_FALSE(skirt.Overlaps(navalFactory)) << x << ' ' << z;
    EXPECT_TRUE(Adjacent(skirt, navalFactory)) << x << ' ' << z;
    EXPECT_EQ(std::rint(place.x), place.x);
    EXPECT_EQ(std::rint(place.z), place.z);
  }

  // A wall under a defence: none lies within the other's edge, so nothing is gained, but it gets out of the way.
  const std::vector<Neighbour> wall{{{0.0f, 0.0f, 2.0f, 2.0f}, false}};
  const Shift beside = Goes(kSmall, 1.4f, 0.6f, wall);
  EXPECT_FALSE(Square(beside.x, beside.z, kSmall).Overlaps(wall[0].skirt));
  EXPECT_NE(beside, (Shift{1.0f, 1.0f}));
}

/**
 * What a script put between the cells: the building still goes to whole cells, and what has no size is no neighbour.
 */
TEST(
  BuildSnap,
  ANeighbourOffTheGridGivesNoPlaceOffTheGrid
)
{
  const std::vector<Neighbour> crooked{{{-0.8f, -0.8f, 1.2f, 1.2f}, true}};
  const std::vector<Shift> places = Places(Square(0.0f, 0.0f, kSmall), {}, crooked);
  EXPECT_FALSE(places.empty());
  for (const Shift shift : places) {
    EXPECT_EQ(std::rint(shift.x), shift.x);
    EXPECT_EQ(std::rint(shift.z), shift.z);
    EXPECT_FALSE(Moved(Square(0.0f, 0.0f, kSmall), shift).Overlaps(crooked[0].skirt));
  }
  const std::vector<Neighbour> empty{{{3.0f, 3.0f, 3.0f, 3.0f}, true}, {{1.0f, 1.0f, 0.0f, 0.0f}, true}};
  EXPECT_TRUE(Places(Square(3.0f, 3.0f, kSmall), {}, empty).empty());
}

namespace
{
  class BuildSnapGains : public ::testing::Test
  {
  protected:
    LuaPlus::LuaState mState{LuaPlus::LuaState::LIB_BASE};

    void SetUp() override
    {
      // FAF's units, as far as adjacency reads them.
      const std::string units = R"(
          units = {
            factory = { Categories = { 'FACTORY', 'SIZE20' }, Economy = { BuildableCategory = { 'x' } } },
            extractor = {
              Adjacency = 'T1MassExtractorAdjacencyBuffs', Categories = { 'SIZE4' },
              Economy = { BuildableCategory = { 'x' }, ProductionPerSecondMass = 2, MaintenanceConsumptionPerSecondEnergy = 2 },
            },
            fabricator = {
              Adjacency = 'T3MassFabricatorAdjacencyBuffs', Categories = { 'SIZE12' },
              Economy = { ProductionPerSecondMass = 16, MaintenanceConsumptionPerSecondEnergy = 1500 },
            },
            generator = {
              Adjacency = 'T3PowerGeneratorAdjacencyBuffs', Categories = { 'SIZE16' },
              Economy = { ProductionPerSecondEnergy = 2500 }, Weapon = { { DummyWeapon = true, Label = 'DeathWeapon' } },
            },
            paragon = { Categories = { 'SIZE20' }, Economy = {}, Weapon = { { Label = 'DeathWeapon' } } },
            fort = { Categories = { 'SIZE12' }, Economy = {}, Weapon = { { Label = 'DeathWeapon' }, { Label = 'Gun' } } },
            massStorage = { Adjacency = 'T1MassStorageAdjacencyBuffs', Categories = { 'SIZE4' }, Economy = {} },
            energyStorage = { Adjacency = 'T1EnergyStorageAdjacencyBuffs', Categories = { 'SIZE4' }, Economy = {} },
            shield = { Categories = { 'SIZE12' }, Economy = { MaintenanceConsumptionPerSecondEnergy = 200 } },
            silo = { Categories = { 'SILO', 'SIZE4' }, Economy = {} },
            artillery = { Categories = { 'ARTILLERY', 'SIZE4' }, Economy = {}, Weapon = { {} } },
            pointDefense = { Categories = { 'DIRECTFIRE', 'SIZE4' }, Economy = {}, Weapon = { {} } },
            ravager = { Categories = { 'DIRECTFIRE', 'SIZE4' }, Economy = {}, Weapon = { {}, { EnergyRequired = 50 } } },
            modded = { Adjacency = 'MyOwnBuffs' },
            bare = {},
          }
        )";
      lua_State* const state = mState.GetCState();
      ASSERT_EQ(luaL_loadbuffer(state, units.c_str(), units.size(), "=units"), 0) << lua_tostring(state, -1);
      ASSERT_EQ(LuaCallProtected(state, 0, 0), 0) << lua_tostring(state, -1);
    }

    [[nodiscard]] bool From(
      const char* const receiver,
      const char* const giver
    )
    {
      const LuaPlus::LuaObject units = mState.GetGlobals()["units"];
      return Gains(units[receiver], units[giver]);
    }
  };
} // namespace

TEST_F(
  BuildSnapGains,
  EachGivesToThoseWhoCanUseIt
)
{
  for (const char* const receiver :
       {"factory", "extractor", "fabricator", "shield", "silo", "artillery", "ravager", "fort"}) {
    EXPECT_TRUE(From(receiver, "generator")) << receiver;
  }
  for (const char* const receiver : {"generator", "paragon", "massStorage", "energyStorage", "pointDefense", "bare"}) {
    EXPECT_FALSE(From(receiver, "generator")) << receiver;
  }
  EXPECT_TRUE(From("factory", "extractor"));
  EXPECT_TRUE(From("silo", "fabricator"));
  EXPECT_FALSE(From("shield", "extractor"));
  EXPECT_TRUE(From("generator", "energyStorage"));
  EXPECT_FALSE(From("factory", "energyStorage"));
  EXPECT_TRUE(From("extractor", "massStorage"));
  EXPECT_TRUE(From("fabricator", "massStorage"));
  EXPECT_FALSE(From("factory", "massStorage"));
}

TEST_F(
  BuildSnapGains,
  AModsOwnAdjacencyCountsAndABlueprintWithoutOneGivesNothing
)
{
  EXPECT_TRUE(From("bare", "modded"));
  EXPECT_FALSE(From("factory", "factory"));
  EXPECT_FALSE(From("factory", "bare"));
  EXPECT_FALSE(From("factory", "missing"));
}
