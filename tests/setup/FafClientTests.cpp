// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup lets FAF's Java client start the engine (tools/setup/FafClient.cpp): its client.prefs changed and put
// back, a command of the player's own left alone, the client that is running, updates and uninstalling.

#include <cstdio>
#include <iostream>
#include <sstream>

#include <gtest/gtest.h>

#include "SetupTestSupport.h"
#include "online/Json.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include <share.h>
#endif

namespace
{
  using namespace scfa::setup;
  using namespace scfa::setup::test;

  /**
   * The parts of a client.prefs that matter here, as the client writes them, with `game` among the game's settings.
   */
  std::string Prefs(
    const std::string& game
  )
  {
    return "{\r\n  \"login\" : { \"refreshToken\" : \"a\\\"b\\u00e9\", \"rememberMe\" : true },\r\n"
           "  \"forgedAlliance\" : { \"installationPath\" : \"C:\\\\Games\\\\FA\"" +
      game + " },\r\n  \"chat\" : { \"zoom\" : 1.25, \"id\" : 9007199254740993, \"none\" : null, \"list\" : [ ] }\r\n}";
  }

  std::string Setting(
    const std::string& command
  )
  {
    return ", \"executableDecorator\" : " + scfa::online::ToJson(scfa::online::JsonString(command));
  }

  std::string Compact(
    const std::string& json
  )
  {
    return scfa::online::ToJson(scfa::online::ParseJson(json).value()) + "\n";
  }

  Options Quiet()
  {
    Options o;
    o.noShortcut = true;
    o.yes = true;
    return o;
  }

  Options Link()
  {
    Options o = Quiet();
    o.fafClient = true;
    return o;
  }

  class FafClientTest : public SetupTest
  {
  protected:
    void SetUp() override
    {
      SetupTest::SetUp();
      s = FakeSystem("-x64.zip", "main_x64.exe");
      Write(s.installDir / kWrapName, "wrap");
    }

    /**
     * Installs a package with these files.
     */
    void InstallFiles(
      const std::string& tag,
      const std::vector<Entry>& entries
    )
    {
      const std::string name = "scfa-engine-" + tag + "-x64.zip";
      MakeZip(mSource / name, entries);
      const auto package = LocalPackage(s, mSource / name);
      ASSERT_TRUE(package.has_value()) << package.error();
      const auto installed = Install(s, Quiet(), *package);
      ASSERT_TRUE(installed.has_value()) << installed.error();
    }

    [[nodiscard]] std::string Command() const
    {
      return ClientCommand(Read(prefs)).value_or("unreadable");
    }

    System s;
    TempDir mSource;
    std::filesystem::path prefs = mData / "client.prefs";
  };
} // namespace

TEST_F(
  FafClientTest,
  SetsAndClearsTheCommandAndNothingElse
)
{
  Write(prefs, Prefs(""));
  ASSERT_TRUE(FafClientStep(s, Link()).has_value());
  EXPECT_EQ(Command(), "\"" + moho::PathToUtf8(s.installDir / kWrapName) + "\" %s");
  EXPECT_EQ(Read(prefs), Compact(Prefs(Setting(WrapCommand(s)))));
  EXPECT_NE(Read(prefs).find("9007199254740993"), std::string::npos);
  EXPECT_TRUE(ClientStartsEngine(s));

  Options off = Quiet();
  off.noFafClient = true;
  ASSERT_TRUE(FafClientStep(s, off).has_value());
  EXPECT_EQ(Read(prefs), Compact(Prefs("")));
  EXPECT_FALSE(ClientStartsEngine(s));
  EXPECT_FALSE(Exists(mData / "client.prefs.scfa-new"));
}

/**
 * -y alone, as the game's updater runs setup, changes nothing in another program's settings.
 */
TEST_F(
  FafClientTest,
  AsksFirst
)
{
  Write(prefs, Prefs(""));
  ASSERT_TRUE(FafClientStep(s, Quiet()).has_value());
  EXPECT_EQ(Read(prefs), Prefs(""));
}

/**
 * The question: Enter and yes set it, no and an input that ended leave it.
 */
TEST_F(
  FafClientTest,
  TakesTheAnswer
)
{
  Options ask;
  std::streambuf* const console = std::cin.rdbuf();
  for (const auto& [answer, set] :
       {std::pair<const char*, bool>{"\n", true}, {"y\n", true}, {"yes", true}, {"n\n", false}, {"", false}}) {
    Write(prefs, Prefs(""));
    std::istringstream typed(answer);
    std::cin.clear();
    std::cin.rdbuf(typed.rdbuf());
    const auto done = FafClientStep(s, ask);
    std::cin.rdbuf(console);
    std::cin.clear();
    ASSERT_TRUE(done.has_value()) << answer;
    EXPECT_EQ(ClientStartsEngine(s), set) << "\"" << answer << "\"";
  }
}

TEST_F(
  FafClientTest,
  ReplacesADefaultAndAnotherInstallsWrapperOnly
)
{
  for (const std::string before : {"\"%s\"", "%s", "\"D:/old/SCFA-FAF-WRAP.exe\" %s"}) {
    Write(prefs, Prefs(Setting(before)));
    ASSERT_TRUE(FafClientStep(s, Link()).has_value()) << before;
    EXPECT_EQ(Command(), WrapCommand(s)) << before;
  }
  const std::string own = Prefs(Setting("\"C:/tools/affinity.exe\" /high %s"));
  Write(prefs, own);
  const auto refused = FafClientStep(s, Link());
  ASSERT_FALSE(refused.has_value());
  EXPECT_NE(refused.error().find("affinity.exe"), std::string::npos) << refused.error();
  EXPECT_EQ(Read(prefs), own);

  Options off = Quiet();
  off.noFafClient = true;
  ASSERT_TRUE(FafClientStep(s, off).has_value());
  EXPECT_EQ(Read(prefs), own);
}

