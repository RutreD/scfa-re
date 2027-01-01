// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <algorithm>

#include "moho/particles/MovementDust.h"
#include "moho/particles/MovementDustProfile.h"

namespace moho::movementdust
{
  TEST(
    MovementDust,
    ShorelineSpansTwoSurfaces
  )
  {
    EXPECT_FALSE(Wet(17.5f, 17.5f));
    EXPECT_FALSE(Wet(17.5f, 17.49f));
    EXPECT_TRUE(Wet(17.5f, 17.44f));
    EXPECT_EQ(WaterMode(true, false, false, true, false, 0), WaterContact::None);
    EXPECT_EQ(WaterMode(true, false, false, true, true, .55f), WaterContact::Feet);
    EXPECT_EQ(WaterMode(true, false, false, false, true, .25f), WaterContact::Feet);
    EXPECT_EQ(WaterMode(true, false, false, false, true, .55f), WaterContact::Hull);
    EXPECT_EQ(WaterMode(false, false, false, false, true, .12f), WaterContact::Hull);
    EXPECT_EQ(WaterMode(false, false, true, false, true, .12f), WaterContact::None);
    EXPECT_EQ(WaterMode(true, false, false, false, true, 1.f), WaterContact::None);
    EXPECT_EQ(WaterMode(false, false, false, false, true, 1.2f), WaterContact::None);
    EXPECT_EQ(WaterMode(false, true, false, false, true, 0), WaterContact::Hover);
  }

  TEST(
    MovementDust,
    ShipWakeComplementsExistingArms
  )
  {
    EXPECT_EQ(WakeArm("BackWake") | WakeArm("LeftFrontWake") | WakeArm("RightFrontWake"), 7u);
    EXPECT_EQ(WakeArm("BackWake") | WakeArm("BackWake"), 4u);
    EXPECT_EQ(WakeArm("Idle"), 0u);
    EXPECT_FLOAT_EQ(FoamCount(0, .4f, 0.f, 100), 0.f);
    EXPECT_FLOAT_EQ(FoamCount(.28f, .4f, -1.f, 100), FoamCount(.28f, .4f, 0.f, 100));
    EXPECT_LT(FoamCount(.28f, .4f, 1.f, 100), FoamCount(.28f, .4f, 0.f, 100));
    EXPECT_LE(FoamCount(8.f, .24f, 0.f, 200), 2.4f);
    EXPECT_GT(FoamCount(.28f, .4f, 1.f, 150), FoamCount(.28f, .4f, 1.f, 50));
  }

  TEST(
    MovementDust,
    WaterlineMatchesScaledModel
  )
  {
    std::string_view last;
    for (const auto& item : kSections) {
      SCOPED_TRACE(item.mesh);
      ASSERT_GT(item.mesh, last);
      ASSERT_NE(Tune(item.mesh), nullptr);
      last = item.mesh;
      auto section = WaterSection(last);
      EXPECT_FLOAT_EQ(section.middle, item.middle);
      EXPECT_FLOAT_EQ(section.upper, item.upper);
      EXPECT_GT(section.middle, 0.f);
      EXPECT_LE(section.middle, 1.f);
      EXPECT_GT(section.upper, 0.f);
      EXPECT_LE(section.upper, 1.f);
    }
    EXPECT_FLOAT_EQ(WaterSection("unlisted").upper, .48f);
  }

  TEST(
    MovementDust,
    OneSocketPerFoot
  )
  {
    const int parent[] = {-1, 0, 1, 2, 3, 4, 0, 6, 7};
    int rank[] = {
      0,
      ContactRank("leg01_b01"),
      ContactRank("leg01_b02"),
      ContactRank("ankle_1"),
      ContactRank("left_footfall"),
      ContactRank("left_toe"),
      ContactRank("leg_2"),
      ContactRank("leg_2_lower"),
      ContactRank("right_footfall")
    };
    DropUpperLinks(rank, [&](std::size_t i) {
      return parent[i];
    });
    EXPECT_EQ(rank[4], 6);
    EXPECT_EQ(rank[8], 6);
    EXPECT_EQ(
      std::count_if(
        std::begin(rank),
        std::end(rank),
        [](int v) {
      return v != 0;
    }
      ),
      2
    );
    EXPECT_EQ(ContactRank("leg_turret_01"), 0);
    EXPECT_GT(ContactRank("kickup01"), ContactRank("exhaust"));
    int plain[] = {0, 3, 3, 4, 4};
    DropUpperLinks(plain, [&](std::size_t i) {
      return parent[i];
    });
    EXPECT_EQ(plain[4], 4);
    EXPECT_EQ(plain[1] + plain[2] + plain[3], 0);
    EXPECT_FALSE(FinishingStep(.001f));
    EXPECT_TRUE(FinishingStep(.04f));
  }

