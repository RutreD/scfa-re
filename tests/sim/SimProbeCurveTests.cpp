// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The probe curve's text (headless/SimProbe.h, issue #779), which the lobby stores and sends to the other players: it
// reads back as it was written, a CPU name can't split it, a damaged or other-version text is refused, and a curve is
// measured again on another build, CPU or CPU count, or after 30 days.

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <thread>

#include "headless/SimProbe.h"

namespace
{
  scfa::headless::SProbeCurve Sample()
  {
    scfa::headless::SProbeCurve curve;
    curve.build = scfa::headless::PROBE_Build();
    curve.cpu = scfa::headless::PROBE_CpuModel();
    curve.logicalCpus = static_cast<int>(std::thread::hardware_concurrency());
    curve.unixTime = 1'800'000'000;
    curve.seconds = 21.5;
    curve.gcBaseMs = 3.25;
    curve.gcMsPerByte = 1.5e-7;
    curve.steps = {
      {12, 0.80, 0.78, 1.1},
      {500, 6.38, 6.2, 8.0},
      {1500, 10.63, 10.5, 13.0},
      {3000, 20.92, 20.7, 25.0},
      {5000, 44.88, 44.0, 51.0},
      {8000, 58.24, 57.9, 66.0},
    };
    return curve;
  }
} // namespace

TEST(
  SimProbeCurve,
  GivesTheScoreOnFafsScale
)
{
  scfa::headless::SProbeCurve curve = Sample();
  EXPECT_DOUBLE_EQ(scfa::headless::PROBE_BeatAt(curve, 5000.0), 44.88);
  EXPECT_NEAR(scfa::headless::PROBE_BeatAt(curve, 4000.0), 32.90, 1e-9);
  EXPECT_EQ(scfa::headless::PROBE_FafCpuScore(curve), 224); // not 449, the beat in tenths of a ms
  // A PC that needed too long: the last step's line goes on to 5,000 units.
  curve.steps.resize(4);
  EXPECT_NEAR(scfa::headless::PROBE_BeatAt(curve, 5000.0), 34.64, 1e-2);
  EXPECT_EQ(scfa::headless::PROBE_FafCpuScore(curve), 173);
  curve.steps.clear();
  EXPECT_EQ(scfa::headless::PROBE_FafCpuScore(curve), 0); // FAF's lobby measures its own then
}

TEST(
  SimProbeCurve,
  AnOlderBuildsScoreIsPutOnFafsScale
)
{
  scfa::headless::SProbeCurve curve = Sample();
  for (const int old : {448, 449, 450}) {
    EXPECT_EQ(scfa::headless::PROBE_CorrectedCpuScore(curve, old), 224);
  }
  for (const int other : {0, 136, 224, 446, 452}) { // none, FAF's own loop's, ours, and near the old one
    EXPECT_EQ(scfa::headless::PROBE_CorrectedCpuScore(curve, other), other);
  }
  curve.steps.clear();
  EXPECT_EQ(scfa::headless::PROBE_CorrectedCpuScore(curve, 0), 0);
}

TEST(
  SimProbeCurve,
  ReadsBackAsWritten
)
{
  const scfa::headless::SProbeCurve curve = Sample();
  scfa::headless::SProbeCurve back;
  ASSERT_TRUE(scfa::headless::PROBE_ParseCurve(scfa::headless::PROBE_FormatCurve(curve), back));
  EXPECT_EQ(back.build, curve.build);
  EXPECT_EQ(back.cpu, curve.cpu);
  EXPECT_EQ(back.logicalCpus, curve.logicalCpus);
  EXPECT_EQ(back.unixTime, curve.unixTime);
  EXPECT_NEAR(back.seconds, curve.seconds, 1e-9);
  EXPECT_NEAR(back.gcBaseMs, curve.gcBaseMs, 1e-9);
  EXPECT_NEAR(back.gcMsPerByte, curve.gcMsPerByte, 1e-12);
  ASSERT_EQ(back.steps.size(), curve.steps.size());
  for (std::size_t i = 0; i < curve.steps.size(); ++i) {
    EXPECT_EQ(back.steps[i].units, curve.steps[i].units);
    EXPECT_NEAR(back.steps[i].meanMs, curve.steps[i].meanMs, 1e-4);
    EXPECT_NEAR(back.steps[i].medianMs, curve.steps[i].medianMs, 1e-4);
    EXPECT_NEAR(back.steps[i].p99Ms, curve.steps[i].p99Ms, 1e-4);
  }
}

