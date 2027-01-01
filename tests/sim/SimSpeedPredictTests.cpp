// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The lobby's sim-speed prediction (headless/SimSpeedPredict.h, issue #779) against tools/simspeed/lobby.py, the same
// model in Python: the expected values come from tools/simspeed/lobby_vectors.py on the synthetic games built here.
// Also the reference file's text, the engine's speed rule and the pick of similar games.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

#include "headless/SimSpeedPredict.h"

namespace
{
  using scfa::headless::SProbeCurve;
  using scfa::headless::SSimSpeedReference;

  /**
   * lobby_vectors.synthetic().
   */
  std::vector<SSimSpeedReference> Synthetic()
  {
    SSimSpeedReference a;
    a.id = "1001";
    a.players = 2;
    a.ai = false;
    a.mapSize = 512.0;
    a.unitCap = 1000;
    for (int t = 0; t < 1200; ++t) {
      a.ratio.push_back(static_cast<float>(0.9 + 0.3 * std::sin(t * 0.05) + (t % 311 == 0 ? 2.5 : 0.0)));
      a.collected.push_back(t % 70 == 69 ? 1u : 0u);
    }
    for (int j = 0; j < 120; ++j) {
      a.units.push_back(static_cast<float>(50.0 + 8.0 * j));
      a.heapKb.push_back(static_cast<float>(20000.0 + 300.0 * j));
    }
    SSimSpeedReference b;
    b.id = "1002";
    b.players = 6;
    b.ai = true;
    b.mapSize = 1024.0;
    b.unitCap = 1500;
    for (int t = 0; t < 1500; ++t) {
      b.ratio.push_back(static_cast<float>(1.1 + 0.2 * std::cos(t * 0.013)));
      b.collected.push_back(t % 68 == 30 ? 1u : 0u);
    }
    for (int j = 0; j < 150; ++j) {
      b.units.push_back(static_cast<float>(100.0 + 40.0 * j));
      b.heapKb.push_back(static_cast<float>(40000.0 + 900.0 * j));
    }
    return {a, b};
  }

  /**
   * lobby_vectors.tied(): 1003 is as similar to a 6-army AI game as 1002.
   */
  std::vector<SSimSpeedReference> Tied()
  {
    std::vector<SSimSpeedReference> refs = Synthetic();
    refs.push_back(refs[1]);
    refs[2].id = "1003";
    for (float& ratio : refs[2].ratio) {
      ratio = static_cast<float>(1.6 * static_cast<double>(ratio));
    }
    return refs;
  }

  SProbeCurve Curve(
    const std::vector<std::pair<int, double>>& steps,
    const double gcBase,
    const double gcPerByte
  )
  {
    SProbeCurve curve;
    curve.gcBaseMs = gcBase;
    curve.gcMsPerByte = gcPerByte;
    for (const auto& [units, mean] : steps) {
      curve.steps.push_back({units, mean, mean, mean});
    }
    return curve;
  }

  SProbeCurve Fast()
  {
    return Curve({{12, 0.8}, {510, 6.4}, {1510, 10.6}, {3010, 20.9}, {5010, 44.9}, {8010, 58.2}}, 3.0, 4e-8);
  }

  /**
   * Its 1510-unit step is faster than its 510-unit one, so the fit has to pool them.
   */
  SProbeCurve Slow()
  {
    return Curve({{12, 1.5}, {510, 14.0}, {1510, 13.0}, {3010, 46.0}, {5010, 99.0}, {8010, 140.0}}, 5.0, 9e-8);
  }
} // namespace

TEST(
  SimSpeedPredict,
  CurveIsNondecreasingAndContinuesTheLastSegment
)
{
  const scfa::headless::SimSpeedCurve slow(Slow());
  EXPECT_NEAR(slow(0), 1.5, 1e-6);
  EXPECT_NEAR(slow(12), 1.5, 1e-6);
  EXPECT_NEAR(slow(300), 8.439759036, 1e-6);
  EXPECT_NEAR(slow(1000), 13.5, 1e-6);
  EXPECT_NEAR(slow(1510), 13.5, 1e-6);
  EXPECT_NEAR(slow(2000), 24.116666667, 1e-6);
  EXPECT_NEAR(slow(9000), 153.53, 1e-6);
  EXPECT_NEAR(slow.Collection(1.0e8), 5.0 + 9.0, 1e-9);
  EXPECT_DOUBLE_EQ(slow.LastMeasured(), 8010.0);
}

