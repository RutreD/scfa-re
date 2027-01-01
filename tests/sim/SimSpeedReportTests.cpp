// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The sim-speed report of a played game (headless/SimSpeedReport.h, issue #779): what it holds, what it leaves out, and
// that nothing is sent without the player's consent. Nothing here sends.

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "headless/SimSpeedReport.h"
#include "legacy/containers/String.h"
#include "moho/sim/DesyncTelemetry.h"

namespace
{
  using moho::SSimLoadRecord;
  using scfa::headless::SIMSPEED_ReportJson;
  using scfa::headless::SSimSpeedReportGame;

  /**
   * A game of `beats` beats from tick `firstBeat`: `ms(beat)` each, one collection every 70, a load every 10.
   */
  template <typename TMs, typename TUnits>
  std::vector<SSimLoadRecord> Game(
    const std::uint32_t beats,
    const TMs ms,
    const TUnits units,
    const std::uint32_t firstBeat = 0
  )
  {
    std::vector<SSimLoadRecord> out;
    for (std::uint32_t i = 0; i < beats; ++i) {
      if (i % 10 == 0) {
        SSimLoadRecord load;
        load.kind = SSimLoadRecord::EKind::Load;
        load.units = units(i);
        load.luaKilobytes = 50000;
        out.push_back(load);
      }
      SSimLoadRecord d;
      d.kind = SSimLoadRecord::EKind::Dispatch;
      d.beat = firstBeat + i;
      d.collections = i % 70 == 69 ? 1u : 0u;
      d.dispatchNanoseconds = static_cast<std::uint64_t>(ms(i) * 1.0e6);
      d.atNanoseconds = 7'000'000'000ull + i * 100'000'000ull; // a beat every 100 ms
      out.push_back(d);
    }
    return out;
  }

  SSimSpeedReportGame PlayedGame()
  {
    SSimSpeedReportGame game;
    game.id = "424242";
    game.map = "SCMP_009";
    game.simMods = 2;
    game.logicalCpus = 16;
    game.build = "abc x64";
    game.game.players = 8;
    game.game.ai = true;
    game.game.mapSize = 1024.0;
    return game;
  }

  bool Has(
    const std::string& text,
    const std::string& part
  )
  {
    return text.find(part) != std::string::npos;
  }
} // namespace

TEST(
  SimSpeedReport,
  HoldsTheGameTheCurveAndTheBeats
)
{
  // 5 minutes at 300 units and 20 ms, then 5 at 1200 units and 120 ms: that half runs at -1.
  const auto records = Game(6000, [](const std::uint32_t i) {
    return i < 3000 ? 20.0 : 120.0;
  }, [](const std::uint32_t i) {
    return i < 3000 ? 300u : 1200u;
  });
  scfa::headless::SSimSpeedCorrection correction;
  correction.count = 3;
  correction.factor = 1.25;
  const std::string json = SIMSPEED_ReportJson(PlayedGame(), "1|abc|CPU \"X\"|16", correction, records);

  EXPECT_TRUE(json.starts_with("{\"format\":1,\"build\":\"abc x64\",\"cpus\":16,"));
  EXPECT_TRUE(Has(
    json, "\"game\":{\"id\":\"424242\",\"map\":\"SCMP_009\",\"map_size\":1024,\"players\":8,\"ai\":true,\"sim_mods\":2}"
  ));
  EXPECT_TRUE(Has(json, "\"curve\":\"1|abc|CPU \\\"X\\\"|16\""));
  EXPECT_TRUE(Has(json, "\"correction\":{\"games\":3,\"factor\":1.2500}"));
  // Speed -1 starts once the median of the last 24 beats is a slow one: 12 or 13 beats into minute 5.
  EXPECT_TRUE(Has(json, "\"outcome\":{\"beats\":6000,\"seconds\":599.9,"));
  EXPECT_TRUE(Has(json, "\"lowest\":-1,"));
  EXPECT_TRUE(Has(json, "\"slow_minute\":5.0,\"p99_ms\":120.000}"));
  // 42 of the first half's beats collected (every 70th), 43 of the second's.
  EXPECT_TRUE(Has(
    json,
    "\"by_units\":[{\"from\":250,\"beats\":2958,\"p50_ms\":20.000,\"p99_ms\":20.000,\"collections\":42,"
    "\"collection_p50_ms\":20.000},{\"from\":1000,\"beats\":2957,\"p50_ms\":120.000,\"p99_ms\":120.000,"
    "\"collections\":43,\"collection_p50_ms\":120.000}]"
  ));
  EXPECT_TRUE(Has(json, "\"minutes\":[[0,600,59.9,300,50000,20.00,20.00],[1,600,60.0,300,50000,20.00,20.00],"));
  EXPECT_TRUE(json.ends_with("[9,600,60.0,1200,50000,120.00,120.00]]}"));
}

TEST(
  SimSpeedReport,
  AShortGameAndAGameWithoutASimGiveNone
)
{
  const auto ms = [](std::uint32_t) {
    return 5.0;
  };
  const auto units = [](std::uint32_t) {
    return 100u;
  };
  const scfa::headless::SSimSpeedCorrection none;
  EXPECT_EQ(SIMSPEED_ReportJson(PlayedGame(), "", none, Game(2999, ms, units)), "");
  EXPECT_NE(SIMSPEED_ReportJson(PlayedGame(), "", none, Game(3000, ms, units)), "");
  EXPECT_EQ(SIMSPEED_ReportJson(PlayedGame(), "", none, {}), ""); // a client of a game server runs no sim
}