TEST(
  SimProbeCurve,
  CpuNameCannotSplitIt
)
{
  scfa::headless::SProbeCurve curve = Sample();
  curve.cpu = "Odd|CPU;name:x";
  scfa::headless::SProbeCurve back;
  ASSERT_TRUE(scfa::headless::PROBE_ParseCurve(scfa::headless::PROBE_FormatCurve(curve), back));
  EXPECT_EQ(back.cpu, "Odd CPU name x");
  EXPECT_EQ(back.steps.size(), curve.steps.size());
}

TEST(
  SimProbeCurve,
  RefusesDamagedText
)
{
  const std::string text = scfa::headless::PROBE_FormatCurve(Sample());
  scfa::headless::SProbeCurve back;
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve("", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve("2" + text.substr(1), back)); // another version
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(text + ";7", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(text + "x", back));
  // One step is no curve.
  scfa::headless::SProbeCurve single = Sample();
  single.steps.resize(1);
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(scfa::headless::PROBE_FormatCurve(single), back));
}

/**
 * Every cut, as the names of the build and the CPU, both in the text, decide what any one cut hits. A cut in the last
 * number of a second or later step leaves the text of a whole curve, so it is accepted; every other one is refused.
 */
TEST(
  SimProbeCurve,
  RefusesTextCutShortUnlessACurveIsLeft
)
{
  const std::string text = scfa::headless::PROBE_FormatCurve(Sample());
  for (std::size_t length = 0; length < text.size(); ++length) {
    const std::string cut = text.substr(0, length);
    const std::string step = cut.substr(cut.find_last_of("|;") + 1); // the whole text where neither is in it
    const bool inLastNumber = std::ranges::count(step, ':') == 3 && step.back() != ':';
    const bool wholeCurve = inLastNumber && cut.find(';') != std::string::npos;
    scfa::headless::SProbeCurve back;
    EXPECT_EQ(scfa::headless::PROBE_ParseCurve(cut, back), wholeCurve) << cut;
  }
}

TEST(
  SimProbeCurve,
  RefusesCurvesAnotherPlayerCouldSend
)
{
  const std::string head = "1|b|c|8|1800000000|20.00|3.0|1.0e-07|";
  scfa::headless::SProbeCurve back;
  ASSERT_TRUE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:7:7:9", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:nan:7:9", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:inf:7:9", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;1e300:7:7:9", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:-7:7:9", back));
  EXPECT_FALSE(
    scfa::headless::PROBE_ParseCurve("1|b|c|1e300|1800000000|20.00|3.0|1.0e-07|2:0.5:0.5:1;500:7:7:9", back)
  );
  // The steps' units must rise: the predictor interpolates between them.
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:7:7:9;500:8:8:9", back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + "2:0.5:0.5:1;500:7:7:9;300:8:8:9", back));
  std::string many = head + "0:0.5:0.5:1";
  for (int i = 1; i <= 40; ++i) {
    many += ";" + std::to_string(i * 100) + ":7:7:9";
  }
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(many, back));
  EXPECT_FALSE(scfa::headless::PROBE_ParseCurve(head + std::string(5000, '1'), back));
}

TEST(
  SimProbeCurve,
  StaleOnAnotherBuildCpuOrAge
)
{
  const scfa::headless::SProbeCurve curve = Sample();
  const std::int64_t day = 24 * 3600;
  EXPECT_FALSE(scfa::headless::PROBE_CurveStale(curve, curve.unixTime + 29 * day));
  EXPECT_TRUE(scfa::headless::PROBE_CurveStale(curve, curve.unixTime + 31 * day));
  EXPECT_TRUE(scfa::headless::PROBE_CurveStale(curve, curve.unixTime - day)); // the clock went back
  scfa::headless::SProbeCurve other = curve;
  other.build = "0000000 x64";
  EXPECT_TRUE(scfa::headless::PROBE_CurveStale(other, curve.unixTime));
  other = curve;
  other.cpu = "Another CPU";
  EXPECT_TRUE(scfa::headless::PROBE_CurveStale(other, curve.unixTime));
  other = curve;
  other.logicalCpus = curve.logicalCpus + 2;
  EXPECT_TRUE(scfa::headless::PROBE_CurveStale(other, curve.unixTime));
}

