// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-faf-wrap (tools/setup/FafWrap.h): which games and replays of FAF's client go to the engine and which to FAF's
// exe, and on Windows the program itself.

#include <gtest/gtest.h>

#include "FafWrap.h"
#include "SetupTestSupport.h"
#include "platform/Process.h"

namespace
{
  using namespace scfa::fafwrap;
  using namespace scfa::setup::test;

  constexpr char kMods[] = "faf,fafbeta,fafdevelop";

  /**
   * FAF's data folder as the client leaves it before a start, and an engine folder.
   */
  class FafWrapTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      for (const std::string mod : {"faf", "fafbeta", "fafdevelop", "coop"}) {
        Write(bin / ("init_" + mod + ".lua"), "-- " + mod);
      }
      Write(engine, "engine");
      Ready("faf", "3841");
    }

    /**
     * The client got `mod` ready on this game version.
     */
    void Ready(
      const std::string& mod,
      const std::string& version
    ) const
    {
      Write(bin / "init.lua", "-- " + mod);
      Write(root / "fa_path.lua", "GameType = \"" + mod + "\"\nGameVersion = \"" + version + "\"\n");
    }

    [[nodiscard]] Plan Start(
      const std::vector<std::string>& game
    ) const
    {
      std::vector<std::string> args{moho::PathToUtf8(faf)};
      args.insert(args.end(), game.begin(), game.end());
      return Decide(args, engine, [this](const std::filesystem::path&) {
        return facts;
      }).value();
    }

    TempDir root;
    std::filesystem::path bin = root / "bin";
    std::filesystem::path faf = bin / "ForgedAlliance.exe";
    std::filesystem::path engine = root / "engine folder" / "main_x64.exe";
    std::optional<EngineFacts> facts = EngineFacts{kMods, 3835, 3841};
  };
} // namespace

TEST_F(
  FafWrapTest,
  FafsGamesAndReplaysGoToTheEngine
)
{
  const std::string init = moho::PathToUtf8(bin / "init.lua");
  for (const std::string mod : {"faf", "fafbeta", "fafdevelop"}) {
    Ready(mod, "3841");
    const Plan game = Start({"/init", "init.lua", "/gpgnet", "127.0.0.1:7237", "/nobugreport"});
    EXPECT_TRUE(game.engine) << mod << ": " << game.reason;
    EXPECT_EQ(game.exe, engine);
    EXPECT_EQ(game.args, (std::vector<std::string>{"/init", init, "/gpgnet", "127.0.0.1:7237", "/nobugreport"}));
  }
  Ready("faf", "3835");
  const Plan replay = Start({"/INIT", "init.lua", "/replay", "C:\\a b\\1.fafreplay", "/replayid", "1"});
  EXPECT_TRUE(replay.engine) << replay.reason;
  EXPECT_EQ(
    replay.args, (std::vector<std::string>{"/INIT", init, "/replay", "C:\\a b\\1.fafreplay", "/replayid", "1"})
  );
}

TEST_F(
  FafWrapTest,
  EverythingElseGoesToFafsExeUnchanged
)
{
  const std::vector<std::string> args{"/init", "init.lua", "/gpgnet", "127.0.0.1:7237"};
  const auto keeps = [&](const std::string& what) {
    const Plan plan = Start(args);
    EXPECT_FALSE(plan.engine) << what;
    EXPECT_EQ(plan.exe, faf) << what;
    EXPECT_EQ(plan.args, args) << what;
  };
  Ready("coop", "3841");
  keeps("another featured mod");
  Ready("faf", "3842");
  keeps("exe patches this engine doesn't have");
  Ready("faf", "3834");
  keeps("a replay from before its oldest version");
  Ready("faf", "");
  keeps("no version");
  std::filesystem::remove(root / "fa_path.lua");
  keeps("no fa_path.lua");
  Ready("faf", "3841");
  facts = EngineFacts{"fafdevelop", 0, 3841};
  keeps("an older engine that takes FAF Develop only");
  facts.reset();
  keeps("an exe that says nothing");
  facts = EngineFacts{kMods, 3835, 3841};
  EXPECT_TRUE(Start(args).engine);
  std::filesystem::remove(engine);
  keeps("no engine");
}

TEST_F(
  FafWrapTest,
  OddCommandLines
)
{
  EXPECT_FALSE(Decide({}, engine, {}).has_value());
  EXPECT_FALSE(Start({}).engine);
  EXPECT_FALSE(Start({"/replay", "x"}).engine);
  EXPECT_FALSE(Start({"/init"}).engine);
}

TEST_F(
  FafWrapTest,
  InitFilesByNameOrBytes
)
{
  EXPECT_EQ(ModOfInit(bin / "init.lua", kMods), "faf");
  EXPECT_EQ(ModOfInit(bin / "INIT_FAFDEVELOP.LUA", kMods), "fafdevelop");
  EXPECT_EQ(ModOfInit(bin / "init_coop.lua", kMods), "");
  EXPECT_EQ(ModOfInit(bin / "missing.lua", kMods), "");
  Write(bin / "init.lua", "");
  Write(bin / "init_faf.lua", "");
  EXPECT_EQ(ModOfInit(bin / "init.lua", kMods), ""); // empty files say nothing
  EXPECT_EQ(ModOfInit(bin / "init.lua", ""), "");
}

TEST(
  FafWrap,
  TheLogLeavesThePlayerOut
)
{
  EXPECT_EQ(
    LogArgs({"/country", "DE", "/CLAN", "ABC", "/savereplay", "gpgnet://127.0.0.1:1/2/Name.SCFAreplay", "/team", "2"}),
    "/country <...> /CLAN <...> /savereplay <...> /team 2"
  );
  EXPECT_EQ(LogArgs({"/replay", "C:\\replays\\7-Name.fafreplay", "/replayid", "7"}), "/replay <...> /replayid 7");
}

#if SCFA_PLATFORM_WINDOWS
/**
 * The program itself: it starts the game with the arguments as they are and ends with the game's exit code.
 */
TEST(
  FafWrap,
  TheProgramEndsWithTheGamesExitCode
)
{
  TempDir dir;
  const std::filesystem::path folder = dir / "a folder";
  std::filesystem::create_directories(folder);
  std::filesystem::copy_file(SCFA_FAF_WRAP, folder / "scfa-faf-wrap.exe");
  const std::string wrap = moho::PathToUtf8(folder / "scfa-faf-wrap.exe");
  const std::string shell = moho::PathToUtf8(moho::PathFromEnv("ComSpec"));
  const auto ran = platform::process::Run(wrap, {shell, "/c", "echo", "one&exit", "7"}, std::chrono::seconds(30));
  ASSERT_TRUE(ran.has_value()) << ran.error();
  EXPECT_EQ(ran->exitCode, 7);
  EXPECT_NE(ran->out.find("one"), std::string::npos) << ran->out;
  const auto none = platform::process::Run(wrap, {moho::PathToUtf8(dir / "gone.exe")}, std::chrono::seconds(30));
  ASSERT_TRUE(none.has_value()) << none.error();
  EXPECT_EQ(none->exitCode, 2);
  const std::string log = Read(folder / "scfa-faf-wrap.log");
  EXPECT_NE(log.find("couldn't start"), std::string::npos) << log;
}
#endif
