// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/containers/Map.h"
#include "scfa/core/containers/SortedVectorMap.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>

namespace
{
  /**
   * A cell of the threat map holds its blips in this map on 64 bits and in the tree on 32: both have the same blips in
   * the same order after each step.
   */
  TEST(
    SortedVectorMap,
    HoldsThePairsOfTheTreeInItsOrder
  )
  {
    std::mt19937 random(1087);
    scfa::core::SortedVectorMap<std::uint32_t, float> sorted;
    fa::map<std::uint32_t, float> tree;
    for (int step = 0; step < 20000; ++step) {
      const std::uint32_t key = random() % 97u;
      switch (random() % 4u) {
      case 0u:
      case 1u:
        sorted[key] += static_cast<float>(step);
        tree[key] += static_cast<float>(step);
        break;
      case 2u: {
        const auto at = sorted.find(key);
        const auto same = tree.find(key);
        ASSERT_EQ(at == sorted.end(), same == tree.end());
        if (at != sorted.end()) {
          const auto next = sorted.erase(at);
          const auto after = tree.erase(same);
          ASSERT_EQ(next == sorted.end(), after == tree.end());
          if (after != tree.end()) {
            ASSERT_EQ(next->first, after->first);
          }
        }
        break;
      }
      default:
        ASSERT_EQ(sorted.lower_bound(key) == sorted.end(), tree.lower_bound(key) == tree.end());
        if (random() % 500u == 0u) {
          sorted.clear();
          tree.clear();
        }
        break;
      }
      ASSERT_EQ(sorted.size(), tree.size());
      auto node = tree.begin();
      for (const auto& [id, value] : sorted) {
        ASSERT_EQ(id, node->first);
        ASSERT_EQ(value, node->second);
        ++node;
      }
    }
  }

  TEST(
    SortedVectorMap,
    TakesALoadedTreeInItsOrder
  )
  {
    fa::map<std::uint32_t, float> tree;
    for (std::uint32_t id = 50u; id != 0u; --id) {
      tree[id * 7u % 53u] = static_cast<float>(id);
    }
    scfa::core::SortedVectorMap<std::uint32_t, float> sorted;
    sorted.reserve(tree.size());
    for (const auto& [id, value] : tree) {
      sorted.push_back_sorted(id, value);
    }
    ASSERT_EQ(sorted.size(), tree.size());
    for (const auto& [id, value] : tree) {
      const auto at = sorted.find(id);
      ASSERT_NE(at, sorted.end());
      EXPECT_EQ(at->second, value);
    }
  }
} // namespace