  TEST(
    MovementDust,
    WalkersHaveSeparateAnimatedAnchors
  )
  {
    for (const auto& layout : kLayouts) {
      if (!layout.walking)
        continue;
      SCOPED_TRACE(layout.mesh);
      ASSERT_GE(layout.count, 2u);
      ASSERT_LE(layout.first + layout.count, std::size(kOutlets));
      for (unsigned i = 0; i < layout.count; ++i) {
        const std::string_view bone = kOutlets[layout.first + i].bone;
        EXPECT_FALSE(bone.empty());
        for (unsigned j = 0; j < i; ++j)
          EXPECT_NE(bone, kOutlets[layout.first + j].bone);
      }
    }
  }

  TEST(
    MovementDust,
    PlantAndSwing
  )
  {
    EXPECT_EQ(StrideTicks(0, 1, true, 0.f), 0);
    const int hold = StrideTicks(0, 1, true, .01f);
    EXPECT_GT(StrideTicks(hold, 8, true, 0.f), 0);
    EXPECT_EQ(StrideTicks(hold, 9, true, 0.f), 0);
    EXPECT_EQ(StrideTicks(hold, 1, false, .01f), 0);
  }

  TEST(
    MovementDust,
    AnotherArmysWalkerKeepsItsStrideWhileTheHullHolds
  )
  {
    // One correction of a standing unit starts nothing.
    EXPECT_FALSE(Travels(false, true, false, 0));
    // Two steps that agree do, and the hold after them goes on with the stride until it has run out.
    int stride = StrideTicks(0, 1, Travels(false, true, true, 0), .01f);
    int held = 0;
    while (Travels(false, true, false, stride)) {
      stride = StrideTicks(stride, 1, true, 0.f);
      ++held;
    }
    EXPECT_EQ(held, 9);
    // The player's own unit goes by its state alone.
    EXPECT_FALSE(Travels(false, false, true, 9));
    EXPECT_TRUE(Travels(true, false, false, 0));
  }

  TEST(
    MovementDust,
    PackedRunKeepsManualParticlesAndOtherSourcesInOrder
  )
  {
    // Index 7 shares the same emitter and bone as stock particles 4 and 12.
    // An alias has merged the effects into a run starting partway through the buffer.
    const std::uint32_t order[] = {0, 1, 4, 7, 8, 12, 14, 2, 3};
    const std::uint32_t hide[] = {4, 12};
    const auto run = std::span(order).subspan(2, 5);
    std::vector<std::uint32_t> kept;
    KeepPackedParticles(run, hide, [&](std::size_t i) {
      kept.push_back(run[i]);
    });
    EXPECT_EQ(kept, (std::vector<std::uint32_t>{7, 8, 14}));
    kept.clear();
    KeepPackedParticles(run, {}, [&](std::size_t i) {
      kept.push_back(run[i]);
    });
    EXPECT_EQ(kept, (std::vector<std::uint32_t>{4, 7, 8, 12, 14}));
    KeepPackedParticles(run, run, [&](std::size_t) {
      FAIL();
    });
  }

  TEST(
    MovementDust,
    OtherArmiesUnitsAreNamedByTheIdsTheyAreDrawnBy
  )
  {
    struct Source
    {
      std::size_t index;
      std::int32_t entity;
    };
    // 7 is one's own, 20 is drawn as the marker 900, and 30 isn't drawn at all.
    std::vector<Source> sources{{0, 7}, {1, 20}, {2, 30}, {4, 20}, {9, 7}};
    int asked = 0;
    NameAsDrawn(sources, [&](const std::int32_t id) {
      ++asked;
      return id == 7 ? 7 : id == 20 ? 900 : -1;
    });
    ASSERT_EQ(sources.size(), 4U);
    EXPECT_EQ(sources[0].entity, 7);
    EXPECT_EQ(sources[1].entity, 900);
    EXPECT_EQ(sources[2].entity, 900);
    EXPECT_EQ(sources[2].index, 4U) << "in the particles' order still";
    EXPECT_EQ(sources[3].entity, 7);
    EXPECT_EQ(asked, 3) << "each unit is looked up once a beat";
  }