TEST(
  SimSpeedPredict,
  BeatsSpeedsAndPacingMatchThePythonModel
)
{
  const std::vector<SSimSpeedReference> refs = Synthetic();
  const scfa::headless::SimSpeedCurve slow(Slow());
  const std::vector<double> beats = scfa::headless::SIMSPEED_PredictBeats(refs[1], slow);
  ASSERT_EQ(beats.size(), 1500u);
  EXPECT_NEAR(std::accumulate(beats.begin(), beats.end(), 0.0), 89431.771022, 1e-3);
  EXPECT_NEAR(beats[0], 4.706626333, 1e-6);
  EXPECT_NEAR(beats[777], 47.677298273, 1e-6);
  EXPECT_NEAR(beats[1499], 142.903059560, 1e-6);
  const std::vector<int> speeds = scfa::headless::SIMSPEED_AdvertisedSpeeds(beats);
  EXPECT_EQ(std::accumulate(speeds.begin(), speeds.end(), 0), 5004);
  EXPECT_EQ(speeds[30], 12);
  EXPECT_EQ(speeds[1499], -2);
  EXPECT_NEAR(scfa::headless::SIMSPEED_Throughput(beats, speeds, 0, 500.0), 0.941862677, 1e-6);
  EXPECT_NEAR(scfa::headless::SIMSPEED_Throughput(beats, speeds, 5, 500.0), 1.437671794, 1e-6);
  EXPECT_NEAR(scfa::headless::SIMSPEED_Throughput(beats, speeds, 0, 0.0), 0.608105073, 1e-6);
  EXPECT_NEAR(scfa::headless::SIMSPEED_Quantile(beats, 0.99), 144.755596867, 1e-6);
}

TEST(
  SimSpeedPredict,
  PredictionMatchesThePythonModel
)
{
  const std::vector<SSimSpeedReference> refs = Synthetic();
  const SProbeCurve fast = Fast();
  const SProbeCurve slow = Slow();
  struct SExpected
  {
    int speed;
    double throughput;
    double p99;
    double share;
    double from;
    double to;
    int lowest;
    double below;
    double slowAt;
  };
  auto check = [](const scfa::headless::SSimSpeedPrediction& p, const SExpected& e) {
    EXPECT_EQ(p.speed, e.speed);
    EXPECT_NEAR(p.throughput, e.throughput, 1e-6);
    EXPECT_NEAR(p.p99Ms, e.p99, 1e-6);
    EXPECT_NEAR(p.share, e.share, 1e-9);
    EXPECT_NEAR(p.fromMinute, e.from, 1e-6);
    EXPECT_NEAR(p.toMinute, e.to, 1e-6);
    EXPECT_EQ(p.lowest, e.lowest);
    EXPECT_NEAR(p.belowShare, e.below, 1e-9);
    EXPECT_NEAR(p.slowAt, e.slowAt, 1e-9);
    EXPECT_FALSE(p.beyond);
  };

  scfa::headless::SSimSpeedGame game;
  game.players = 6;
  game.ai = true;
  game.mapSize = 1024.0;
  const auto big = scfa::headless::SIMSPEED_Predict(refs, {&fast, &slow}, game);
  EXPECT_EQ(big.references, 2u);
  ASSERT_EQ(big.players.size(), 2u);
  check(big.players[0], {0, 1.0, 36.764346673, 0.0, -1.0, -1.0, 0, 0.0, -1.0});
  check(big.players[1], {0, 0.970931338, 81.263946168, 0.5, 2.153333, 2.153333, -2, 0.138666667, 0.861333333});
  check(big.game, {0, 0.970931338, 81.263946168, 0.5, 2.153333, 2.153333, -2, 0.138666667, 0.861333333});

  game.players = 2;
  game.ai = false;
  game.mapSize = 512.0;
  game.requested = 3;
  const auto small = scfa::headless::SIMSPEED_Predict(refs, {&fast, &slow}, game);
  check(small.players[0], {3, 1.958658502, 36.764346673, 0.0, -1.0, -1.0, 2, 0.0, -1.0});
  check(small.players[1], {3, 1.644610960, 81.263946168, 0.5, 2.153333, 2.153333, -2, 0.138666667, 0.861333333});
  check(small.game, {3, 1.644610960, 81.263946168, 0.5, 2.153333, 2.153333, -2, 0.138666667, 0.861333333});
}

