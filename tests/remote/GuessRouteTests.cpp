// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Where the client says an own unit has room (remote/client/GuessRoute.h), over a map and the structures it holds.

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SimDriver.h"
#include "remote/client/GuessRoute.h"
#include "remote/client/SyncRebuilder.h"

namespace
{
  using moho::EOccupancyCaps;

  constexpr std::uint32_t kTank = 0x00100001u;
  constexpr std::uint32_t kShip = 0x00100002u;
  constexpr std::uint32_t kSub = 0x00100003u;
  constexpr std::uint32_t kEngineer = 0x00100004u;
  constexpr std::uint32_t kFactory = 0x00200001u; // another army's
  constexpr std::uint32_t kPier = 0x00200002u;

  [[nodiscard]] constexpr EOccupancyCaps Caps(
    const EOccupancyCaps a,
    const EOccupancyCaps b
  )
  {
    return static_cast<EOccupancyCaps>(std::to_underlying(a) | std::to_underlying(b));
  }

  /**
   * Land at height 20 east of x = 32 and a sea floor at 0 west of it under water at 10; a cliff at x = 56. Structures
   * of 4 by 4 cells: a factory around (44, 40) and a pier around (12, 40).
   */
  struct SShore
  {
    moho::RUnitBlueprint tank{nullptr, moho::RResId{}};
    moho::RUnitBlueprint ship{nullptr, moho::RResId{}};
    moho::RUnitBlueprint sub{nullptr, moho::RResId{}};
    moho::RUnitBlueprint engineer{nullptr, moho::RResId{}};
    moho::RUnitBlueprint factory{nullptr, moho::RResId{}};
    moho::RUnitBlueprint pier{nullptr, moho::RResId{}};
    moho::STIMap map;
    scfa::remote::wire::SFrameCodec codec;
    scfa::remote::client::CSyncRebuilder rebuilder{codec, {}, {}};
    scfa::remote::client::COwnRouteGuesser guesser;
    std::vector<scfa::remote::wire::SEntityRecord> entities;
    std::uint32_t beat = 10;

    explicit SShore(
      const std::uint32_t side = 64u
    )
      : map{side, side}
    {
      moho::CHeightField& field = *map.mHeightField;
      for (std::int32_t z = 0; z < field.height; ++z) {
        for (std::int32_t x = 0; x < field.width; ++x) {
          const float level = x < 32 ? 0.0f : x < 56 ? 20.0f : 40.0f;
          field.data[static_cast<std::size_t>(z * field.width + x)] = static_cast<std::uint16_t>(level * 128.0f);
        }
      }
      field.UpdateBounds(scfa::Rect2i{0, 0, 0x7FFFFFFF, 0x7FFFFFFF});
      map.SetWaterEnabledRaw(1u);
      map.SetWaterElevation(10.0f);
      const auto shape = [](
                           moho::RUnitBlueprint& blueprint,
                           const std::uint8_t size,
                           const EOccupancyCaps caps,
                           const moho::ERuleBPUnitMovementType motion
                         ) {
        blueprint.mFootprint =
          moho::SFootprint{size, size, caps, moho::EFootprintFlags::FPFLAG_None, 0.75f, 1.5f, 0.05f};
        blueprint.Physics.MotionType = motion;
      };
      shape(tank, 2u, EOccupancyCaps::OC_LAND, moho::RULEUMT_Land);
      shape(engineer, 1u, EOccupancyCaps::OC_LAND, moho::RULEUMT_Land);
      shape(ship, 2u, EOccupancyCaps::OC_WATER, moho::RULEUMT_Water);
      shape(sub, 2u, Caps(EOccupancyCaps::OC_WATER, EOccupancyCaps::OC_SUB), moho::RULEUMT_SurfacingSub);
      shape(factory, 4u, EOccupancyCaps::OC_LAND, moho::RULEUMT_None);
      shape(pier, 4u, EOccupancyCaps::OC_WATER, moho::RULEUMT_None);
      rebuilder.SetContent({&tank, &ship, &sub, &engineer, &factory, &pier}, {});
      Put(kTank, 0u, 40.0f, 20.0f, moho::LAYER_Land);
      Put(kShip, 1u, 16.0f, 20.0f, moho::LAYER_Water);
      Put(kSub, 2u, 20.0f, 20.0f, moho::LAYER_Sub);
      Put(kEngineer, 3u, 41.5f, 20.5f, moho::LAYER_Land);
      Put(kFactory, 4u, 44.0f, 40.0f, moho::LAYER_Land);
      Put(kPier, 5u, 12.0f, 40.0f, moho::LAYER_Water);
      View();
    }