TEST(
  SimProbeCurve,
  StaleWhenAGameHasAnotherNumberOfWorkers
)
{
  using scfa::headless::PROBE_WorkersChanged;
  EXPECT_FALSE(PROBE_WorkersChanged({4, 8}, {4, 8}));
  EXPECT_FALSE(PROBE_WorkersChanged({0, 0}, {0, 0}));
  EXPECT_TRUE(PROBE_WorkersChanged({4, 8}, {0, 0})); // the game may now use two CPUs only
  EXPECT_TRUE(PROBE_WorkersChanged({4, 8}, {4, 4})); // six CPUs: fewer threads for the Lua collections
  EXPECT_TRUE(PROBE_WorkersChanged({0, 0}, {4, 8}));
  EXPECT_FALSE(PROBE_WorkersChanged({}, {4, 8})); // measured by a build that didn't store them

  // The system gave 1 of 4 and 2 of 8 threads.
  EXPECT_FALSE(PROBE_WorkersChanged({1, 2, 4, 8}, {4, 8, 4, 8, false})); // a new start of the game: not asked yet
  EXPECT_FALSE(PROBE_WorkersChanged({1, 2, 4, 8}, {1, 2, 4, 8, true}));
  EXPECT_TRUE(PROBE_WorkersChanged({1, 2, 4, 8}, {4, 8, 4, 8, true})); // it gives all of them now
  EXPECT_TRUE(PROBE_WorkersChanged({4, 8, 4, 8}, {3, 8, 4, 8, true}));
  EXPECT_TRUE(PROBE_WorkersChanged({1, 2, 4, 8}, {2, 8, 2, 8, false})); // another setting
  EXPECT_TRUE(PROBE_WorkersChanged({1, 2, 4, 8}, {4, 4, 4, 4, false}));
  EXPECT_FALSE(PROBE_WorkersChanged({4, 8}, {4, 8, 4, 8, false})); // stored before the asked counts were
  EXPECT_TRUE(PROBE_WorkersChanged({4, 8}, {2, 8, 2, 8, false}));
}

TEST(
  SimProbeCurve,
  AGamesWorkersAreWhatItsPoolsGave
)
{
  using scfa::headless::PROBE_WorkersOf;
  const auto same = [](const scfa::headless::SProbeWorkers& a, const scfa::headless::SProbeWorkers& b) {
    return a.sim == b.sim && a.collections == b.collections && a.askedSim == b.askedSim &&
      a.askedCollections == b.askedCollections && a.given == b.given;
  };
  EXPECT_TRUE(same(PROBE_WorkersOf({4, 4, true}, {8, 8, true}), {4, 8, 4, 8, true}));
  EXPECT_TRUE(same(PROBE_WorkersOf({4, 2, true}, {8, 3, true}), {2, 3, 4, 8, true}));
  EXPECT_TRUE(same(PROBE_WorkersOf({4, 4, false}, {8, 8, false}), {4, 8, 4, 8, false})); // no game yet
  EXPECT_TRUE(same(PROBE_WorkersOf({4, 4, true}, {8, 8, false}), {4, 8, 4, 8, false}));  // no collection yet
  EXPECT_TRUE(same(PROBE_WorkersOf({8, 5, true}, {4, 4, false}), {5, 5, 8, 8, true}));  // they run on the sim's workers
  EXPECT_TRUE(same(PROBE_WorkersOf({8, 2, true}, {4, 4, false}), {2, 4, 8, 8, false})); // on their own, as those are 2
  // No sim worker: the collections use no thread, and their pool is never asked for one.
  EXPECT_TRUE(same(PROBE_WorkersOf({4, 0, true}, {8, 8, false}), {0, 0, 4, 8, true}));
}