TEST(
  SimSpeedPredict,
  PlayerWithoutCurveAndBeyondTheProbe
)
{
  const std::vector<SSimSpeedReference> refs = Synthetic();
  SProbeCurve shortCurve = Fast();
  shortCurve.steps.resize(3); // measured to 1,510 units; reference 1002 reaches 6,060
  scfa::headless::SSimSpeedGame game;
  game.players = 6;
  game.ai = true;
  game.mapSize = 1024.0;
  const auto out = scfa::headless::SIMSPEED_Predict(refs, {nullptr, &shortCurve}, game, 1);
  ASSERT_EQ(out.players.size(), 2u);
  EXPECT_EQ(out.players[0].throughput, 0.0); // no curve, no prediction
  EXPECT_TRUE(out.players[1].beyond);
  EXPECT_TRUE(out.game.beyond);
  EXPECT_EQ(out.references, 1u);
}

TEST(
  SimSpeedPredict,
  PicksTheMostSimilarGames
)
{
  const std::vector<SSimSpeedReference> refs = Synthetic();
  scfa::headless::SSimSpeedGame game;
  game.players = 6;
  game.ai = true;
  game.mapSize = 1024.0;
  auto picks = [&refs, &game](const std::size_t count) {
    std::vector<std::size_t> out;
    for (const scfa::headless::SSimSpeedPick& p : scfa::headless::SIMSPEED_Pick(refs, game, count)) {
      EXPECT_EQ(p.weight, 1.0);
      out.push_back(p.index);
    }
    return out;
  };
  EXPECT_EQ(picks(1), std::vector<std::size_t>{1});
  game.players = 2;
  game.ai = false;
  game.mapSize = 512.0;
  EXPECT_EQ(picks(1), std::vector<std::size_t>{0});
  game.players = 4;
  game.mapSize = 1024.0;
  EXPECT_EQ(picks(2), (std::vector<std::size_t>{0, 1}));
  EXPECT_TRUE(picks(0).empty());
}

TEST(
  SimSpeedPredict,
  EquallySimilarGamesShareTheLastPlaces
)
{
  std::vector<SSimSpeedReference> refs = Tied();
  scfa::headless::SSimSpeedGame game;
  game.players = 6;
  game.ai = true;
  game.mapSize = 1024.0;
  auto total = [&refs, &game](const std::size_t count) {
    double sum = 0.0;
    for (const scfa::headless::SSimSpeedPick& p : scfa::headless::SIMSPEED_Pick(refs, game, count)) {
      sum += p.weight;
    }
    return sum;
  };
  const std::vector<scfa::headless::SSimSpeedPick> one = scfa::headless::SIMSPEED_Pick(refs, game, 1);
  ASSERT_EQ(one.size(), 2u);
  EXPECT_DOUBLE_EQ(one[0].weight, 0.5);
  EXPECT_DOUBLE_EQ(one[1].weight, 0.5);
  EXPECT_DOUBLE_EQ(total(1), 1.0);
  EXPECT_DOUBLE_EQ(total(2), 2.0);
  EXPECT_DOUBLE_EQ(total(3), 3.0);
  EXPECT_DOUBLE_EQ(total(10), 3.0);

  // The prediction (lobby_vectors.py), the same for every order of the file.
  const SProbeCurve slow = Slow();
  std::sort(refs.begin(), refs.end(), [](const SSimSpeedReference& a, const SSimSpeedReference& b) {
    return a.id < b.id;
  });
  do {
    const auto out = scfa::headless::SIMSPEED_Predict(refs, {&slow}, game, 1);
    EXPECT_EQ(out.references, 1u);
    EXPECT_EQ(out.games, 2u);
    const scfa::headless::SSimSpeedPrediction& p = out.players[0];
    EXPECT_EQ(p.speed, 0);
    EXPECT_EQ(p.lowest, -4);
    EXPECT_NEAR(p.belowShare, 0.285666667, 1e-9);
    EXPECT_NEAR(p.slowAt, 0.714333333, 1e-9);
    EXPECT_NEAR(p.throughput, 0.844658406, 1e-6);
    EXPECT_NEAR(p.p99Ms, 188.182276, 1e-5);
    EXPECT_NEAR(p.share, 1.0, 1e-9);
    EXPECT_NEAR(p.fromMinute, 1.49183333, 1e-6);
    EXPECT_NEAR(p.toMinute, 2.07983333, 1e-6);
  } while (
    std::next_permutation(refs.begin(), refs.end(), [](const SSimSpeedReference& a, const SSimSpeedReference& b) {
    return a.id < b.id;
  }));
}

