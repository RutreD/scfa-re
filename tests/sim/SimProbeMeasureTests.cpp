// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the sim-speed probe makes of a run (headless/SimProbeMeasure.h, issue #779): a step the time limit cut short,
// the check for a step another program disturbed, the second run that repairs it, and the collections' own times.

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <vector>

#include "headless/SimProbeMeasure.h"

namespace
{
  using scfa::headless::SProbeParts;
  using scfa::headless::SProbeStepMark;
  using scfa::headless::SProbeStepResult;

  constexpr double kTrend1 = 0.993; // SimProbeMeasure.cpp, HALVES_TREND in probe.py
  constexpr double kTrend2 = 1.176;

  /**
   * A step's regular beats: `first` ms in its first half, `second` in the other.
   */
  SProbeStepResult Step(
    const int step,
    const double first,
    const double second
  )
  {
    SProbeStepResult s;
    s.step = step;
    s.units = 500 * step;
    for (std::uint32_t beat = 0; beat < 80; ++beat) {
      s.regular.emplace_back(beat, beat < 40 ? first : second);
    }
    s.meanMs = 0.5 * (first + second);
    return s;
  }

  moho::SSimLoadRecord Dispatch(
    const std::uint32_t beat,
    const double ms
  )
  {
    moho::SSimLoadRecord r;
    r.kind = moho::SSimLoadRecord::EKind::Dispatch;
    r.beat = beat;
    r.dispatchNanoseconds = static_cast<std::uint64_t>(ms * 1.0e6);
    return r;
  }
} // namespace

TEST(
  SimProbeMeasure,
  TheWorkloadsOwnChangeIsNoDisturbance
)
{
  // Step 2's second half is 17.6 % slower on every PC: raw halves would measure it again each time.
  EXPECT_NEAR(scfa::headless::PROBE_HalvesDifference(Step(2, 10.0, 10.0 * kTrend2)), 0.0, 1e-9);
  EXPECT_NEAR(scfa::headless::PROBE_HalvesDifference(Step(2, 10.0, 10.0)), kTrend2 - 1.0, 1e-9);
  EXPECT_NEAR(scfa::headless::PROBE_HalvesDifference(Step(1, 10.0, 12.0 * kTrend1)), 0.2, 1e-9);
  EXPECT_NEAR(scfa::headless::PROBE_HalvesDifference(Step(1, 12.0, 10.0 * kTrend1)), 0.2, 1e-9);
  EXPECT_EQ(scfa::headless::PROBE_HalvesDifference(SProbeStepResult{}), 0.0);
}

TEST(
  SimProbeMeasure,
  FindsTheDisturbedSteps
)
{
  SProbeParts parts;
  parts.steps = {
    Step(0, 0.5, 5.0), // 2.75 ms on average
    Step(1, 10.0, 11.4 * kTrend1),
    Step(2, 10.0, 11.6 * kTrend2),
    Step(3, 0.5, 1.5), // far off, but too short to say
  };
  EXPECT_EQ(scfa::headless::PROBE_DisturbedSteps(parts), (std::vector<int>{0, 2}));
}

TEST(
  SimProbeMeasure,
  ASecondRunHasToFitTheLimit
)
{
  EXPECT_TRUE(scfa::headless::PROBE_SecondRunFits(21.0, 21.0));
  EXPECT_TRUE(scfa::headless::PROBE_SecondRunFits(30.0, 30.0));
  EXPECT_FALSE(scfa::headless::PROBE_SecondRunFits(30.1, 30.1));
}

TEST(
  SimProbeMeasure,
  TheFasterRunOfEachStepCounts
)
{
  SProbeParts first;
  first.steps = {Step(0, 1.0, 1.0), Step(1, 10.0, 14.0), Step(2, 20.0, 26.0), Step(3, 30.0, 30.0)};
  first.collections.resize(2);
  SProbeParts second;
  second.steps = {Step(0, 0.5, 0.5), Step(1, 10.0, 10.0), Step(2, 40.0, 40.0)};
  second.collections.resize(3);
  const SProbeParts out = scfa::headless::PROBE_Repaired(first, second);
  ASSERT_EQ(out.steps.size(), 4u);
  EXPECT_DOUBLE_EQ(out.steps[0].meanMs, 0.5); // even in both runs, and slower in the first
  EXPECT_DOUBLE_EQ(out.steps[1].meanMs, 10.0);
  EXPECT_DOUBLE_EQ(out.steps[2].meanMs, 23.0); // the second run was the disturbed one
  EXPECT_DOUBLE_EQ(out.steps[3].meanMs, 30.0); // only the first run has it
  EXPECT_EQ(out.collections.size(), 5u);

  // The limit ended the second run inside step 2: what it has of it is lighter work, not a faster PC.
  second.steps = {Step(0, 1.0, 1.0), Step(1, 10.0, 10.0), Step(2, 5.0, 5.0)};
  second.steps[2].whole = false;
  const SProbeParts cut = scfa::headless::PROBE_Repaired(first, second);
  EXPECT_DOUBLE_EQ(cut.steps[1].meanMs, 10.0);
  EXPECT_DOUBLE_EQ(cut.steps[2].meanMs, 23.0);
}

