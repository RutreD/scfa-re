// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The gathered draws of ren_TrailBatch (src/moho/particles/TrailGather.h) show every live trail segment once, in the
// order of one draw for each buffer: the shared indices draw the last segment of a sheet or buffer first.

#include <cstddef>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "moho/particles/TrailGather.h"

namespace
{
  using moho::TrailRun;
  constexpr std::uint32_t kEmpty = ~0U;

  /**
   * Segment `at` of buffer `buffer` as one number.
   */
  [[nodiscard]] std::uint32_t Segment(
    const std::size_t buffer,
    const std::uint32_t at
  )
  {
    return static_cast<std::uint32_t>(buffer) * 1000U + at;
  }

  [[nodiscard]] std::vector<std::uint32_t> DrawnOneByOne(
    const std::vector<TrailRun>& runs
  )
  {
    std::vector<std::uint32_t> drawn;
    for (std::size_t buffer = 0U; buffer < runs.size(); ++buffer) {
      for (std::uint32_t i = runs[buffer].count; i > 0U; --i) {
        drawn.push_back(Segment(buffer, runs[buffer].first + i - 1U));
      }
    }
    return drawn;
  }

  struct Gathered
  {
    std::vector<std::uint32_t> drawn;
    std::vector<std::uint32_t> sheets; // segments of each
    bool done = false;
  };

  [[nodiscard]] Gathered Gather(
    const std::vector<TrailRun>& runs,
    const std::uint32_t capacity,
    const std::size_t sheetsAtMost = 1000U
  )
  {
    Gathered result;
    std::vector<std::uint32_t> sheet;
    result.done = moho::GatherTrailRuns(runs, capacity, [&](const std::uint32_t segments) {
      EXPECT_TRUE(sheet.empty()) << "a sheet is opened before the last one is closed";
      sheet.assign(segments, kEmpty);
      return result.sheets.size() < sheetsAtMost;
    }, [&](const std::size_t buffer, const std::uint32_t from, const std::uint32_t to, const std::uint32_t count) {
      for (std::uint32_t i = 0U; i < count; ++i) {
        EXPECT_EQ(sheet.at(to + i), kEmpty);
        sheet.at(to + i) = Segment(buffer, from + i);
      }
    }, [&](const std::uint32_t segments) {
      EXPECT_EQ(sheet.size(), segments);
      result.sheets.push_back(segments);
      result.drawn.insert(result.drawn.end(), sheet.rbegin(), sheet.rend());
      sheet.clear();
    });
    return result;
  }

  TEST(
    TrailGather,
    KeepsTheOrderOfTheSingleDraws
  )
  {
    // full buffers, one whose first segments are gone, an empty one
    const std::vector<TrailRun> runs{{0U, 100U}, {37U, 63U}, {50U, 0U}, {0U, 1U}, {99U, 1U}};
    const Gathered gathered = Gather(runs, 16384U);
    EXPECT_TRUE(gathered.done);
    EXPECT_EQ(gathered.sheets, (std::vector<std::uint32_t>{165U}));
    EXPECT_EQ(gathered.drawn, DrawnOneByOne(runs));
  }

  TEST(
    TrailGather,
    MoreThanOneSheetHolds
  )
  {
    // 400 buffers less a few old segments each: the sheets end in the middle of buffers
    std::vector<TrailRun> runs;
    std::uint32_t live = 0U;
    for (std::uint32_t i = 0U; i < 400U; ++i) {
      const std::uint32_t gone = i % 7U;
      runs.push_back({gone, 100U - gone});
      live += 100U - gone;
    }
    const Gathered gathered = Gather(runs, 16384U);
    EXPECT_TRUE(gathered.done);
    EXPECT_EQ(gathered.sheets, (std::vector<std::uint32_t>{16384U, 16384U, live - 2U * 16384U}));
    EXPECT_EQ(gathered.drawn, DrawnOneByOne(runs));
  }

  TEST(
    TrailGather,
    ExactlyFullSheetsLeaveNoEmptyOne
  )
  {
    const std::vector<TrailRun> runs{{0U, 100U}, {0U, 100U}};
    EXPECT_EQ(Gather(runs, 100U).sheets, (std::vector<std::uint32_t>{100U, 100U}));
    EXPECT_EQ(Gather(runs, 200U).sheets, (std::vector<std::uint32_t>{200U}));
    EXPECT_TRUE(Gather({}, 200U).done);
    EXPECT_TRUE(Gather({{5U, 0U}}, 200U).sheets.empty());
  }

  TEST(
    TrailGather,
    ASheetThatCannotBeOpenedStopsIt
  )
  {
    const Gathered gathered = Gather({{0U, 100U}, {0U, 100U}}, 100U, 1U);
    EXPECT_FALSE(gathered.done);
    EXPECT_EQ(gathered.sheets.size(), 1U);
  }
} // namespace
