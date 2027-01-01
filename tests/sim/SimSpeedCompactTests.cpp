// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The compact form of the lobby's reference games (headless/SimSpeedCompact.h, issue #779) against the games
// themselves: the same speeds, chances and times for any PCs, a range that always holds the true value, and the
// reference file in use whenever the compact one can't be. After a change of data/scfa/simspeed/reference.txt or of
// the format, run this program with SCFA_SIMSPEED_WRITE=1 set: it writes data/scfa/simspeed/reference.bin anew.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "headless/SimSpeedCompact.h"

namespace
{
  using namespace scfa::headless;

  [[nodiscard]] std::string FileBytes(
    const std::string& name
  )
  {
    std::ifstream in(std::string(SCFA_SIMSPEED_DATA) + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  /**
   * The shipped reference games, with the line ends the repository has them in.
   */
  [[nodiscard]] const std::string& ShippedText()
  {
    static const std::string text = [] {
      std::string all = FileBytes("reference.txt");
      std::erase(all, '\r');
      return all;
    }();
    return text;
  }

  [[nodiscard]] double Unit(
    std::mt19937& random
  )
  {
    return static_cast<double>(random()) / 4294967296.0;
  }

  /**
   * A made-up reference file: `games` games whose beats rise with their units, with noise, spikes and still spells.
   */
  [[nodiscard]] std::string MadeUpText(
    const unsigned seed,
    const int games
  )
  {
    std::mt19937 random(seed);
    std::string text = "scfa-simspeed-reference 1\n";
    for (int g = 0; g < games; ++g) {
      const int beats = 100 + static_cast<int>(Unit(random) * (g % 4 == 0 ? 300.0 : 5000.0));
      const int samples = (beats + 9) / 10;
      text += "replay " + std::to_string(g + 1) + " " + std::to_string(1 + random() % 16) + " " +
        std::to_string(random() % 2) + " " + std::to_string(256 << (random() % 4)) + " 1000 10 " +
        std::to_string(beats) + "\n";
      std::string units = "u ";
      std::string heap = "h ";
      const double most = 100.0 + 7000.0 * Unit(random);
      for (int j = 0; j < samples; ++j) {
        units += (j == 0 ? "" : ",") + std::to_string(static_cast<int>(most * (j + Unit(random)) / samples));
        heap += (j == 0 ? "" : ",") + std::to_string(20000 + 40 * j);
      }
      std::string collected; // each the beats since the one before
      const int every = 3 + static_cast<int>(random() % 90);
      for (int t = every - 1; t < beats; t += every) {
        collected += (collected.empty() ? "c " : ",") + std::to_string(every);
      }
      std::string ratios = "r ";
      double level = 0.0;
      for (int t = 0; t < beats; ++t) {
        level = 0.97 * level + 0.3 * (Unit(random) - 0.5);
        // The file's own scale: two characters, 90 to the first, "Q$" is 1.0 and 200 steps a doubling.
        const double doublings = level + (random() % 97 == 0 ? 3.0 : 0.0);
        const int code = std::clamp(static_cast<int>(std::lround(4050.0 + 200.0 * doublings)), 0, 8099);
        ratios += static_cast<char>('$' + code / 90);
        ratios += static_cast<char>('$' + code % 90);
      }
      text += units + "\n" + heap + "\n" + (collected.empty() ? "" : collected + "\n") + ratios + "\n";
    }
    return text;
  }

  /**
   * A PC's curve: `level` ms at 5,000 units, its own bend, `steps` measured, collections `gc` times the usual.
   */
  [[nodiscard]] SProbeCurve MadeUpCurve(
    std::mt19937& random,
    const double level,
    const int steps,
    const double gc = 1.0
  )
  {
    SProbeCurve curve;
    constexpr int kUnits[] = {510, 1510, 3010, 5010, 8010};
    const double power = 0.4 + 1.2 * Unit(random);
    for (int i = 0; i < steps; ++i) {
      const double ms = level * std::pow(kUnits[i] / 5000.0, power) * (0.8 + 0.4 * Unit(random));
      curve.steps.push_back({kUnits[i], ms, ms, ms});
    }
    curve.gcBaseMs = 20.0 * gc * Unit(random);
    curve.gcMsPerByte = 2.0e-6 * gc * Unit(random);
    return curve;
  }

  /**
   * Everything that must be the same; the p99 beat and the game time per real time are estimates.
   */
  void ExpectSame(
    const SSimSpeedPrediction& full,
    const SSimSpeedPrediction& compact
  )
  {
    EXPECT_EQ(full.speed, compact.speed);
    EXPECT_EQ(full.lowest, compact.lowest);
    EXPECT_EQ(full.share, compact.share);
    EXPECT_EQ(full.fromMinute, compact.fromMinute);
    EXPECT_EQ(full.toMinute, compact.toMinute);
    EXPECT_EQ(full.belowShare, compact.belowShare);
    EXPECT_EQ(full.slowAt, compact.slowAt);
    EXPECT_EQ(full.beyond, compact.beyond);
    EXPECT_TRUE(std::isfinite(compact.p99Ms));
    EXPECT_TRUE(std::isfinite(compact.throughput));
  }

  void ExpectSame(
    const SSimSpeedGamePrediction& full,
    const SSimSpeedGamePrediction& compact
  )
  {
    EXPECT_EQ(full.references, compact.references);
    EXPECT_EQ(full.games, compact.games);
    ASSERT_EQ(full.players.size(), compact.players.size());
    for (std::size_t i = 0; i < full.players.size(); ++i) {
      ExpectSame(full.players[i], compact.players[i]);
    }
    ExpectSame(full.game, compact.game);
  }

  /**
   * The same to the last bit, the p99 beat and the game time per real time included.
   */
  void ExpectAllTheSame(
    const SSimSpeedGamePrediction& full,
    const SSimSpeedGamePrediction& exact
  )
  {
    ExpectSame(full, exact);
    EXPECT_FALSE(exact.estimates);
    for (std::size_t i = 0; i < full.players.size(); ++i) {
      EXPECT_EQ(full.players[i].p99Ms, exact.players[i].p99Ms);
      EXPECT_EQ(full.players[i].throughput, exact.players[i].throughput);
    }
    EXPECT_EQ(full.game.p99Ms, exact.game.p99Ms);
    EXPECT_EQ(full.game.throughput, exact.game.throughput);
  }

  /**
   * Writes `source` as the reference file's checksum into a compact file, and then its own checksum.
   */
  void PutRight(
    std::string& bytes,
    const std::uint32_t source
  )
  {
    const auto put = [&bytes](const std::size_t at, const std::uint32_t value) {
      for (std::size_t i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<char>(value >> (8 * i));
      }
    };
    put(16, source); // after the magic, the version and the checksum
    std::uint32_t crc = ~0u;
    for (std::size_t i = 16; i < bytes.size(); ++i) {
      crc ^= static_cast<unsigned char>(bytes[i]);
      for (int k = 0; k < 8; ++k) {
        crc = (crc & 1u) != 0u ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
      }
    }
    put(12, ~crc);
  }

  struct SLobbies
  {
    int count = 0;
    int leastPlayers = 1;
    int mostPlayers = 1;
    double gc = 1.0; // the collections' cost, times the usual
  };

  /**
   * How far the estimated figures were off, over all players and lobbies compared.
   */
  struct SEstimateErrors
  {
    std::vector<double> p99; // share of the true figure
    std::vector<double> throughput;

    void Add(
      const SSimSpeedPrediction& full,
      const SSimSpeedPrediction& compact
    )
    {
      if (full.p99Ms > 0.0) {
        p99.push_back(std::abs(compact.p99Ms / full.p99Ms - 1.0));
        throughput.push_back(std::abs(compact.throughput - full.throughput));
      }
    }
  };

  /**
   * Lobbies of PCs around and past the point where games begin to slow, from the compact file `bytes` of `text`.
   */
  void CompareLobbies(
    const std::string& text,
    const std::string& bytes,
    const unsigned seed,
    const SLobbies& lobbies,
    SEstimateErrors* const errors = nullptr
  )
  {
    std::vector<SSimSpeedReference> games;
    ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
    SSimSpeedCompact compact;
    ASSERT_TRUE(SIMSPEED_ReadCompact(bytes, compact));
    ASSERT_EQ(compact.games.size(), games.size());
    SimSpeedOriginals originals(text);
    std::mt19937 random(seed);
    const int span = lobbies.mostPlayers - lobbies.leastPlayers + 1;
    for (int i = 0; i < lobbies.count; ++i) {
      SCOPED_TRACE("lobby " + std::to_string(i));
      std::vector<SProbeCurve> curves;
      for (int p = lobbies.leastPlayers + static_cast<int>(random() % span); p > 0; --p) {
        // Some probes ended early, after three steps.
        const double level = 10.0 * std::pow(2.0, 5.0 * Unit(random));
        curves.push_back(MadeUpCurve(random, level, i % 3 == 0 ? 3 : 5, lobbies.gc));
      }
      std::vector<const SProbeCurve*> pcs;
      for (const SProbeCurve& curve : curves) {
        pcs.push_back(&curve);
      }
      if (i % 4 == 1) {
        pcs.push_back(nullptr); // a player without a curve
      }
      SSimSpeedGame ask;
      ask.players = 1 + static_cast<int>(random() % 16);
      ask.ai = random() % 2 != 0;
      ask.mapSize = 256 << (random() % 4);
      ask.requested = i % 5 == 0 ? static_cast<int>(random() % 21) - 10 : 0;
      const SSimSpeedGamePrediction full = SIMSPEED_Predict(games, pcs, ask);
      const SSimSpeedGamePrediction got = SIMSPEED_PredictCompact(compact, originals, pcs, ask);
      ExpectSame(full, got);
      if (errors != nullptr) {
        for (std::size_t p = 0; p < full.players.size(); ++p) {
          errors->Add(full.players[p], got.players[p]);
        }
        errors->Add(full.game, got.game);
      }

      // The range the compact form gives holds the time the game holds for 100 beats.
      const std::size_t g = random() % games.size();
      const SSimSpeedReference& game = games[g];
      const SimSpeedCurve line(curves[0]);
      std::vector<double> window;
      std::vector<double> medians;
      double held = 0.0;
      for (std::size_t t = 0; t < game.ratio.size(); ++t) {
        const std::size_t j = std::min(t / static_cast<std::size_t>(game.loadEvery), game.units.size() - 1);
        double ms = static_cast<double>(game.ratio[t]) * line(game.units[j]);
        if (game.collected[t] != 0u) {
          ms += line.Collection(static_cast<double>(game.heapKb[j]) * 1024.0);
        }
        window.push_back(ms);
        const std::size_t size = std::min<std::size_t>(window.size(), 24);
        std::vector<double> sorted(window.end() - static_cast<std::ptrdiff_t>(size), window.end());
        std::sort(sorted.begin(), sorted.end());
        medians.push_back(sorted[size / 2]);
        if (medians.size() >= 100) {
          held = std::max(held, *std::min_element(medians.end() - 100, medians.end()));
        }
      }
      const SSimSpeedHeldRange range = SIMSPEED_HeldRange(compact.games[g], {&curves[0]});
      EXPECT_LE(range.low, held);
      EXPECT_GE(range.high, held);
    }
  }
} // namespace

TEST(
  SimSpeedCompact,
  AnswersAsTheReferenceGamesDo
)
{
  for (unsigned seed = 1; seed <= 6; ++seed) {
    SCOPED_TRACE("file " + std::to_string(seed));
    const std::string text = MadeUpText(seed, 14);
    CompareLobbies(text, SIMSPEED_MakeCompact(text), 100 + seed, {.count = 24, .mostPlayers = 5});
  }
}

TEST(
  SimSpeedCompact,
  AnswersAsTheReferenceGamesDoForSixteenPcs
)
{
  // Many different PCs take turns in being the slowest one, also with collections ten times as long.
  for (unsigned seed = 21; seed <= 24; ++seed) {
    SCOPED_TRACE("file " + std::to_string(seed));
    const std::string text = MadeUpText(seed, 14);
    const SLobbies full{.count = 6, .leastPlayers = 12, .mostPlayers = 16, .gc = seed % 2 == 0 ? 10.0 : 1.0};
    CompareLobbies(text, SIMSPEED_MakeCompact(text), 100 + seed, full);
  }
}

TEST(
  SimSpeedCompact,
  AnswersAsTheShippedGamesDo
)
{
  // From the file as it is shipped, not one made here.
  const std::string bytes = FileBytes("reference.bin");
  SEstimateErrors errors;
  CompareLobbies(ShippedText(), bytes, 7, {.count = 8, .mostPlayers = 3}, &errors);
  CompareLobbies(ShippedText(), bytes, 8, {.count = 1, .leastPlayers = 16, .mostPlayers = 16}, &errors);
  CompareLobbies(ShippedText(), bytes, 9, {.count = 3, .mostPlayers = 3, .gc = 10.0}, &errors);

  // The two estimated figures. Over 8,750 comparisons half of the p99 beats were within 0.6 to 4.6 % by the kind of
  // PC, and the furthest was 24 % off; the game time per real time was at most 0.54 off.
  ASSERT_GT(errors.p99.size(), 20u);
  std::sort(errors.p99.begin(), errors.p99.end());
  std::sort(errors.throughput.begin(), errors.throughput.end());
  EXPECT_LT(errors.p99[errors.p99.size() / 2], 0.06);
  EXPECT_LT(errors.p99.back(), 0.35);
  EXPECT_LT(errors.throughput[errors.throughput.size() / 2], 0.08);
  EXPECT_LT(errors.throughput.back(), 0.7);
}

TEST(
  SimSpeedCompact,
  APcExactlyAtTheLineIsAnsweredByTheRule
)
{
  // Every beat of the game takes 100 ms on this PC, or a hair more or less: +0 holds to within 1e-9 dB.
  std::string text = "scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 10 400\nu 0";
  for (int j = 1; j < 40; ++j) {
    text += ",0";
  }
  text += "\nh 0";
  for (int j = 1; j < 40; ++j) {
    text += ",0";
  }
  text += "\nr ";
  for (int t = 0; t < 400; ++t) {
    text += "Q$";
  }
  text += "\n";
  std::vector<SSimSpeedReference> games;
  ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
  SSimSpeedCompact compact;
  ASSERT_TRUE(SIMSPEED_ReadCompact(SIMSPEED_MakeCompact(text), compact));
  SimSpeedOriginals originals(text);
  int slow = 0;
  for (const double off : {-1e-6, -1e-9, -1e-10, -1e-12, 0.0, 1e-12, 1e-10, 1e-9, 1e-6, 1e-3}) {
    SProbeCurve curve;
    const double ms = 100.0 * (1.0 + off);
    curve.steps = {{510, ms, ms, ms}, {1510, ms, ms, ms}, {3010, ms, ms, ms}};
    const SSimSpeedGame ask;
    const SSimSpeedGamePrediction full = SIMSPEED_Predict(games, {&curve}, ask);
    ExpectSame(full, SIMSPEED_PredictCompact(compact, originals, {&curve}, ask));
    slow += full.game.share < 1.0 ? 1 : 0;
  }
  EXPECT_GT(slow, 0); // the two sides of the line were both there
  EXPECT_LT(slow, 10);
}

TEST(
  SimSpeedCompact,
  DamagedAndOtherFilesAreRefused
)
{
  const std::string bytes = SIMSPEED_MakeCompact(MadeUpText(3, 4));
  SSimSpeedCompact out;
  ASSERT_TRUE(SIMSPEED_ReadCompact(bytes, out));
  const std::uint32_t source = out.source;
  for (std::size_t size = 0; size < bytes.size(); size += size < 200 ? 1 : 37) {
    ASSERT_FALSE(SIMSPEED_ReadCompact(bytes.substr(0, size), out)) << size;
  }
  EXPECT_FALSE(SIMSPEED_ReadCompact(bytes + '\0', out));
  std::mt19937 random(5);
  for (int i = 0; i < 2000; ++i) {
    std::string changed = bytes;
    changed[random() % changed.size()] ^= static_cast<char>(1u << (random() % 8));
    ASSERT_FALSE(SIMSPEED_ReadCompact(changed, out));
  }
  std::string next = bytes; // the format's next version, whole in itself
  next[8] = static_cast<char>(next[8] + 1);
  EXPECT_FALSE(SIMSPEED_ReadCompact(next, out));
  EXPECT_EQ(out.source, source); // a refused file changes nothing
  EXPECT_TRUE(SIMSPEED_MakeCompact("not a reference file").empty());
  // A game with no 100 beats can't hold a speed for as long; the format has none.
  EXPECT_TRUE(
    SIMSPEED_MakeCompact("scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 10 2\nu 1\nh 1\nr Q$Q$\n").empty()
  );
}

TEST(
  SimSpeedCompact,
  TheReferenceFileAnswersWhenTheCompactOneCannot
)
{
  const std::string text = MadeUpText(11, 14);
  const std::string other = MadeUpText(12, 14);
  const std::string bytes = SIMSPEED_MakeCompact(text);
  std::string damaged = bytes;
  damaged[damaged.size() / 2] ^= 4;
  std::vector<SSimSpeedReference> games;
  ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
  std::mt19937 random(9);
  const SProbeCurve curve = MadeUpCurve(random, 75.0, 5);
  SSimSpeedGame ask;
  ask.players = 6;
  const SSimSpeedGamePrediction full = SIMSPEED_Predict(games, {&curve}, ask);

  struct SCase
  {
    std::string compact;
    bool used;
  };
  for (const SCase& c :
       {SCase{bytes, true}, SCase{"", false}, SCase{damaged, false}, SCase{SIMSPEED_MakeCompact(other), false}}) {
    SimSpeedReferences references([&text] {
      return text;
    }, [&c] {
      return c.compact;
    });
    EXPECT_EQ(references.Count(true), games.size());
    EXPECT_EQ(references.CompactProblem().empty(), c.used) << references.CompactProblem();
    const SSimSpeedGamePrediction got = references.Predict(true, {&curve}, ask);
    ExpectSame(full, got);
    EXPECT_EQ(full.game.p99Ms == got.game.p99Ms, !c.used); // the original's own figure, not the estimate
    const std::vector<SSimSpeedWeighted> played = references.PlayedRatios(true, ask);
    const std::vector<SSimSpeedWeighted> expected = references.PlayedRatios(false, ask);
    ASSERT_EQ(played.size(), expected.size());
    for (std::size_t i = 0; i < played.size(); ++i) {
      EXPECT_EQ(played[i].value, expected[i].value);
      EXPECT_EQ(played[i].weight, expected[i].weight);
    }
  }

  // The switch off: the compact file isn't even read.
  SimSpeedReferences off([&text] {
    return text;
  }, []() -> std::string {
    throw std::logic_error("read");
  });
  const SSimSpeedGamePrediction got = off.Predict(false, {&curve}, ask);
  ExpectSame(full, got);
  EXPECT_EQ(full.game.p99Ms, got.game.p99Ms);
  EXPECT_EQ(full.game.throughput, got.game.throughput);

  SimSpeedReferences nothing([] {
    return std::string{};
  }, [] {
    return std::string{};
  });
  EXPECT_EQ(nothing.Count(true), 0u);
  EXPECT_EQ(nothing.Count(false), 0u);
}

TEST(
  SimSpeedCompact,
  WhateverTheCompactFileSaysTheExactAnswerIsTheReferenceGames
)
{
  // The compact file of games that differ from the reference file's only in the order of their beats, or a damaged one,
  // each with its checksums put right. Such a file can be accepted. The first answer from it may be wrong; the exact
  // one that follows never is, and the file is given up when the two differ.
  const std::string text = MadeUpText(31, 14);
  std::string turned;
  for (std::size_t at = 0; at < text.size();) {
    const std::size_t end = text.find('\n', at) + 1;
    std::string line = text.substr(at, end - at);
    if (line[0] == 'r' && line[1] == ' ') {
      for (std::size_t i = 2, j = line.size() - 3; i < j; i += 2, j -= 2) {
        std::swap(line[i], line[j]);
        std::swap(line[i + 1], line[j + 1]);
      }
    }
    turned += line;
    at = end;
  }
  std::vector<SSimSpeedReference> games;
  ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
  std::mt19937 random(4);
  int refused = 0;
  int wrong = 0;
  int right = 0;
  for (int i = 0; i < 400; ++i) {
    SCOPED_TRACE(i);
    std::string bytes = SIMSPEED_MakeCompact(i < 20 ? turned : text);
    for (int n = i < 20 ? 0 : 1 + static_cast<int>(random() % 3); n > 0; --n) {
      bytes[20 + random() % (bytes.size() - 20)] = static_cast<char>(random());
    }
    PutRight(bytes, SIMSPEED_SourceSum(text));
    SimSpeedReferences references([&text] {
      return text;
    }, [&bytes] {
      return bytes;
    });
    EXPECT_EQ(references.Count(true), 14u);
    if (!references.CompactProblem().empty()) {
      ++refused;
      continue;
    }
    std::vector<SProbeCurve> curves;
    std::vector<const SProbeCurve*> pcs;
    for (int p = 0; p < 3; ++p) {
      curves.push_back(MadeUpCurve(random, 50.0 + 100.0 * Unit(random), 5));
    }
    for (const SProbeCurve& curve : curves) {
      pcs.push_back(&curve);
    }
    SSimSpeedGame ask;
    ask.players = 1 + i % 16;
    ask.mapSize = 256 << (i % 4);
    const SSimSpeedGamePrediction quick = references.Predict(true, pcs, ask);
    const std::optional<SSimSpeedGamePrediction> exact = references.Exact(quick, pcs, ask, nullptr);
    ASSERT_TRUE(exact.has_value());
    ExpectAllTheSame(SIMSPEED_Predict(games, pcs, ask), *exact);
    (references.CompactProblem().empty() ? right : wrong) += 1;
  }
  EXPECT_GT(refused, 0);
  EXPECT_GT(wrong, 0);
  EXPECT_GT(right, 0);
}

TEST(
  SimSpeedCompact,
  ACompactFileOfOtherGamesIsRefused
)
{
  const std::string text = MadeUpText(31, 14);
  const std::size_t second = text.find("\nreplay 2 ") + 1;
  const std::string fewer = text.substr(0, second);
  std::string bytes = SIMSPEED_MakeCompact(text);
  PutRight(bytes, SIMSPEED_SourceSum(fewer));
  SimSpeedReferences references([&fewer] {
    return fewer;
  }, [&bytes] {
    return bytes;
  });
  EXPECT_EQ(references.Count(true), 1u);
  EXPECT_NE(references.CompactProblem(), "");

  SSimSpeedCompact compact;
  ASSERT_TRUE(SIMSPEED_ReadCompact(bytes, compact));
  const SimSpeedOriginals originals(text);
  EXPECT_TRUE(originals.SameGames(compact));
  const auto differs = [&](const auto change) {
    SSimSpeedCompact other = compact;
    change(other);
    return !originals.SameGames(other);
  };
  EXPECT_TRUE(differs([](SSimSpeedCompact& c) {
    c.heads[3].id += "0";
  }));
  EXPECT_TRUE(differs([](SSimSpeedCompact& c) {
    ++c.heads[3].players;
  }));
  EXPECT_TRUE(differs([](SSimSpeedCompact& c) {
    c.heads[3].ai = !c.heads[3].ai;
  }));
  EXPECT_TRUE(differs([](SSimSpeedCompact& c) {
    c.heads[13].mapSize *= 2.0;
  }));
  EXPECT_TRUE(differs([](SSimSpeedCompact& c) {
    --c.games[0].beats;
  }));
}

TEST(
  SimSpeedCompact,
  TheExactFiguresFollowTheQuickAnswer
)
{
  const std::string text = MadeUpText(41, 14);
  const std::string bytes = SIMSPEED_MakeCompact(text);
  std::vector<SSimSpeedReference> games;
  ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
  SimSpeedReferences references([&text] {
    return text;
  }, [&bytes] {
    return bytes;
  });
  std::mt19937 random(8);
  for (int i = 0; i < 20; ++i) {
    SCOPED_TRACE(i);
    std::vector<SProbeCurve> curves;
    std::vector<const SProbeCurve*> pcs{nullptr};
    for (int p = 0; p <= i % 5; ++p) {
      curves.push_back(MadeUpCurve(random, 20.0 + 150.0 * Unit(random), 5));
    }
    for (const SProbeCurve& curve : curves) {
      pcs.push_back(&curve);
    }
    SSimSpeedGame ask;
    ask.players = 1 + i % 16;
    ask.requested = i % 3 == 0 ? 4 : 0;
    const SSimSpeedGamePrediction quick = references.Predict(true, pcs, ask);
    EXPECT_TRUE(quick.estimates);
    int asked = 0;
    EXPECT_FALSE(references.Exact(quick, pcs, ask, [&asked] {
      return ++asked == 3;
    }));
    const std::optional<SSimSpeedGamePrediction> exact = references.Exact(quick, pcs, ask, nullptr);
    ASSERT_TRUE(exact.has_value());
    ExpectAllTheSame(SIMSPEED_Predict(games, pcs, ask), *exact);
  }
  EXPECT_EQ(references.CompactProblem(), "");
}

TEST(
  SimSpeedCompact,
  AnswersForAnyCurveTheLobbyAccepts
)
{
  // PROBE_ParseCurve's whole range: 2 to 32 steps, 0 ms to 100 s, falling times, 0 to a million units, and collection
  // lines that go below 0.
  for (unsigned seed = 51; seed <= 53; ++seed) {
    const std::string text = MadeUpText(seed, 14);
    std::vector<SSimSpeedReference> games;
    ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
    SSimSpeedCompact compact;
    ASSERT_TRUE(SIMSPEED_ReadCompact(SIMSPEED_MakeCompact(text), compact));
    SimSpeedOriginals originals(text);
    std::mt19937 random(seed);
    for (int i = 0; i < 120; ++i) {
      SCOPED_TRACE("file " + std::to_string(seed) + " lobby " + std::to_string(i));
      std::vector<SProbeCurve> curves(1 + random() % 6);
      std::vector<const SProbeCurve*> pcs;
      for (SProbeCurve& curve : curves) {
        const int kind = static_cast<int>(random() % 4);
        const double widest = kind == 0 ? 1.0e6 / 32.0 : kind == 1 ? 3.0 : 1000.0;
        int units = kind == 2 ? 0 : static_cast<int>(random() % 1000);
        for (int step = 2 + static_cast<int>(random() % 31); step > 0; --step) {
          double ms = std::pow(10.0, -4.0 + 9.0 * Unit(random));
          if (kind != 3) {
            ms = random() % 7 == 0 ? 0.0 : 200.0 * Unit(random);
          }
          curve.steps.push_back({units, ms, ms, ms});
          units += 1 + static_cast<int>(widest * Unit(random));
        }
        curve.gcBaseMs = (random() % 3 == 0 ? 1.0e5 : 100.0) * (2.0 * Unit(random) - 1.0);
        curve.gcMsPerByte = (random() % 5 == 0 ? 1.0 : 1.0e-5) * (2.0 * Unit(random) - 1.0);
        SProbeCurve read; // the lobby would take it
        ASSERT_TRUE(PROBE_ParseCurve(PROBE_FormatCurve(curve), read));
      }
      for (const SProbeCurve& curve : curves) {
        pcs.push_back(&curve);
      }
      SSimSpeedGame ask;
      ask.players = 1 + static_cast<int>(random() % 16);
      ask.mapSize = 256 << (random() % 4);
      ask.requested = static_cast<int>(random() % 21) - 10;
      ExpectSame(SIMSPEED_Predict(games, pcs, ask), SIMSPEED_PredictCompact(compact, originals, pcs, ask));
    }
  }
}

TEST(
  SimSpeedCompact,
  TwoPcsAHairApartBothCount
)
{
  // Two curves that are the same line in real numbers, one with a step more. At every bend the first takes at least as
  // long, yet rounding puts the second above it at some units in between. A game that stays at such units, with the
  // speed's line between the two times, is slowed down by the second PC alone.
  std::mt19937 random(3);
  int found = 0;
  for (int i = 0; i < 400000 && found < 25; ++i) {
    const int units = 520 + static_cast<int>(random() % 900);
    const int between = 520 + static_cast<int>(random() % 900);
    const double low = 20.0 + 60.0 * Unit(random);
    SProbeCurve one;
    one.steps = {{510, low, 0.0, 0.0}, {1510, 150.0 + 100.0 * Unit(random), 0.0, 0.0}, {3010, 400.0, 0.0, 0.0}};
    // To the line: 100 ms and 1e-9 dB, give or take a few steps of a double.
    const double off = 1.0 + 1.0e-9 * 0.2302585092994046 + (static_cast<int>(random() % 17) - 8) * 0x1p-53;
    const double scale = 100.0 * off / SimSpeedCurve(one)(units);
    for (SProbeCurveStep& step : one.steps) {
      step.meanMs *= scale;
    }
    const SimSpeedCurve first(one);
    SProbeCurve two = one;
    two.steps.insert(two.steps.begin() + 1, {between, first(between), 0.0, 0.0});
    const SimSpeedCurve second(two);
    const bool above = first(0.0) >= second(0.0) && first(510.0) >= second(510.0) &&
      first(between) >= second(between) && first(1510.0) >= second(1510.0) && first(3010.0) >= second(3010.0) &&
      first(1.0e6) >= second(1.0e6);
    if (!above || SIMSPEED_SpeedOf(first(units)) != 0 || SIMSPEED_SpeedOf(second(units)) != -1) {
      continue;
    }
    ++found;
    std::string text =
      "scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 400 400\nu " + std::to_string(units) + "\nh 0\nr ";
    for (int t = 0; t < 400; ++t) {
      text += "Q$";
    }
    text += "\n";
    std::vector<SSimSpeedReference> games;
    ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
    SSimSpeedCompact compact;
    ASSERT_TRUE(SIMSPEED_ReadCompact(SIMSPEED_MakeCompact(text), compact));
    SimSpeedOriginals originals(text);
    const std::vector<const SProbeCurve*> pcs{&one, &two};
    const SSimSpeedGamePrediction full = SIMSPEED_Predict(games, pcs, {});
    EXPECT_EQ(full.game.speed, -1);
    ExpectSame(full, SIMSPEED_PredictCompact(compact, originals, pcs, {}));
    ExpectSame(
      SIMSPEED_Predict(games, {&two, &one}, {}), SIMSPEED_PredictCompact(compact, originals, {&two, &one}, {})
    );
  }
  EXPECT_GT(found, 0);
}

TEST(
  SimSpeedCompact,
  OnOneStretchTwoPcsAHairApartBothCount
)
{
  // Two PCs as slow as the typical PC times one factor, one with a step more and quicker with many units. Their ratio
  // to the typical PC is one number in real numbers, so there is no width that would keep both: only the margin does.
  constexpr std::pair<int, double> kUsual[] = {
    {2, 0.6}, {500, 3.6}, {1500, 7.0}, {3000, 12.0}, {5000, 27.0}, {8000, 33.0}
  };
  std::mt19937 random(5);
  int found = 0;
  for (int i = 0; i < 400000 && found < 25; ++i) {
    const int units = 520 + static_cast<int>(random() % 900);
    const int between = 520 + static_cast<int>(random() % 900);
    const double off = 1.0 + 1.0e-9 * 0.2302585092994046 + (static_cast<int>(random() % 17) - 8) * 0x1p-53;
    SProbeCurve one;
    for (const auto& [at, ms] : kUsual) {
      one.steps.push_back({at, ms, 0.0, 0.0});
    }
    const double scale = 100.0 * off / SimSpeedCurve(one)(units);
    for (SProbeCurveStep& step : one.steps) {
      step.meanMs *= scale;
    }
    const SimSpeedCurve first(one);
    SProbeCurve two = one;
    two.steps.back().meanMs *= 0.95;
    two.steps.insert(two.steps.begin() + 2, {between, first(between), 0.0, 0.0});
    const SimSpeedCurve second(two);
    if (SIMSPEED_SpeedOf(first(units)) != 0 || SIMSPEED_SpeedOf(second(units)) != -1) {
      continue;
    }
    ++found;
    std::string text =
      "scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 400 400\nu " + std::to_string(units) + "\nh 0\nr ";
    for (int t = 0; t < 400; ++t) {
      text += "Q$";
    }
    text += "\n";
    std::vector<SSimSpeedReference> games;
    ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
    SSimSpeedCompact compact;
    ASSERT_TRUE(SIMSPEED_ReadCompact(SIMSPEED_MakeCompact(text), compact));
    SimSpeedOriginals originals(text);
    for (const std::vector<const SProbeCurve*>& pcs :
         {std::vector<const SProbeCurve*>{&one, &two}, std::vector<const SProbeCurve*>{&two, &one}}) {
      const SSimSpeedGamePrediction full = SIMSPEED_Predict(games, pcs, {});
      EXPECT_EQ(full.game.speed, -1);
      ExpectSame(full, SIMSPEED_PredictCompact(compact, originals, pcs, {}));
    }
  }
  EXPECT_EQ(found, 25);
}

TEST(
  SimSpeedCompact,
  NearlyEqualPcsAnswerAsTheReferenceGamesDo
)
{
  // Copies of one PC that differ by nothing, by a step of a double, or by up to 1e-5, in their beats and collections.
  const std::string text = MadeUpText(61, 14);
  std::vector<SSimSpeedReference> games;
  ASSERT_TRUE(SIMSPEED_ParseReferences(text, games));
  SSimSpeedCompact compact;
  ASSERT_TRUE(SIMSPEED_ReadCompact(SIMSPEED_MakeCompact(text), compact));
  SimSpeedOriginals originals(text);
  std::mt19937 random(6);
  constexpr double kOff[] = {0.0, 0x1p-52, 1e-15, 1e-13, 1e-10, 1e-8, 1e-7, 1e-6, 3e-6, 1e-5};
  for (int i = 0; i < 60; ++i) {
    SCOPED_TRACE(i);
    std::vector<SProbeCurve> curves(4, MadeUpCurve(random, 60.0 + 80.0 * Unit(random), 5, 5.0));
    std::vector<const SProbeCurve*> pcs;
    for (SProbeCurve& curve : curves) {
      const auto near = [&random, &kOff](const double value) {
        return value * (1.0 + (random() % 2 == 0 ? 1.0 : -1.0) * kOff[random() % std::size(kOff)]);
      };
      const double all = near(1.0);
      for (SProbeCurveStep& step : curve.steps) {
        step.meanMs = i % 2 == 0 ? step.meanMs * all : near(step.meanMs);
      }
      curve.gcBaseMs = near(curve.gcBaseMs) * (i % 3 == 0 ? -1.0 : 1.0);
      curve.gcMsPerByte = near(curve.gcMsPerByte);
      pcs.push_back(&curve);
    }
    SSimSpeedGame ask;
    ask.players = 1 + i % 16;
    ask.mapSize = 256 << (i % 4);
    ExpectSame(SIMSPEED_Predict(games, pcs, ask), SIMSPEED_PredictCompact(compact, originals, pcs, ask));
  }
}

TEST(
  SimSpeedCompact,
  AMissingOriginalGameIsReported
)
{
  // What sends a prediction back to the reference file.
  SimSpeedOriginals originals("scfa-simspeed-reference 1\nreplay 1 2 0 512 1000 10 2\nu 1\nh 1\nr Q$\n");
  EXPECT_THROW((void)originals.Game(0), std::runtime_error); // half its beats
  EXPECT_THROW((void)originals.Game(1), std::runtime_error);
  EXPECT_THROW((void)SimSpeedOriginals("").Game(0), std::runtime_error);
}

TEST(
  SimSpeedCompact,
  LineEndsDoNotChangeTheSource
)
{
  std::string windows;
  for (const char c : std::string("scfa-simspeed-reference 1\n# x\n")) {
    windows += c == '\n' ? "\r\n" : std::string(1, c);
  }
  EXPECT_EQ(SIMSPEED_SourceSum("scfa-simspeed-reference 1\n# x\n"), SIMSPEED_SourceSum(windows));
  EXPECT_NE(
    SIMSPEED_SourceSum("scfa-simspeed-reference 1\n# x\n"), SIMSPEED_SourceSum("scfa-simspeed-reference 1\n# y\n")
  );
}

TEST(
  SimSpeedCompact,
  TheShippedFileIsThatOfTheShippedGames
)
{
  const std::string made = SIMSPEED_MakeCompact(ShippedText());
  ASSERT_FALSE(made.empty());
  if (std::getenv("SCFA_SIMSPEED_WRITE") != nullptr) {
    std::ofstream(std::string(SCFA_SIMSPEED_DATA) + "/reference.bin", std::ios::binary) << made;
  }
  const std::string shipped = FileBytes("reference.bin");
  SSimSpeedCompact ours;
  SSimSpeedCompact file;
  ASSERT_TRUE(SIMSPEED_ReadCompact(made, ours));
  ASSERT_TRUE(SIMSPEED_ReadCompact(shipped, file)) << "run this program with SCFA_SIMSPEED_WRITE=1";
  EXPECT_EQ(file.source, ours.source) << "run this program with SCFA_SIMSPEED_WRITE=1";
  EXPECT_EQ(shipped.size(), made.size());
  // Another C library may round a logarithm the other way, one step of 1/1024 doubling; a range stays a range then.
  ASSERT_EQ(file.games.size(), ours.games.size());
  const auto near = [](const double a, const double b) {
    return a == b || std::abs(a / b - 1.0) < 1.5e-3;
  };
  for (std::size_t g = 0; g < ours.games.size(); ++g) {
    EXPECT_EQ(file.games[g].beats, ours.games[g].beats);
    EXPECT_NEAR(file.games[g].playedRatio, ours.games[g].playedRatio, 1e-9);
    ASSERT_EQ(file.games[g].stretches.size(), ours.games[g].stretches.size());
    for (std::size_t k = 0; k < ours.games[g].stretches.size(); ++k) {
      const SSimSpeedStretch& a = file.games[g].stretches[k];
      const SSimSpeedStretch& b = ours.games[g].stretches[k];
      ASSERT_TRUE(
        near(a.medianLow, b.medianLow) && near(a.medianHigh, b.medianHigh) && near(a.heldLow, b.heldLow) &&
        near(a.heldHigh, b.heldHigh) && near(a.mean, b.mean) && near(a.heapKb, b.heapKb) &&
        a.firstCell == b.firstCell && a.lastCell == b.lastCell
      ) << "game "
        << g << " stretch " << k;
    }
    for (const auto groups : {&SSimSpeedCompactGame::slowest, &SSimSpeedCompactGame::collections}) {
      const std::vector<SSimSpeedBeatGroup>& a = file.games[g].*groups;
      const std::vector<SSimSpeedBeatGroup>& b = ours.games[g].*groups;
      ASSERT_EQ(a.size(), b.size());
      for (std::size_t k = 0; k < a.size(); ++k) {
        ASSERT_TRUE(
          a[k].beats == b[k].beats && near(a[k].ms, b[k].ms) && near(a[k].units, b[k].units) &&
          near(a[k].heapKb, b[k].heapKb)
        ) << "game "
          << g << " group " << k;
      }
    }
  }
}