TEST(
  SimSpeedPredict,
  LowestHeldIsASpeedHeldForAWholeWindow
)
{
  std::vector<int> speeds(300, 0);
  std::fill(speeds.begin() + 50, speeds.begin() + 200, -2);
  std::fill(speeds.begin() + 100, speeds.begin() + 120, -5); // too short to count
  EXPECT_EQ(scfa::headless::SIMSPEED_LowestHeld(speeds, 100, 0), -2);
  // The median of these is -3, which the game never holds for two beats in a row.
  speeds.clear();
  for (int t = 0; t < 1000; ++t) {
    speeds.push_back(t % 2 == 0 ? -3 : 0);
  }
  EXPECT_EQ(scfa::headless::SIMSPEED_LowestHeld(speeds, 100, 0), 0);
  // Shorter than the window: the series is one window. Nothing at all: the caller's value.
  std::vector<int> brief(90, -3);
  brief[50] = -1;
  EXPECT_EQ(scfa::headless::SIMSPEED_LowestHeld(brief, 100, 0), -1);
  EXPECT_EQ(scfa::headless::SIMSPEED_LowestHeld({}, 100, 4), 4);
}

TEST(
  SimSpeedPredict,
  AGameIsPacedByItsLowestAdvertisedSpeed
)
{
  // The slowest beats of a game take 150 ms, but they are different players' and none advertises less than +0.
  const std::vector<double> beats(2000, 150.0);
  EXPECT_NEAR(scfa::headless::SIMSPEED_Throughput(beats, std::vector<int>(2000, 0), 0, 500.0), 0.666666667, 1e-6);
  EXPECT_NEAR(
    scfa::headless::SIMSPEED_Throughput(beats, scfa::headless::SIMSPEED_AdvertisedSpeeds(beats), 0, 500.0),
    0.631391410,
    1e-6
  );
}

TEST(
  SimSpeedPredict,
  WeightedQuantile
)
{
  using scfa::headless::SSimSpeedWeighted;
  const std::vector<double> values{4.0, 1.0, 9.0, 2.0};
  std::vector<SSimSpeedWeighted> equal;
  for (const double v : values) {
    equal.push_back({v, 0.7});
  }
  for (const double q : {0.0, 0.1, 0.5, 0.9, 1.0}) {
    EXPECT_NEAR(
      scfa::headless::SIMSPEED_WeightedQuantile(equal, q), scfa::headless::SIMSPEED_Quantile(values, q), 1e-9
    );
  }
  // A value that carries nearly all the weight is the median.
  EXPECT_NEAR(scfa::headless::SIMSPEED_WeightedQuantile({{1.0, 0.1}, {5.0, 10.0}, {9.0, 0.1}}, 0.5), 5.0, 1e-9);
}