  TEST(
    MovementDust,
    SlowFramesCanStartAndContinueAContactWithoutCatchingUp
  )
  {
    for (int elapsed : {4, 6, 7, 10}) {
      EXPECT_FALSE(StartOver(elapsed, 1.2f, 2.f));
      EXPECT_EQ(ContactTicks(elapsed), 1);
    }
    EXPECT_EQ(ContactTicks(2), 2);
    EXPECT_EQ(ContactTicks(3), 3);
    EXPECT_TRUE(StartOver(7, 200.f, 2.f));
    EXPECT_TRUE(StartOver(50, 1.2f, 2.f));
  }

  TEST(
    MovementDust,
    FollowsOnlyContinuousVisibleTravel
  )
  {
    EXPECT_FALSE(ContinuesTravel(.3f, .01f, 0.f, 0.f));
    EXPECT_FALSE(ContinuesTravel(0.f, 0.f, .3f, .01f));
    EXPECT_FALSE(ContinuesTravel(-.2f, 0.f, .3f, .01f));
    EXPECT_TRUE(ContinuesTravel(.3f, .01f, .31f, .02f));
    EXPECT_TRUE(ContinuesTravel(.01f, -.26f, .16f, -.18f));
  }

  TEST(
    MovementDust,
    KeepsOtherEmitters
  )
  {
    EXPECT_TRUE(GroundGroup("/effects/emitters/tt_snowy01_groundkickup02_01_emit.bp"));
    EXPECT_FALSE(GroundGroup("tt_vegetation03_footfall01_02"));
    EXPECT_FALSE(GroundGroup("/mods/other/tt_snowy01_groundkickup02_01_emit.bp"));
    EXPECT_FALSE(GroundGroup("tt_snowy01_shoreline01_01"));
    EXPECT_FALSE(GroundGroup("tt_dirt02_impact_01"));
    EXPECT_FALSE(GroundGroup("water_move_churn_01"));
    EXPECT_FALSE(GroundGroup(""));
  }

  TEST(
    MovementDust,
    ModelAttachmentsAreBounded
  )
  {
    std::string_view previous;
    for (const auto& layout : kLayouts) {
      EXPECT_LT(previous, layout.mesh);
      EXPECT_EQ(Tune(layout.mesh), &layout);
      EXPECT_GT(layout.scale, 0.f);
      ASSERT_GT(layout.count, 0U);
      ASSERT_LE(layout.count, static_cast<unsigned>(kMaxContacts));
      ASSERT_LE(layout.first + layout.count, std::size(kOutlets));
      for (unsigned i = 0; i < layout.count; ++i) {
        EXPECT_GT(kOutlets[i + layout.first].radius, 0.f);
      }
      previous = layout.mesh;
    }
    EXPECT_EQ(Tune("/units/UEL0201/UEL0201_mesh.bp"), Tune("uel0201"));
    EXPECT_EQ(Tune("new_vehicle_mesh"), nullptr);
  }

  TEST(
    MovementDust,
    ReusedColoursKeepTheirOwnTiming
  )
  {
    EXPECT_EQ(&ForTerrain(154), &ForTerrain(5));
    EXPECT_EQ(&ForTerrain(158), &ForTerrain(81));
    EXPECT_EQ(ForTerrain(401).row, 202);
    EXPECT_EQ(ForTerrain(401).duration, ForTerrain(1).duration);
    EXPECT_NE(ForTerrain(401).duration, ForTerrain(202).duration);
    EXPECT_EQ(ForTerrain(-1).code, 1);
    EXPECT_EQ(ForTerrain(0).code, 1);
    EXPECT_EQ(ForTerrain(4096).code, 1);
  }