    void Put(
      const std::uint32_t id,
      const std::uint32_t blueprint,
      const float x,
      const float z,
      const moho::ELayer layer,
      const bool dead = false
    )
    {
      scfa::remote::wire::SEntityRecord record;
      record.id = id;
      record.isUnit = true;
      record.army = static_cast<std::uint8_t>((id >> 20u) & 0xFFu);
      record.blueprint = blueprint;
      record.farPosition = true;
      record.farValue = {x, 0.0f, z};
      record.yawOnly = true;
      record.flags = static_cast<std::uint16_t>((static_cast<std::uint32_t>(layer) << 5u) | (dead ? 2u : 0u));
      std::erase_if(entities, [id](const auto& other) {
        return other.id == id;
      });
      entities.push_back(record);
      std::ranges::sort(entities, {}, &scfa::remote::wire::SEntityRecord::id);
    }

    void View()
    {
      scfa::remote::wire::SViewFrame frame;
      frame.beat = beat++;
      frame.entities = entities;
      moho::SSyncData sync;
      ASSERT_TRUE(rebuilder.ApplyFrame(std::move(frame), 0u, sync));
    }

    [[nodiscard]] bool Stands(
      const std::uint32_t id,
      const float x,
      const float z
    )
    {
      return guesser.MayStand(map, rebuilder, beat, id, x, z);
    }
  };
} // namespace

TEST(
  GuessRoute,
  AUnitHasNoRoomOnACliffInTheWrongElementOrOffTheMap
)
{
  SShore shore;
  EXPECT_TRUE(shore.Stands(kTank, 40.0f, 20.0f));
  EXPECT_TRUE(shore.Stands(kTank, 53.9f, 20.0f));
  EXPECT_FALSE(shore.Stands(kTank, 56.0f, 20.0f)) << "the cliff";
  EXPECT_FALSE(shore.Stands(kTank, 20.0f, 20.0f)) << "deep water";
  EXPECT_FALSE(shore.Stands(kTank, 63.9f, 20.0f)) << "the map's edge";
  EXPECT_FALSE(shore.Stands(kTank, 40.0f, -3.0f));
  EXPECT_TRUE(shore.Stands(kShip, 20.0f, 20.0f));
  EXPECT_FALSE(shore.Stands(kShip, 33.0f, 20.0f)) << "ashore";
  EXPECT_TRUE(shore.Stands(0x00100099u, 56.0f, 20.0f)) << "a unit the client doesn't hold";
}

/**
 * A structure is in the way at the unit's origin cell: a unit two cells wide standing around x has it at x - 1.
 */