TEST(
  SimSpeedPredict,
  ReadsTheReferenceFile
)
{
  // lobby.encode_ratio: 1.0 is "Q$", 0.5 "Nj", 2.0 "S8".
  const std::string text = "scfa-simspeed-reference 1\n"
                           "# a comment\n"
                           "replay 42 4 1 1024 1500 10 5\n"
                           "u 10,20\n"
                           "h 1000,2000\n"
                           "c 2,3\n"
                           "r Q$NjQ$S8Q$\n";
  std::vector<SSimSpeedReference> refs;
  ASSERT_TRUE(scfa::headless::SIMSPEED_ParseReferences(text, refs));
  ASSERT_EQ(refs.size(), 1u);
  const SSimSpeedReference& r = refs[0];
  EXPECT_EQ(r.id, "42");
  EXPECT_EQ(r.players, 4);
  EXPECT_TRUE(r.ai);
  EXPECT_DOUBLE_EQ(r.mapSize, 1024.0);
  EXPECT_EQ(r.unitCap, 1500);
  ASSERT_EQ(r.ratio.size(), 5u);
  EXPECT_NEAR(r.ratio[0], 1.0, 1e-6);
  EXPECT_NEAR(r.ratio[1], 0.5, 1e-6);
  EXPECT_NEAR(r.ratio[3], 2.0, 1e-6);
  EXPECT_EQ(r.collected, (std::vector<std::uint8_t>{0, 1, 0, 0, 1})); // beats 1 and 4
  EXPECT_EQ(r.units, (std::vector<float>{10.0f, 20.0f}));

  std::vector<SSimSpeedReference> bad;
  EXPECT_FALSE(scfa::headless::SIMSPEED_ParseReferences("scfa-simspeed-reference 2\n", bad));
  EXPECT_FALSE(scfa::headless::SIMSPEED_ParseReferences(text.substr(0, text.size() - 3) + "\n", bad)); // short r
  EXPECT_FALSE(
    scfa::headless::SIMSPEED_ParseReferences(
      "scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 10 2\nu 1\nh 1\nc 5\nr Q$Q$\n", bad
    )
  ); // a collection past the last beat
  EXPECT_FALSE(
    scfa::headless::SIMSPEED_ParseReferences(
      "scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 10 2\nu 1,2\nh 1\nr Q$Q$\n", bad
    )
  ); // heap and units of different lengths
}

TEST(
  SimSpeedPredict,
  PlayedGameOnTheReferencePcMatchesTheReference
)
{
  // A long reference game: a PC whose curve is the reference's plays it beat for beat, so its played ratio is the
  // reference's own.
  SSimSpeedReference r;
  r.players = 4;
  r.mapSize = 1024.0;
  for (int t = 0; t < 8000; ++t) {
    r.ratio.push_back(static_cast<float>(0.8 + 0.2 * std::sin(t * 0.01)));
    r.collected.push_back(t % 70 == 69 ? 1u : 0u);
  }
  for (int j = 0; j < 800; ++j) {
    r.units.push_back(static_cast<float>(20.0 + 6.0 * j));
    r.heapKb.push_back(static_cast<float>(50000.0 + 100.0 * j));
  }
  const SProbeCurve curve = Slow();
  const scfa::headless::SimSpeedCurve fitted(curve);
  const std::vector<double> dispatch = scfa::headless::SIMSPEED_PredictBeats(r, fitted);
  std::vector<scfa::headless::SSimSpeedPlayedBeat> played;
  for (std::size_t t = 0; t < dispatch.size(); ++t) {
    played.push_back({dispatch[t], r.units[t / 10], r.collected[t] != 0u});
  }
  const double reference = scfa::headless::SIMSPEED_ReferenceRatio(r);
  EXPECT_GT(reference, 0.0);
  EXPECT_NEAR(scfa::headless::SIMSPEED_PlayedRatio(played, fitted), reference, 1e-6);
  // The same game on a PC 30 % slower than its curve says: the played ratio shows it.
  for (scfa::headless::SSimSpeedPlayedBeat& beat : played) {
    beat.dispatchMs *= 1.3;
  }
  EXPECT_NEAR(scfa::headless::SIMSPEED_PlayedRatio(played, fitted) / reference, 1.3, 1e-6);
  // Too short a game says nothing.
  played.resize(3000);
  EXPECT_EQ(scfa::headless::SIMSPEED_PlayedRatio(played, fitted), 0.0);
}

