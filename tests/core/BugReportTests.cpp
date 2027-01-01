// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's bug report (src/moho/app/BugReport.cpp): which files it attaches, which crash it offers, what the zip
// holds with names and the token masked, and the marks that keep a sent crash from going twice.
// BugReport.DISABLED_GoesToAReceiver packs one to SCFA_BUG_E2E_FILE for a real receiver (desync-diff serve).

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "moho/app/BugReport.h"
#include "moho/sim/DesyncTelemetry.h"
#include "online/Zip.h"
#include "scfa/core/utils/Logging.h"

namespace
{
  namespace fs = std::filesystem;
  using std::chrono::hours;

  class BugReport : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mFolder = fs::temp_directory_path() / ("scfa_bug_report_" + std::to_string(std::random_device{}()));
      fs::create_directories(mFolder / "logs");
    }

    void TearDown() override
    {
      std::error_code error;
      fs::remove_all(mFolder, error);
    }

    fs::path Write(
      const std::string& name,
      const std::string& text,
      const hours age = hours(0)
    )
    {
      const fs::path path = mFolder / name;
      std::ofstream(path, std::ios::binary) << text;
      fs::last_write_time(path, fs::file_time_type::clock::now() - age);
      return path;
    }

    static std::vector<std::string> Names(
      const std::vector<moho::SBugReportFile>& files
    )
    {
      std::vector<std::string> names;
      for (const auto& file : files) {
        names.push_back(file.name);
      }
      return names;
    }

    static std::string Entry(
      const std::string& zip,
      const std::string& name
    )
    {
      const auto entries = scfa::online::ReadZip(zip);
      EXPECT_TRUE(entries.has_value());
      if (entries) {
        for (const auto& entry : *entries) {
          if (entry.name == name) {
            return entry.data;
          }
        }
      }
      return "<none>";
    }

    fs::path mFolder;
  };

  TEST_F(
    BugReport,
    AttachesTheNewestCrashesWithTheirDumpsAndTheLogsOfThisGame
  )
  {
    Write("scfa_crash_20261220_100000.txt", "one", hours(4));
    Write("scfa_crash_20261220_100000.dmp", "dump one", hours(4));
    Write("scfa_crash_20261221_100000_assert.txt", "two", hours(3));
    Write("scfa_crash_20261222_100000.txt", "three", hours(2));
    Write("scfa_crash_20261219_100000.txt", "a fourth", hours(5));
    Write("scfa_crash_20261101_100000.txt", "too old", hours(24 * 20));
    Write("scfa_crash_latest.txt", "a copy");
    Write("scfa_freeze_20261222_110000.txt", "froze", hours(1));
    Write("scfa_freeze_20261221_110000.txt", "froze before", hours(2));
    Write("scfa_freeze_20261220_110000.txt", "a third", hours(3));
    Write("scfa_diag.log", "diag");
    const fs::path log = Write("logs/game.log", "now");
    Write("logs/game.previous.log", "before", hours(1));
    Write("logs/game.faf-3835.sclog", "a replay's", hours(2));
    Write("logs/game.old.log", "third other", hours(3));
    Write("logs/irc.log", "another program's");
    Write("logs/game.png", "no log");

    const std::vector<std::string> expected{
      "crash/scfa_crash_20261222_100000.txt",
      "crash/scfa_crash_20261221_100000_assert.txt",
      "crash/scfa_crash_20261220_100000.txt",
      "crash/scfa_crash_20261220_100000.dmp",
      "freeze/scfa_freeze_20261222_110000.txt",
      "freeze/scfa_freeze_20261221_110000.txt",
      "logs/game.log",
      "logs/game.previous.log",
      "logs/game.faf-3835.sclog",
      "logs/scfa_diag.log",
    };
    EXPECT_EQ(Names(moho::BUGREPORT_Find(mFolder, log)), expected);
    EXPECT_EQ(Names(moho::BUGREPORT_Find(mFolder / "nowhere", {})), std::vector<std::string>{});
  }

  TEST_F(
    BugReport,
    OffersTheNewestCrashOnceAndNoAssertion
  )
  {
    EXPECT_EQ(moho::BUGREPORT_UnsentCrash(mFolder).stamp, "");
    Write("scfa_crash_20261201_100000.txt", "old", hours(24 * 8));
    EXPECT_EQ(moho::BUGREPORT_UnsentCrash(mFolder).stamp, "");
    Write("scfa_crash_20261221_101908.txt", "crash", hours(2));
    Write("scfa_crash_20261221_111908_assert.txt", "the game went on", hours(1));
    EXPECT_EQ(moho::BUGREPORT_UnsentCrash(mFolder).stamp, "20261221_101908");

    const fs::path asked = Write("scfa_crash_20261221_101908.txt.send", "");
    EXPECT_EQ(moho::BUGREPORT_UnsentCrash(mFolder).stamp, "") << "the crash window's Send report already sends it";
    moho::BUGREPORT_MarkSent(moho::BUGREPORT_Find(mFolder, {}), "bug_x.zip");
    EXPECT_FALSE(fs::exists(asked));
    EXPECT_TRUE(fs::exists(mFolder / "scfa_crash_20261221_101908.txt.sent"));
    EXPECT_EQ(moho::BUGREPORT_UnsentCrash(mFolder).stamp, "");
  }

  TEST_F(
    BugReport,
    TheZipHoldsTheWordsAndMasksNamesAndTheToken
  )
  {
    const std::string token = moho::telemetry_Token.c_str();
    ASSERT_FALSE(token.empty());
    Write("scfa_crash_20261221_101908.txt", "exe C:\\Users\\Jane\\faf\\main.exe token " + token);
    Write(
      "logs/game.log",
      "init C:\\Users\\John Smith\\faf\\init.lua\n{\"at\": \"C:\\\\Users\\\\Ann O'Neil\\\\x\"}\nnext line"
    );
    std::string dump = "MDMP";
    for (const char c : std::string("C:\\Users\\Jane\\x.dll")) {
      dump += c;
      dump += '\0';
    }
    dump += std::string("\0\0", 2) + "c:\\users\\Jane\\y" + token;
    Write("scfa_crash_20261221_101908.dmp", dump);
    auto files = moho::BUGREPORT_Find(mFolder, mFolder / "logs/game.log");
    ASSERT_EQ(files.size(), 3u);
    files.push_back({"logs/gone.log", mFolder / "gone.log", 10, true});

    moho::SBugReportWords words;
    words.what = "Игра зависла";
    words.contact = "me@example.org";
    words.player = "Jane";
    words.renderer = "D3D12 on Card";
    const auto zip = moho::BUGREPORT_Pack(words, "cwd /home/jane/faf", "INFO: line", files);
    ASSERT_TRUE(zip.has_value()) << zip.error();

    const std::string report = Entry(*zip, "report.txt");
    EXPECT_TRUE(report.starts_with("=== scfa-re bug report ===\n")) << report; // the receiver checks it
    for (const char* part :
         {"Игра зависла", "me@example.org", "Player    : Jane", "D3D12 on Card", "logs/gone.log: can't be read"}) {
      EXPECT_NE(report.find(part), std::string::npos) << part << " in " << report;
    }
    EXPECT_EQ(Entry(*zip, "log.txt"), "INFO: line");
    EXPECT_EQ(Entry(*zip, "environment.txt"), "cwd /home/<user>/faf");
    const std::string text = Entry(*zip, "crash/scfa_crash_20261221_101908.txt");
    EXPECT_EQ(text.find("Jane"), std::string::npos) << text;
    EXPECT_EQ(text.find(token), std::string::npos) << text;
    const std::string game = Entry(*zip, "logs/game.log");
    for (const char* part : {"John", "Smith", "Ann", "Neil"}) {
      EXPECT_EQ(game.find(part), std::string::npos) << game;
    }
    EXPECT_NE(game.find("\\faf\\init.lua\n"), std::string::npos) << game;
    EXPECT_TRUE(game.ends_with("\nnext line")) << game;
    const std::string masked = Entry(*zip, "crash/scfa_crash_20261221_101908.dmp");
    ASSERT_EQ(masked.size(), dump.size()); // a dump's offsets stay right
    EXPECT_EQ(masked.find("Jane"), std::string::npos);
    EXPECT_EQ(masked.find(std::string("J\0a\0n\0e", 7)), std::string::npos);
    EXPECT_EQ(masked.find(token), std::string::npos);
    EXPECT_NE(masked.find(std::string("x\0.\0d\0l\0l", 9)), std::string::npos) << "only the name goes";
  }

  TEST_F(
    BugReport,
    ALongLogGivesItsEnd
  )
  {
    std::string text;
    while (text.size() < (3u << 20)) {
      text += "line " + std::to_string(text.size()) + "\n";
    }
    const fs::path log = Write("logs/game.log", text + "the last line\n");
    const auto files = moho::BUGREPORT_Find(mFolder, log);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].bytes, 2u << 20);
    const auto zip = moho::BUGREPORT_Pack({}, "", "", files);
    ASSERT_TRUE(zip.has_value());
    const std::string kept = Entry(*zip, "logs/game.log");
    EXPECT_LE(kept.size(), (2u << 20) + 100u);
    EXPECT_TRUE(kept.starts_with("(the end of a log of ")) << kept.substr(0, 80);
    EXPECT_TRUE(kept.ends_with("the last line\n"));
    EXPECT_EQ(kept.compare(kept.find('\n') + 1, 5, "line "), 0) << "starts at a whole line";
  }

  TEST_F(
    BugReport,
    KeepsThisRunsLogWithoutALogFile
  )
  {
    moho::BUGREPORT_KeepLog();
    for (int i = 0; i < 300; ++i) { // more than the short history of a crash report
      scfa::Logf("bug report test line %d", i);
    }
    scfa::Warnf("bug report test warning");
    const std::string log = moho::BUGREPORT_KeptLog();
    EXPECT_NE(log.find("INFO: bug report test line 0\n"), std::string::npos);
    EXPECT_NE(log.find("INFO: bug report test line 299\nWARNING: bug report test warning\n"), std::string::npos);
    const std::string big(64 * 1024, 'x');
    for (int i = 0; i < 40; ++i) {
      scfa::Logf("%s", big.c_str());
    }
    EXPECT_LE(moho::BUGREPORT_KeptLog().size(), 1u << 20);
  }

  TEST_F(
    BugReport,
    TheRunThatCrashedKeepsItsLog
  )
  {
    const fs::path log = Write("logs/main_x64.log", "the run that crashed");
    moho::BUGREPORT_KeepPreviousLog(log);
    EXPECT_FALSE(fs::exists(log));
    Write("logs/main_x64.log", "this run");
    const std::vector<std::string> expected{"logs/main_x64.log", "logs/main_x64.previous.log"};
    const auto files = moho::BUGREPORT_Find(mFolder, log);
    EXPECT_EQ(Names(files), expected);
    const auto zip = moho::BUGREPORT_Pack({}, "", "", files);
    ASSERT_TRUE(zip.has_value());
    EXPECT_EQ(Entry(*zip, "logs/main_x64.previous.log"), "the run that crashed");

    moho::BUGREPORT_KeepPreviousLog(log); // the next start takes the older one's place
    EXPECT_EQ(Names(moho::BUGREPORT_Find(mFolder, log)), std::vector<std::string>{});
    EXPECT_EQ(fs::file_size(mFolder / "logs/main_x64.previous.log"), 8u);
    moho::BUGREPORT_KeepPreviousLog(log); // no log of the last run: the older one stays
    EXPECT_TRUE(fs::exists(mFolder / "logs/main_x64.previous.log"));
    moho::BUGREPORT_KeepPreviousLog({});
  }

  TEST_F(
    BugReport,
    OurServerGetsItOverHttps
  )
  {
    EXPECT_EQ(
      moho::BUGREPORT_Address("http://scfa-metrics.draiget.dev/dumps"), "https://scfa-metrics.draiget.dev/dumps"
    );
    EXPECT_EQ(
      moho::BUGREPORT_Address("https://scfa-metrics.draiget.dev/dumps"), "https://scfa-metrics.draiget.dev/dumps"
    );
    EXPECT_EQ(moho::BUGREPORT_Address("http://127.0.0.1:4319/dumps"), "http://127.0.0.1:4319/dumps");
  }

  TEST_F(
    BugReport,
    TheNameIsTheReceivers
  )
  {
    EXPECT_EQ(moho::BUGREPORT_FileName("20261225_190000", 0x0A1B2Cu), "bug_20261225_190000_000a1b2c.zip");
  }

  TEST_F(
    BugReport,
    DISABLED_GoesToAReceiver
  )
  {
    const char* const file = std::getenv("SCFA_BUG_E2E_FILE");
    ASSERT_NE(file, nullptr);
    Write("scfa_crash_20261221_101908.txt", "=== FAF crash report ===\n");
    const auto zip = moho::BUGREPORT_Pack({"a test", "", "", ""}, "env", "log", moho::BUGREPORT_Find(mFolder, {}));
    ASSERT_TRUE(zip.has_value());
    std::ofstream(file, std::ios::binary) << *zip;
  }
} // namespace