TEST(
  GuessRoute,
  AUnitHasNoRoomOnAStructureOfItsLayer
)
{
  SShore shore;
  EXPECT_TRUE(shore.Stands(kEngineer, 41.5f, 40.5f));
  EXPECT_FALSE(shore.Stands(kEngineer, 42.5f, 40.5f)) << "the factory's first cell";
  EXPECT_FALSE(shore.Stands(kEngineer, 45.5f, 41.5f)) << "and its last";
  EXPECT_TRUE(shore.Stands(kEngineer, 46.5f, 40.5f));
  EXPECT_TRUE(shore.Stands(kEngineer, 44.5f, 42.5f));
  EXPECT_TRUE(shore.Stands(kTank, 42.0f, 40.0f));
  EXPECT_FALSE(shore.Stands(kTank, 43.0f, 40.0f));
  EXPECT_FALSE(shore.Stands(kTank, 46.0f, 40.0f));
  EXPECT_TRUE(shore.Stands(kTank, 47.0f, 40.0f));
  EXPECT_FALSE(shore.Stands(kShip, 12.0f, 40.0f));
  EXPECT_TRUE(shore.Stands(kSub, 12.0f, 40.0f)) << "under the pier";
  shore.Put(kSub, 2u, 20.0f, 20.0f, moho::LAYER_Water);
  shore.View();
  EXPECT_FALSE(shore.Stands(kSub, 12.0f, 40.0f)) << "surfaced it doesn't fit there";
}

/**
 * A ship sent far inland on a long coast: the search gives up on the way, and the server's ship may go another one.
 */
TEST(
  GuessRoute,
  AWayThatDoesNotReachThePointIsUnsure
)
{
  using scfa::remote::client::ERouteResult;
  const auto sent = [](const std::uint32_t side, const float toX) {
    SShore shore{side};
    std::vector<std::array<float, 2>> way;
    const auto result =
      shore.guesser.Guess(shore.map, shore.rebuilder, shore.beat, kShip, 16.0f, 20.0f, toX, 20.0f, way);
    return std::pair{result, shore.guesser.WayUnsure(shore.rebuilder, kShip, 16.0f, 20.0f, way)};
  };
  EXPECT_EQ(sent(256u, 50.0f), (std::pair{std::optional{ERouteResult::Partial}, true}));
  EXPECT_EQ(sent(64u, 50.0f), (std::pair{std::optional{ERouteResult::Nearest}, true})) << "the whole coast searched";
  EXPECT_EQ(sent(256u, 20.0f), (std::pair{std::optional{ERouteResult::Straight}, false}));
}

/**
 * A large army sent far off: each unit's search alone takes milliseconds, and all of them run on the click.
 */
TEST(
  GuessRoute,
  AnArmysSearchesAreCutShortAfterTheFirstFew
)
{
  using scfa::remote::client::ERouteResult;
  SShore shore;
  std::vector<std::array<float, 2>> way;
  const auto searchedOut = [&](const std::uint64_t view) {
    std::int32_t whole = 0;
    for (std::int32_t n = 0; n < 200; ++n) {
      const auto result = shore.guesser.Guess(shore.map, shore.rebuilder, view, kShip, 16.0f, 20.0f, 50.0f, 20.0f, way);
      EXPECT_FALSE(way.empty());
      whole += result == ERouteResult::Nearest ? 1 : 0;
    }
    return whole;
  };
  const std::int32_t first = searchedOut(shore.beat);
  EXPECT_GE(first, 5);
  EXPECT_LE(first, 30);
  EXPECT_EQ(searchedOut(shore.beat + 1u), first) << "the next view's orders are searched again";
}

/**
 * The structures are taken again only every ten views: with a large army that is the check's cost.
 */
TEST(
  GuessRoute,
  AStructureGoneOrNewIsNoticedWithinTenViews
)
{
  SShore shore;
  ASSERT_FALSE(shore.Stands(kTank, 44.0f, 40.0f));
  shore.Put(kFactory, 4u, 44.0f, 40.0f, moho::LAYER_Land, true);
  shore.View();
  EXPECT_FALSE(shore.Stands(kTank, 44.0f, 40.0f));
  for (std::int32_t n = 0; n < 10; ++n) {
    shore.View();
  }
  EXPECT_TRUE(shore.Stands(kTank, 44.0f, 40.0f));
  shore.Put(kFactory + 7u, 4u, 44.0f, 30.0f, moho::LAYER_Land);
  for (std::int32_t n = 0; n < 11; ++n) {
    shore.View();
  }
  EXPECT_FALSE(shore.Stands(kTank, 44.0f, 30.0f));
}
