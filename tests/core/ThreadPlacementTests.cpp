// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: core sorting for ThreadPlacement on hybrid and dual-CCD CPUs.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "moho/core/ThreadPlacement.h"

namespace
{
  [[nodiscard]] std::vector<std::uint8_t> SortCpuOrder(
    std::vector<moho::SPlacementCoreRank> cores
  )
  {
    std::stable_sort(cores.begin(), cores.end(), moho::PreferCoreForPlacement);
    std::vector<std::uint8_t> order;
    order.reserve(cores.size());
    for (const moho::SPlacementCoreRank& core : cores) {
      order.push_back(core.mFirstCpu);
    }
    return order;
  }

  [[nodiscard]] std::vector<moho::SPlacementCoreRank> MakeUltra7265K(
    const std::uint8_t firstCpu
  )
  {
    constexpr std::uint64_t kL3 = 30u * 1024u * 1024u;
    std::vector<moho::SPlacementCoreRank> cores;
    for (std::uint8_t cpu = firstCpu; cpu < 20u; ++cpu) {
      const bool isP = cpu <= 1u || (cpu >= 6u && cpu <= 9u) || cpu >= 18u;
      cores.push_back({
        .mNode = 0u,
        .mEfficiencyClass = isP ? std::uint8_t{1} : std::uint8_t{0},
        .mL3CacheBytes = kL3,
        .mL3Domain = 0u,
        .mGroup = 0u,
        .mFirstCpu = cpu,
      });
    }
    return cores;
  }
} // namespace

TEST(
  ThreadPlacementOrder,
  IntelHybridInterleavedPlacesPCoresFirstAndCore0LastAmongPCores
)
{
  const std::vector<std::uint8_t> expected = {1, 6, 7, 8, 9, 18, 19, 0, 2, 3, 4, 5, 10, 11, 12, 13, 14, 15, 16, 17};
  EXPECT_EQ(SortCpuOrder(MakeUltra7265K(0u)), expected);
}

TEST(
  ThreadPlacementOrder,
  IntelHybridWithCore0MaskedOutDoesNotDemoteFirstRemainingPCore
)
{
  const std::vector<std::uint8_t> expected = {6, 7, 8, 9, 18, 19, 2, 3, 4, 5, 10, 11, 12, 13, 14, 15, 16, 17};
  EXPECT_EQ(SortCpuOrder(MakeUltra7265K(2u)), expected);
}

TEST(
  ThreadPlacementOrder,
  DualCcdX3DPlacesLargerL3CacheDomainFirst
)
{
  constexpr std::uint64_t kVCache = 96u * 1024u * 1024u;
  constexpr std::uint64_t kStdCache = 32u * 1024u * 1024u;

  std::vector<moho::SPlacementCoreRank> reversed;
  for (std::uint8_t cpu = 0u; cpu < 16u; ++cpu) {
    const bool vcache = cpu >= 8u;
    reversed.push_back({
      .mNode = 0u,
      .mEfficiencyClass = 0u,
      .mL3CacheBytes = vcache ? kVCache : kStdCache,
      .mL3Domain = vcache ? 1u : 0u,
      .mGroup = 0u,
      .mFirstCpu = cpu,
    });
  }
  const std::vector<std::uint8_t> expectedReversed = {8, 9, 10, 11, 12, 13, 14, 15, 1, 2, 3, 4, 5, 6, 7, 0};
  EXPECT_EQ(SortCpuOrder(reversed), expectedReversed);

  std::vector<moho::SPlacementCoreRank> forward;
  for (std::uint8_t cpu = 0u; cpu < 16u; ++cpu) {
    const bool vcache = cpu < 8u;
    forward.push_back({
      .mNode = 0u,
      .mEfficiencyClass = 0u,
      .mL3CacheBytes = vcache ? kVCache : kStdCache,
      .mL3Domain = vcache ? 0u : 1u,
      .mGroup = 0u,
      .mFirstCpu = cpu,
    });
  }
  const std::vector<std::uint8_t> expectedForward = {1, 2, 3, 4, 5, 6, 7, 0, 8, 9, 10, 11, 12, 13, 14, 15};
  EXPECT_EQ(SortCpuOrder(forward), expectedForward);
}

TEST(
  ThreadPlacementOrder,
  EqualEfficiencyAndL3GroupsByDomainThenNuma
)
{
  const std::vector<moho::SPlacementCoreRank> cores = {
    {.mNode = 1, .mEfficiencyClass = 0, .mL3CacheBytes = 96u << 20, .mL3Domain = 2, .mGroup = 0, .mFirstCpu = 8},
    {.mNode = 0, .mEfficiencyClass = 0, .mL3CacheBytes = 32u << 20, .mL3Domain = 1, .mGroup = 0, .mFirstCpu = 4},
    {.mNode = 0, .mEfficiencyClass = 0, .mL3CacheBytes = 32u << 20, .mL3Domain = 0, .mGroup = 0, .mFirstCpu = 0},
    {.mNode = 0, .mEfficiencyClass = 0, .mL3CacheBytes = 32u << 20, .mL3Domain = 1, .mGroup = 0, .mFirstCpu = 5},
    {.mNode = 0, .mEfficiencyClass = 0, .mL3CacheBytes = 32u << 20, .mL3Domain = 0, .mGroup = 0, .mFirstCpu = 1},
  };
  const std::vector<std::uint8_t> expected = {1, 0, 4, 5, 8};
  EXPECT_EQ(SortCpuOrder(cores), expected);
}

TEST(
  ThreadPlacementOrder,
  UniformCpuPreservesCore0LastOrdering
)
{
  std::vector<moho::SPlacementCoreRank> cores;
  for (std::uint8_t cpu = 0u; cpu < 8u; ++cpu) {
    cores.push_back({.mFirstCpu = cpu});
  }
  const std::vector<std::uint8_t> expected = {1, 2, 3, 4, 5, 6, 7, 0};
  EXPECT_EQ(SortCpuOrder(cores), expected);
}