TEST(
  SimSpeedReport,
  AVeryLongGameAndAnyUnitCountFit
)
{
  const auto json = SIMSPEED_ReportJson(PlayedGame(), "", {}, Game(601 * 600, [](std::uint32_t) {
    return 5.0;
  }, [](const std::uint32_t i) {
    return i < 100 ? 0u : 1'000'000u;
  }));
  EXPECT_TRUE(Has(json, "[599,600,"));
  EXPECT_FALSE(Has(json, "[600,600,"));
  EXPECT_TRUE(Has(json, "{\"from\":10000,"));
  EXPECT_LT(json.size(), 64u * 1024u); // FAF's API takes a report of at most this
}

TEST(
  SimSpeedReport,
  AGameJoinedLateKeepsItsOwnMinutes
)
{
  const auto json = SIMSPEED_ReportJson(PlayedGame(), "", {}, Game(3600, [](std::uint32_t) {
    return 5.0;
  }, [](std::uint32_t) {
    return 100u;
  }, 12300));
  EXPECT_TRUE(Has(json, "\"minutes\":[[20,300,29.9,")); // it began half way through minute 20
}

TEST(
  SimSpeedReport,
  TheMapIsItsFoldersName
)
{
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder("/maps/SCMP_009/SCMP_009.scmap"), "SCMP_009");
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder("C:\\Users\\Alice\\maps\\my map.v0001\\x.scmap"), "my map.v0001");
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder("folder/x.scmap"), "folder");
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder("x.scmap"), "");
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder("/x.scmap"), "");
  EXPECT_EQ(scfa::headless::SIMSPEED_MapFolder(""), "");
}

/**
 * The player's consent for these reports is its own: desync telemetry doesn't include it, and off is the default.
 */
TEST(
  SimSpeedReport,
  SentOnlyWithItsOwnSwitch
)
{
  const bool enabled = moho::telemetry_Enabled;
  const bool simSpeed = moho::telemetry_SimSpeed;
  const std::string endpoint = moho::telemetry_Endpoint.c_str();
  EXPECT_FALSE(simSpeed);

  moho::telemetry_Endpoint = fa::string("http://127.0.0.1:9");
  moho::telemetry_Enabled = true;
  EXPECT_FALSE(moho::TELEMETRY_SimSpeedOn());
  moho::telemetry_Enabled = false;
  moho::telemetry_SimSpeed = true;
  EXPECT_TRUE(moho::TELEMETRY_SimSpeedOn());
  EXPECT_FALSE(moho::TELEMETRY_IsOn());
  moho::telemetry_Endpoint = fa::string("");
  EXPECT_FALSE(moho::TELEMETRY_SimSpeedOn());

  moho::telemetry_Enabled = enabled;
  moho::telemetry_SimSpeed = simSpeed;
  moho::telemetry_Endpoint = fa::string(endpoint.c_str());
}

/**
 * A run with /nobugreport and without /telemetry sends no desync or crash record, not even one an earlier run queued.
 */
TEST(
  SimSpeedReport,
  ARunThatSendsOnlySimSpeedKeepsTheOtherRecords
)
{
  using moho::TELEMETRY_MayPost;
  const std::string report = R"({"logRecords":[{"eventName":"faf.simspeed","body":{}}]})";
  const std::string desync = R"({"logRecords":[{"eventName":"faf.desync","body":{"note":"faf.simspeed"}}]})";
  EXPECT_TRUE(TELEMETRY_MayPost(report, true));
  EXPECT_FALSE(TELEMETRY_MayPost(desync, true));
  EXPECT_FALSE(TELEMETRY_MayPost("file:desync_424242_beat300_army0.tar.gz", true));
  EXPECT_TRUE(TELEMETRY_MayPost(desync, false));
}

TEST(
  SimSpeedReport,
  AMapNameThatIsNoUtf8KeepsTheJsonValid
)
{
  EXPECT_EQ(moho::TELEMETRY_JsonString("caf\xE9 1"), "\"caf\xEF\xBF\xBD 1\"");
  EXPECT_EQ(
    moho::TELEMETRY_JsonString("\xD0\x9E\xE7\x94\xB2\xF0\x9F\x98\x80"), "\"\xD0\x9E\xE7\x94\xB2\xF0\x9F\x98\x80\""
  );
  // Cut short at the end, overlong, a surrogate, above the last code point.
  EXPECT_EQ(moho::TELEMETRY_JsonString("\xE7\x94"), "\"\xEF\xBF\xBD\xEF\xBF\xBD\"");
  EXPECT_EQ(moho::TELEMETRY_JsonString("\xC0\x80"), "\"\xEF\xBF\xBD\xEF\xBF\xBD\"");
  EXPECT_EQ(moho::TELEMETRY_JsonString("\xED\xA0\x80"), "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
  EXPECT_EQ(moho::TELEMETRY_JsonString("\xF4\x90\x80\x80").size(), 14u);
}