/**
 * The client writes its settings as it closes, over whatever was changed meanwhile.
 */
TEST_F(
  FafClientTest,
  ChangesNothingWhileTheClientRuns
)
{
  Write(prefs, Prefs(""));
  CurrentHooks().fafClientRunning = [] {
    return true;
  };
  EXPECT_FALSE(FafClientStep(s, Link()).has_value());
  EXPECT_EQ(Read(prefs), Prefs(""));
}

TEST_F(
  FafClientTest,
  SaysWhatIsMissing
)
{
  EXPECT_FALSE(FafClientStep(s, Link()).has_value()); // the client never ran: a file of ours alone would break it
  EXPECT_FALSE(Exists(prefs));
  for (const std::string broken : {"", "{", "[]", "{\"login\": {}}"}) {
    Write(prefs, broken);
    EXPECT_FALSE(FafClientStep(s, Link()).has_value()) << broken;
    EXPECT_EQ(Read(prefs), broken);
  }
  Write(prefs, Prefs(""));
  std::filesystem::remove(s.installDir / kWrapName);
  EXPECT_FALSE(FafClientStep(s, Link()).has_value());
  EXPECT_EQ(Read(prefs), Prefs(""));
}

TEST_F(
  FafClientTest,
  UninstallGivesTheClientItsGameBack
)
{
  std::filesystem::remove(s.installDir / kWrapName);
  Write(prefs, Prefs(""));
  InstallFiles("1.0", {{"main_x64.exe", "v1"}, {kWrapName, "w1"}});
  ASSERT_TRUE(FafClientStep(s, Link()).has_value());

  bool running = true;
  CurrentHooks().fafClientRunning = [&running] {
    return running;
  };
  EXPECT_FALSE(Uninstall(s, Quiet()).has_value());
  EXPECT_TRUE(Exists(s.installDir / kWrapName)); // the client still needs it
  EXPECT_TRUE(Exists(s.installDir / "main_x64.exe"));

  running = false;
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_EQ(Command(), "");
  EXPECT_FALSE(Exists(s.installDir / "main_x64.exe"));
}

#if SCFA_PLATFORM_WINDOWS
/**
 * While FAF's own exe plays, only the wrapper is in use: Windows would remove the rest and stop at it.
 */
TEST_F(
  FafClientTest,
  WaitsForAGameOfTheWrapper
)
{
  std::filesystem::remove(s.installDir / kWrapName);
  InstallFiles("1.0", {{"main_x64.exe", "v1"}, {kWrapName, "w1"}});
  EXPECT_FALSE(InstallRunning(s).value());
  {
    // As Windows holds a running program: open for reading, closed to writers.
    std::FILE* const held = ::_wfsopen((s.installDir / kWrapName).c_str(), L"rb", _SH_DENYWR);
    ASSERT_NE(held, nullptr);
    EXPECT_TRUE(InstallRunning(s).value());
    EXPECT_FALSE(Uninstall(s, Quiet()).has_value());
    std::fclose(held);
  }
  EXPECT_TRUE(Exists(s.installDir / "main_x64.exe"));
  EXPECT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_FALSE(Exists(s.installDir / "main_x64.exe"));
}
#endif

/**
 * An update keeps the setting, and a release from before the wrapper keeps the program that the client starts.
 */
TEST_F(
  FafClientTest,
  UpdatesKeepTheClientsProgram
)
{
  std::filesystem::remove(s.installDir / kWrapName);
  Write(prefs, Prefs(""));
  InstallFiles("2.0", {{"main_x64.exe", "v2"}, {kWrapName, "w2"}});
  ASSERT_TRUE(FafClientStep(s, Link()).has_value());
  InstallFiles("3.0", {{"main_x64.exe", "v3"}, {kWrapName, "w3"}});
  EXPECT_EQ(Read(s.installDir / kWrapName), "w3");
  InstallFiles("1.0", {{"main_x64.exe", "v1"}});
  EXPECT_EQ(Read(s.installDir / kWrapName), "w3");
  EXPECT_EQ(Command(), WrapCommand(s));
  ASSERT_TRUE(Uninstall(s, Quiet()).has_value());
  EXPECT_FALSE(Exists(s.installDir / kWrapName));

  InstallFiles("2.0", {{"main_x64.exe", "v2"}, {kWrapName, "w2"}});
  InstallFiles("1.0", {{"main_x64.exe", "v1"}}); // the client doesn't start it: it goes
  EXPECT_FALSE(Exists(s.installDir / kWrapName));
}

/**
 * The client reads the setting with Java's String.format, where a percent sign is written twice.
 */
TEST_F(
  FafClientTest,
  AFolderWithAPercentSign
)
{
  s.installDir = mInstall / "100% FA %s";
  Write(s.installDir / kWrapName, "wrap");
  Write(prefs, Prefs(""));
  ASSERT_TRUE(FafClientStep(s, Link()).has_value());
  EXPECT_NE(Command().find("100%% FA %%s"), std::string::npos) << Command();
  EXPECT_TRUE(ClientStartsEngine(s));
}

TEST(
  FafClientArgs,
  OneOfTheTwo
)
{
  EXPECT_TRUE(ParseArgs({"--faf-client"})->fafClient);
  EXPECT_TRUE(ParseArgs({"--no-faf-client"})->noFafClient);
  EXPECT_FALSE(ParseArgs({"--faf-client", "--no-faf-client"}).has_value());
}