TEST(
  SimProbeMeasure,
  AStepTheLimitCutShortCountsWithHalfItsBeats
)
{
  std::map<int, SProbeStepMark> marks;
  marks[0] = {0, 50, 12};
  marks[1] = {60, -1, 500};
  std::vector<moho::SSimLoadRecord> records;
  for (std::uint32_t beat = 0; beat <= 107; ++beat) {
    records.push_back(Dispatch(beat, beat < 60 ? 1.0 : 6.0));
  }
  // Beats 62 to 105 are step 1's: 44 of them.
  const SProbeParts parts = scfa::headless::PROBE_Measured(marks, records);
  ASSERT_EQ(parts.steps.size(), 2u);
  EXPECT_EQ(parts.steps[0].regular.size(), 47u); // 2 to 48
  EXPECT_EQ(parts.steps[1].regular.size(), 44u);
  EXPECT_DOUBLE_EQ(parts.steps[1].meanMs, 6.0);
  EXPECT_EQ(parts.steps[1].units, 500);
  EXPECT_TRUE(parts.steps[0].whole);
  EXPECT_FALSE(parts.steps[1].whole);
  records.resize(100);
  EXPECT_EQ(scfa::headless::PROBE_Measured(marks, records).steps.size(), 1u);
}

TEST(
  SimProbeMeasure,
  CollectionsKeepTheirOwnTime
)
{
  // The beat that collects does other work too, more of it than the step's mean: 9 ms of the 30 are not the
  // collection's, and taking the mean regular beat (6 ms) off the dispatch would call 24 ms the collection.
  std::map<int, SProbeStepMark> marks;
  marks[1] = {0, 99, 500};
  std::vector<moho::SSimLoadRecord> records;
  for (std::uint32_t beat = 0; beat < 100; ++beat) {
    records.push_back(Dispatch(beat, 6.0));
  }
  for (const std::uint32_t beat : {30u, 60u}) {
    moho::SSimLoadRecord& r = records[beat];
    r.collections = 1;
    r.markNanoseconds = beat == 30u ? 16'000'000u : 24'000'000u;
    r.sweepNanoseconds = beat == 30u ? 5'000'000u : 7'000'000u;
    r.collectedBytes = beat == 30u ? 50'000'000u : 100'000'000u;
    r.dispatchNanoseconds = r.markNanoseconds + r.sweepNanoseconds + 9'000'000u;
  }
  // Two collections in one beat, a natural and a forced one: 26 ms at 75 MB each on average.
  moho::SSimLoadRecord& twice = records[80];
  twice.collections = 2;
  twice.markNanoseconds = 40'000'000u;
  twice.sweepNanoseconds = 12'000'000u;
  twice.collectedBytes = 150'000'000u;
  twice.dispatchNanoseconds = 61'000'000u;
  const SProbeParts parts = scfa::headless::PROBE_Measured(marks, records);
  ASSERT_EQ(parts.collections.size(), 3u);
  EXPECT_DOUBLE_EQ(parts.collections[2].heapBytes, 7.5e7);
  EXPECT_DOUBLE_EQ(parts.collections[2].markMs, 20.0);
  EXPECT_DOUBLE_EQ(parts.collections[2].sweepMs, 6.0);
  EXPECT_DOUBLE_EQ(parts.collections[0].markMs, 16.0);
  EXPECT_DOUBLE_EQ(parts.collections[0].sweepMs, 5.0);
  EXPECT_DOUBLE_EQ(parts.collections[0].heapBytes, 5.0e7);
  EXPECT_DOUBLE_EQ(parts.collections[0].dispatchMs, 30.0);
  ASSERT_EQ(parts.steps.size(), 1u);
  EXPECT_DOUBLE_EQ(parts.steps[0].meanMs, 6.0); // the collection beats are none of the regular ones
  const auto [c, k] = scfa::headless::PROBE_CollectionLine(parts.collections);
  EXPECT_NEAR(c, 11.0, 1e-9);
  EXPECT_NEAR(k, 2.0e-7, 1e-15);
  const auto [none, slope] = scfa::headless::PROBE_CollectionLine({});
  EXPECT_EQ(none, 0.0);
  EXPECT_EQ(slope, 0.0);
}