  TEST(
    MovementDust,
    RatesAndLifetimes
  )
  {
    for (const auto& surface : kSoil) {
      EXPECT_EQ(&ForTerrain(surface.code), &surface);
      ASSERT_LT(surface.row, 512);
      for (const auto& model : kLayouts) {
        const auto p = Adjust(surface, model.timing, Cloud);
        ASSERT_GT(p.life - .5f * p.spread, 0.f);
        ASSERT_GT(p.rate, 0.f);
        ASSERT_LT(p.rate, 20.f);
      }
    }
  }
  TEST(
    MovementDust,
    BudgetUsesGrowthBeforeReducingCoverage
  )
  {
    // At 4,096 live buffers the growable world pool still has 12,288 left.
    EXPECT_EQ(Budget(16384, 16384, 0), Budget(12288, 16384, 100));
    EXPECT_GT(Budget(1100, 16384, 100), 0);
    EXPECT_LT(Budget(1100, 16384, 100), Budget(12288, 16384, 100));
    EXPECT_EQ(Budget(1040, 16384, 100), 0);
    EXPECT_EQ(Budget(350, 400, 100), 0);
    EXPECT_EQ(Budget(32, 400, 0), 0);
    EXPECT_EQ(Budget(16384, 16384, 2048), 0);
    EXPECT_EQ(Budget(0, 0, 0), 0);
    for (const auto capacity : {400u, 16384u}) {
      int previous = 0;
      for (unsigned available = 0; available <= capacity; ++available) {
        const int quota = Budget(available, capacity, 12);
        ASSERT_GE(quota, previous);
        ASSERT_LE(quota, static_cast<int>(64 * kSlots));
        if (quota > 0)
          ASSERT_LT(quota / static_cast<int>(kSlots) + static_cast<int>(kLanes), static_cast<int>(available));
        previous = quota;
      }
    }
  }

  TEST(
    MovementDust,
    OneBusyStrideStillFitsWithoutTakingTheWorldReserve
  )
  {
    // A screen of walkers used 1,912 dust buffers just before a beat that needed about 4,500 particles.
    EXPECT_GE(Budget(11000, 16384, 1912), 4500);
    EXPECT_EQ(Budget(8191, 16384, 1912), 3466);
    EXPECT_EQ(Budget(1100, 16384, 1912), 275);
    EXPECT_EQ(Budget(4096, 4096, 900), 3066);
    for (const unsigned available : {8191u, 8192u, 11000u}) {
      int previous = 12800;
      for (unsigned held = 0; held <= 2048; ++held) {
        const int quota = Budget(available, 16384, held);
        ASSERT_LE(quota, previous);
        if (quota > 0) {
          const auto needed = (static_cast<std::size_t>(quota) + kSlots - 1) / kSlots + kLanes;
          ASSERT_LE(held + needed, 2048U);
          ASSERT_LE(needed + 1024U, available);
        }
        previous = quota;
      }
    }
  }

  TEST(
    MovementDust,
    IgnoreCorrectionsAndNeverBridgeLostSight
  )
  {
    EXPECT_TRUE(StartOver(1, 144.f, 4.f));
    EXPECT_TRUE(StartOver(11, .01f, 4.f));
    EXPECT_TRUE(StartOver(0, .01f, 4.f));
    EXPECT_FALSE(StartOver(1, .16f, 4.f));
    EXPECT_FALSE(StartOver(1, 0.f, 4.f));
  }

  TEST(
    MovementDust,
    IconFadeBelongsToTheViewingCamera
  )
  {
    EXPECT_FALSE(AtIcons(89, 130, 240));
    EXPECT_TRUE(AtIcons(130, 130, 240));
    EXPECT_TRUE(AtIcons(95, 130, 90));
    EXPECT_TRUE(AtIcons(100, 0, 90));
  }

  TEST(
    MovementDust,
    OnlyListedLandKickupGroups
  )
  {
    EXPECT_EQ(GroundGroup("tt_dirt02_groundkickup01_01_emit.bp"), 1);
    EXPECT_EQ(GroundGroup("tt_dirt05_groundkickup04_01"), 4);
    EXPECT_EQ(GroundGroup("tt_dirt05_groundkickup04_01_emit"), 4);
    EXPECT_EQ(GroundGroup("tt_dirt05_groundkickup04_01_emit.bp.other"), 0);
    EXPECT_EQ(GroundGroup("tt_dirt05_groundkickup04_00_emit.bp"), 0);
    EXPECT_EQ(GroundGroup("tt_dirt05_groundkickup01_01_impact"), 0);
    EXPECT_EQ(GroundGroup("tt_dirt05_footfall01_01_emit.bp"), 0);
    EXPECT_EQ(GroundGroup("tt_other/tt_dirt05_groundkickup01_01_emit.bp"), 0);
  }

} // namespace moho::movementdust
