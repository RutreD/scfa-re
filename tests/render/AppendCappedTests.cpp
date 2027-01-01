// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// AppendCapped (src/moho/render/font/AppendCapped.h): the interface's bulk copy of a retained string's quads
// (ui_BulkReplay) flushes the frame's list at the same quad as adding them one at a time.

#include <cstddef>
#include <numeric>
#include <span>
#include <vector>
#include <gtest/gtest.h>

#include "moho/render/font/AppendCapped.h"

namespace
{
  struct Outcome
  {
    std::vector<std::vector<int>> flushed;
    std::vector<int> pending;
  };

  /**
   * One item at a time, flushing before an item that finds `cap` pending.
   */
  Outcome OneByOne(
    const std::size_t already,
    const std::vector<int>& items,
    const std::size_t cap
  )
  {
    Outcome run;
    run.pending.resize(already, -1);
    for (const int item : items) {
      if (run.pending.size() >= cap) {
        run.flushed.push_back(run.pending);
        run.pending.clear();
      }
      run.pending.push_back(item);
    }
    return run;
  }

  Outcome Bulk(
    const std::size_t already,
    const std::vector<int>& items,
    const std::size_t cap
  )
  {
    Outcome run;
    run.pending.resize(already, -1);
    moho::AppendCapped(run.pending, std::span<const int>(items), cap, [&run] {
      run.flushed.push_back(run.pending);
      run.pending.clear();
    });
    return run;
  }
} // namespace

// Every pending count from empty to full and every list length up to the cap: the same flushes, the same rest.
TEST(
  AppendCapped,
  FlushesAtTheSameItemAsOneByOne
)
{
  constexpr std::size_t kCap = 8;
  for (std::size_t already = 0; already <= kCap; ++already) {
    for (std::size_t count = 0; count <= kCap; ++count) {
      std::vector<int> items(count);
      std::iota(items.begin(), items.end(), 0);
      const Outcome expected = OneByOne(already, items, kCap);
      const Outcome got = Bulk(already, items, kCap);
      EXPECT_EQ(got.flushed, expected.flushed) << "pending " << already << ", items " << count;
      EXPECT_EQ(got.pending, expected.pending) << "pending " << already << ", items " << count;
    }
  }
}

/**
 * An empty list changes nothing, even with the list full.
 */
TEST(
  AppendCapped,
  NothingToAddNeverFlushes
)
{
  const Outcome got = Bulk(8, {}, 8);
  EXPECT_TRUE(got.flushed.empty());
  EXPECT_EQ(got.pending.size(), 8u);
}
