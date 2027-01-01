// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The two commands that play a server's game again and hold its beats against the server's (tools/replays/ServerGame):
// what they make of the files of both sides. No game is played and no server asked.

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "tools/replays/ServerGame.h"
#include "ReplayFakes.h"

#include "tools/replays/Commands.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace
{
  using namespace scfa::replays;
  using namespace scfa::replays::fakes;

  std::string Sums(
    int beats
  )
  {
    std::string text;
    for (int beat = 1; beat <= beats; ++beat) {
      text += std::to_string(beat) + " a\n";
    }
    return text;
  }

  class ServerGame : public testing::Test
  {
  protected:
    TemporaryFolder folder{"tests"};
  };

  TEST_F(
    ServerGame,
    ItsBeatsAreHeldAgainstThoseOfAnotherBuild
  )
  {
    const BeatLines server{{1, "a"}, {2, "b"}, {3, "c"}};
    EXPECT_TRUE(HoldAgainst("", server, {{1, "a"}, {2, "b"}, {4, "d"}}).Same());
    const Held other = HoldAgainst("", server, {{2, "x"}, {3, "x"}});
    EXPECT_FALSE(other.Same());
    EXPECT_EQ(other.common, 2u);
    EXPECT_EQ(other.different, 2u);
    EXPECT_EQ(other.first, 2);
    EXPECT_FALSE(HoldAgainst("", server, {{9, "a"}}).Same()) << "nothing was compared";
    EXPECT_FALSE(HoldAgainst("", server, {{1, "a"}, {2, "b"}}, true).Same()) << "beat 3 is missing";
  }

  TEST_F(
    ServerGame,
    TheChecksumsOfTheOriginalGameAreInItsLogs
  )
  {
    const std::string sum(32, 'c');
    const auto last = [](int beat, const std::string& value) {
      return "a line\r\nbeat " + std::to_string(beat) + " final checksum: " + value + "\r\n";
    };
    Save(folder / "logs/2026-01-01/beat00050.log", last(50, std::string(32, 'a')));
    Save(folder / "logs/2026-01-02/beat00049.log", last(49, std::string(32, '0')));
    Save(folder / "logs/2026-01-02/beat00050.log", last(50, sum));
    const BeatLines newest{{50, sum}};
    EXPECT_EQ(BeatsOfSyncLogs(folder / "logs"), newest);
    EXPECT_EQ(BeatsOfSyncLogs(folder / "logs/2026-01-02"), newest);
    EXPECT_TRUE(BeatsOfSyncLogs(folder / "nowhere").empty());
  }

  /**
   * The stand-in for headless writes the beats 1 to 11, and says that the recording was played to beat 1000.
   */
  TEST_F(
    ServerGame,
    TheVerdictGoesIntoTheServersResult
  )
  {
    Save(folder / "game/game.scfareplay", Stream(Beats(1000)));
    Save(folder / "game/digests.txt", Sums(10));
    const auto play = [&](const std::string& args) {
      Save(folder / "game/result.json", R"({"winner": 1, "verification": 0})");
      testing::internal::CaptureStdout();
      const int status = ServerGameCommand(
        {"--folder",
         TextOf(folder / "game"),
         "--headless",
         SCFA_TEST_HEADLESS,
         "--init",
         "init.lua",
         "--engine-args=" + args}
      );
      const std::string said = testing::internal::GetCapturedStdout();
      const JsonNode result = LoadJson(folder / "game/result.json");
      EXPECT_EQ(WholeIn(result, "winner"), 1);
      const JsonNode& verification = Need(result, "verification");
      EXPECT_EQ(verification.String("verdict"), status == 0 ? "pass" : "fail");
      return said + verification.String("verdict") + " " + Written(Need(verification, "comparisons"));
    };
    EXPECT_PRED_FORMAT2(testing::IsSubstring, "checksums: the same, 10 beats in both, 0 differ\npass", play(""));
    EXPECT_PRED_FORMAT2(
      testing::IsSubstring, "checksums: FAILED, 10 beats in both, 1 differ, the first is 7\nfail", play("leaks")
    );
    EXPECT_PRED_FORMAT2(testing::IsSubstring, "\"error\": \"headless ended with 3 at beat -1\"", play("dies"));
  }

  TEST_F(
    ServerGame,
    ItsEventsAreReadInPiecesOfAnySize
  )
  {
    const std::string stream =
      ": events\n\nevent: status\ndata: {\"beat\":7,\"md5\":\"no\"}\n\nevent: checksum\r\n"
      "data: {\"beat\":50,\"md5\":\"abc\"}\r\n\r\nevent: checksum\ndata: {\"beat\":100,\"md5\":\"def\"}\n\n";
    for (const std::size_t size : {1u, 7u, 1000u}) {
      ServerEvents events;
      for (std::size_t at = 0; at < stream.size(); at += size) {
        events.Read(std::string_view(stream).substr(at, size));
      }
      EXPECT_EQ(events.checksums, (BeatLines{{50, "abc"}, {100, "def"}}));
      EXPECT_FALSE(events.ended);
      events.Read("event: game_ended\ndata: {}\n");
      EXPECT_TRUE(events.ended);
    }
  }

  TEST_F(
    ServerGame,
    TheServerIsToldOfTheFirstDifference
  )
  {
    LiveComparison good(2);
    EXPECT_TRUE(good.Look({{1, "a"}}, {{1, "a"}, {2, "b"}}).empty());
    const std::vector<LiveComparison::Word> words = good.Look({{1, "a"}, {2, "b"}}, {{1, "a"}, {2, "b"}, {3, "c"}});
    ASSERT_EQ(words.size(), 1u);
    EXPECT_EQ(words[0].verdict + " " + words[0].reason, "ok 2 checksums equal");
    EXPECT_EQ(words[0].beat, 2);
    EXPECT_EQ(good.End(0)->verdict, "ok");
    EXPECT_EQ(good.End(3)->verdict, "stopped");
    EXPECT_EQ(LiveComparison(2).End(0)->verdict, "stopped") << "nothing was compared";

    LiveComparison bad(1);
    const BeatLines server{{1, "x"}, {2, "x"}, {3, "x"}};
    const std::vector<LiveComparison::Word> alert = bad.Look(server, {{1, "a"}, {2, "a"}, {3, "x"}});
    ASSERT_EQ(alert.size(), 1u) << "one alert is enough";
    EXPECT_EQ(alert[0].verdict + " " + alert[0].reason, "mismatch server x, here a");
    EXPECT_EQ(alert[0].beat, 1);
    EXPECT_TRUE(bad.Differs());
    EXPECT_FALSE(bad.End(0).has_value());
  }
} // namespace