TEST(
  SimSpeedPredict,
  CorrectionFromPlayedGames
)
{
  scfa::headless::SSimSpeedCorrection c;
  c = scfa::headless::SIMSPEED_AddPlayedGame(c, 1.3);
  EXPECT_EQ(c.count, 1);
  EXPECT_NEAR(c.factor, 1.3, 1e-9);
  c = scfa::headless::SIMSPEED_AddPlayedGame(c, 1.3);
  c = scfa::headless::SIMSPEED_AddPlayedGame(c, 1.3);
  EXPECT_NEAR(c.factor, 1.3, 1e-9);
  // A steady offset is what the factor carries: no new measurement for it.
  EXPECT_FALSE(scfa::headless::SIMSPEED_CorrectionDrifted(c));
  // A later game weighs 1/(count + 1), at least 1/4: from 1.3, a game at 1.0 brings it to 1.3^(3/4).
  c = scfa::headless::SIMSPEED_AddPlayedGame(c, 1.0);
  EXPECT_NEAR(c.factor, std::pow(1.3, 0.75), 1e-9);
  EXPECT_EQ(c.count, 4);
  // Nonsense samples are ignored; the factor stays within 1/2 to 2.
  const scfa::headless::SSimSpeedCorrection same = scfa::headless::SIMSPEED_AddPlayedGame(c, 0.0);
  EXPECT_EQ(same.count, c.count);
  scfa::headless::SSimSpeedCorrection wild;
  wild = scfa::headless::SIMSPEED_AddPlayedGame(wild, 10.0);
  EXPECT_DOUBLE_EQ(wild.factor, 2.0);
  EXPECT_FALSE(scfa::headless::SIMSPEED_CorrectionDrifted(wild)); // one game is not enough
  wild = scfa::headless::SIMSPEED_AddPlayedGame(wild, 10.0);
  wild = scfa::headless::SIMSPEED_AddPlayedGame(wild, 10.0);
  EXPECT_TRUE(scfa::headless::SIMSPEED_CorrectionDrifted(wild)); // at the limit: the probe no longer fits this PC
  scfa::headless::SSimSpeedCorrection small;
  small = scfa::headless::SIMSPEED_AddPlayedGame(small, 1.1);
  small = scfa::headless::SIMSPEED_AddPlayedGame(small, 1.1);
  small = scfa::headless::SIMSPEED_AddPlayedGame(small, 1.1);
  EXPECT_FALSE(scfa::headless::SIMSPEED_CorrectionDrifted(small));

  const SProbeCurve corrected = scfa::headless::SIMSPEED_Corrected(Fast(), c);
  EXPECT_NEAR(corrected.steps[4].meanMs, 44.9 * c.factor, 1e-9);
  EXPECT_DOUBLE_EQ(corrected.gcBaseMs, Fast().gcBaseMs); // collections are measured by the probe alone
}

TEST(
  SimSpeedPredict,
  TheSpeedAtTheHeaviestStepSaysWhoHoldsRealTime
)
{
  // 58.2 ms a beat at 8010 units is 1.7 times real time; 140 ms is 0.7 of it, a PC a lobby would carry.
  EXPECT_EQ(scfa::headless::SIMSPEED_PermilleAtHeaviestStep(Fast()), 1718u);
  EXPECT_EQ(scfa::headless::SIMSPEED_PermilleAtHeaviestStep(Slow()), 714u);
  EXPECT_EQ(scfa::headless::SIMSPEED_PermilleAtHeaviestStep(SProbeCurve{}), 0u);

  // A probe that the time limit ended after 1510 units is continued to where a whole one ends: 37.86 ms at 8000.
  SProbeCurve shortened = Fast();
  shortened.steps.resize(3);
  EXPECT_EQ(scfa::headless::SIMSPEED_PermilleAtHeaviestStep(shortened), 2641u);

  // Games that ran twice as slow as the probe said halve it.
  scfa::headless::SSimSpeedCorrection twice;
  twice.factor = 2.0;
  EXPECT_EQ(scfa::headless::SIMSPEED_PermilleAtHeaviestStep(scfa::headless::SIMSPEED_Corrected(Fast(), twice)), 859u);
}
