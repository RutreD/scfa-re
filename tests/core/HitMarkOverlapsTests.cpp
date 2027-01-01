// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which craters' ground overlaps (HitMarkOverlaps.h): the search the crater pass joins craters by.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/HitMarkOverlaps.h"

/**
 * The grid search for overlapping marks lists what trying every pair lists: a shelled field's dense heap of small
 * craters, the wider patches of burnt ground, distant marks that stretch the grid and marks that take no part.
 */
TEST(
  HitMarkOverlaps,
  TheGridListsWhatEveryPairLists
)
{
  std::mt19937 random(20261224U);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  for (const float spread : {1.0f, 40.0f}) {
    std::vector<moho::HitMarkDisc> discs;
    for (int i = 0; i < 900; ++i) {
      const bool distant = i % 150 == 149;
      const float radius = i % 40 == 0 ? 6.0f + 2.0f * unit(random) : 0.3f + 2.0f * unit(random);
      const float x = distant ? 3000.0f * unit(random) : 500.0f + 60.0f * spread * unit(random);
      const float z = distant ? 3000.0f * unit(random) : 400.0f + 40.0f * spread * unit(random);
      discs.push_back({x, z, radius, i % 25 == 7 ? 0.0f : 2.0f * radius, i % 40 == 0});
    }
    constexpr std::size_t kMost = 12U;
    std::vector<std::uint32_t> starts;
    std::vector<std::uint32_t> listed;
    moho::HitMarkOverlaps(discs, kMost, starts, listed);
    ASSERT_EQ(starts.size(), discs.size() + 1U);
    std::size_t pairs = 0U;
    for (std::size_t i = 0U; i < discs.size(); ++i) {
      std::vector<std::pair<float, std::uint32_t>> every;
      for (std::size_t j = 0U; j < discs.size() && discs[i].reach > 0.0f; ++j) {
        const float dx = discs[j].x - discs[i].x;
        const float dz = discs[j].z - discs[i].z;
        const float both = discs[i].reach + discs[j].reach;
        if (j != i && discs[j].wide == discs[i].wide && discs[j].reach > 0.0f && dx * dx + dz * dz < both * both) {
          every.emplace_back((dx * dx + dz * dz) / (discs[j].radius * discs[j].radius), static_cast<std::uint32_t>(j));
        }
      }
      std::sort(every.begin(), every.end());
      every.resize(std::min(every.size(), kMost));
      ASSERT_EQ(starts[i + 1U] - starts[i], every.size()) << "disc " << i << " spread " << spread;
      for (std::size_t k = 0U; k < every.size(); ++k) {
        ASSERT_EQ(listed[starts[i] + k], every[k].second) << "disc " << i << " place " << k << " spread " << spread;
      }
      pairs += every.size();
    }
    if (spread == 1.0f) {
      EXPECT_GT(pairs, 5000U) << "the heap is dense enough to test the search";
    } else {
      EXPECT_GT(pairs, 20U);
    }
    EXPECT_EQ(starts.back(), listed.size());
  }
  // nothing to list: no disc, one disc, and two that take no part
  std::vector<std::uint32_t> starts;
  std::vector<std::uint32_t> listed;
  moho::HitMarkOverlaps({}, 12U, starts, listed);
  EXPECT_EQ(starts.size(), 1U);
  moho::HitMarkOverlaps({{1.0f, 1.0f, 1.0f, 2.0f}}, 12U, starts, listed);
  EXPECT_TRUE(listed.empty());
  moho::HitMarkOverlaps({{1.0f, 1.0f, 1.0f, 0.0f}, {1.5f, 1.0f, 1.0f, 0.0f}}, 12U, starts, listed);
  EXPECT_TRUE(listed.empty());
  EXPECT_EQ(starts.size(), 3U);
}

/**
 * Each blast puts the crater and the scorch at the same point. Even with only one slot, each must find the other
 * blast's mark of its own kind.
 */
TEST(
  HitMarkOverlaps,
  WideScorchesAndCratersKeepSeparateNeighbours
)
{
  std::vector<std::uint32_t> starts;
  std::vector<std::uint32_t> listed;
  moho::HitMarkOverlaps({{0, 0, 3, 6}, {0, 0, 6, 12, true}, {5, 0, 3, 6}, {5, 0, 6, 12, true}}, 1U, starts, listed);
  EXPECT_EQ(starts, (std::vector<std::uint32_t>{0, 1, 2, 3, 4}));
  EXPECT_EQ(listed, (std::vector<std::uint32_t>{2, 3, 0, 1}));
}

/**
 * A mark laid at no place at all, or far off any map (a script's decal with a broken position), takes no part and
 * breaks nothing: the grid is sized from positions.
 */
TEST(
  HitMarkOverlaps,
  AMarkAtNoPlaceTakesNoPart
)
{
  const float nowhere = std::numeric_limits<float>::quiet_NaN();
  const float endless = std::numeric_limits<float>::infinity();
  const float farOff = 3.0e38f;
  const std::vector<moho::HitMarkDisc> discs = {
    {nowhere, 1.0f, 1.0f, 2.0f},
    {endless, 1.0f, 1.0f, 2.0f},
    {1.0f, -endless, 1.0f, 2.0f},
    {1.0f, 1.0f, 1.0f, endless},
    {1.0f, 1.0f, 1.0f, 2.0f},
    {1.5f, 1.0f, 1.0f, 2.0f},
    {2.0f, 1.0f, nowhere, 2.0f},
    {2.0f, 1.0f, 0.0f, 2.0f},
    {farOff, 1.0f, 1.0f, 2.0f},
    {-farOff, 1.0f, 1.0f, 2.0f},
    {1.0f, farOff, 1.0f, 2.0f},
    {1.0f, 1.0f, 1.0f, farOff},
    {1.0f, 1.0f, 1.0f, nowhere},
  };
  std::vector<std::uint32_t> starts;
  std::vector<std::uint32_t> listed;
  moho::HitMarkOverlaps(discs, 12U, starts, listed);
  ASSERT_EQ(starts.size(), discs.size() + 1U);
  ASSERT_EQ(listed.size(), 2U) << "only the two whole marks list each other";
  EXPECT_EQ(listed[starts[4]], 5U);
  EXPECT_EQ(listed[starts[5]], 4U);
}

/**
 * Of a mark's listed neighbours the nearest ones in view are taken: those out of view, however near, cost no place.
 */
TEST(
  HitMarkOverlaps,
  NeighboursOutOfViewLeaveTheirPlacesToThoseInView
)
{
  std::vector<std::uint32_t> listed;
  for (std::uint32_t i = 0U; i < 20U; ++i) {
    listed.push_back(i);
  }
  std::vector<std::int32_t> placeOf(18U, -1); // the marks 18 and 19 came after the lists were made
  placeOf[13] = 7;
  placeOf[15] = 3;
  placeOf[17] = 9;
  float out[12]{};
  EXPECT_EQ(moho::HitMarkNeighboursInView(listed.data(), listed.data() + listed.size(), placeOf, 12U, out), 3U);
  EXPECT_EQ(out[0], 7.0f);
  EXPECT_EQ(out[1], 3.0f);
  EXPECT_EQ(out[2], 9.0f);
  EXPECT_EQ(moho::HitMarkNeighboursInView(listed.data(), listed.data() + listed.size(), placeOf, 2U, out), 2U);
  EXPECT_EQ(moho::HitMarkNeighboursInView(listed.data(), listed.data(), placeOf, 12U, out), 0U);
}
