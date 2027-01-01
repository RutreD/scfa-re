// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup and Forged Alliance from Steam (tools/setup/SteamFiles.cpp, issue #1355): when setup offers the
// download, and where the game goes. The download itself is a stand-in here; SteamPipeTests.cpp has the real one.

#include <algorithm>
#include <iostream>
#include <sstream>

#include "SetupTestSupport.h"

namespace scfa::setup::test
{
  namespace
  {
    using Folder = std::filesystem::path;
    using Done = std::expected<void, std::string>;

    Done BringGame(
      const Folder& into
    )
    {
      Write(into / "gamedata" / "units.scd", "units");
      return {};
    }

    const Check* Find(
      const std::vector<Check>& checks,
      const std::string& name
    )
    {
      const auto found = std::ranges::find(checks, name, &Check::name);
      return found != checks.end() ? &*found : nullptr;
    }

    class SetupSteamTest : public SetupTest
    {
    protected:
      void SetUp() override
      {
        SetupTest::SetUp();
        CurrentHooks().steamDownload = [this](const Folder& into, const std::string& language) {
          mInto.push_back(into);
          mLanguage = language;
          return BringGame(into);
        };
      }

      std::vector<Folder> mInto;
      std::string mLanguage;
    };
  } // namespace

  TEST_F(
    SetupSteamTest,
    ANewGameGoesToItsFolderOnlyOnceItIsWhole
  )
  {
    const Folder game = mData / "game";
    const auto broken = PlaceSteamGame(game, [](const Folder& into) -> Done {
      Write(into / "gamedata" / "units.scd", "half");
      return std::unexpected(std::string("the network went"));
    });
    ASSERT_FALSE(broken);
    EXPECT_FALSE(Exists(game));

    Folder part = game;
    part += ".part";
    const auto whole = PlaceSteamGame(game, [&part](const Folder& into) {
      EXPECT_EQ(into, part);
      EXPECT_EQ(Read(into / "gamedata" / "units.scd"), "half") << "what came before is there to go on from";
      return BringGame(into);
    });
    ASSERT_TRUE(whole) << whole.error();
    EXPECT_EQ(Read(game / "gamedata" / "units.scd"), "units");
    EXPECT_FALSE(Exists(part));
  }

  TEST_F(
    SetupSteamTest,
    AFolderWithOtherFilesIsLeftAlone
  )
  {
    const Folder game = mData / "photos";
    Write(game / "cat.jpg", "cat");
    const auto placed = PlaceSteamGame(game, [](const Folder& into) {
      ADD_FAILURE() << "downloaded into " << moho::PathToUtf8(into);
      return BringGame(into);
    });
    EXPECT_FALSE(placed);
    EXPECT_EQ(ReadAll(game), (std::map<std::string, std::string>{{"cat.jpg", "cat"}}));
  }

  TEST_F(
    SetupSteamTest,
    AGameThatIsThereIsRepairedInPlace
  )
  {
    const Folder game = mData / "game";
    Write(game / "gamedata" / "units.scd", "damaged");
    Write(game / "mine.txt", "mine");
    ASSERT_TRUE(PlaceSteamGame(game, [&game](const Folder& into) {
      EXPECT_EQ(into, game);
      return BringGame(into);
    }));
    EXPECT_EQ(Read(game / "gamedata" / "units.scd"), "units");
    EXPECT_EQ(Read(game / "mine.txt"), "mine");
  }

  TEST_F(
    SetupSteamTest,
    AnEmptyFolderTakesTheGame
  )
  {
    const Folder game = mData / "empty";
    std::filesystem::create_directories(game);
    ASSERT_TRUE(PlaceSteamGame(game, BringGame));
    EXPECT_TRUE(IsFaInstall(game));
  }

  TEST_F(
    SetupSteamTest,
    FilesWithoutGameDataAreNoGame
  )
  {
    const Folder game = mData / "game";
    const auto placed = PlaceSteamGame(game, [](const Folder& into) -> Done {
      Write(into / "readme.txt", "no game");
      return {};
    });
    EXPECT_FALSE(placed);
    EXPECT_FALSE(Exists(game));
  }

  TEST_F(
    SetupSteamTest,
    AMissingGameFailsTheChecksUnlessSetupMayDownloadIt
  )
  {
    System s = FakeSystem("-x64.zip", "main_x64.exe");
    s.faDir = mData / "nothing";
    auto checks = RunChecks(s);
    const Check* check = Find(checks, "Forged Alliance");
    ASSERT_NE(check, nullptr);
    EXPECT_FALSE(check->ok);
    EXPECT_FALSE(check->warn);
    EXPECT_FALSE(s.needGame);

    s.offerSteam = true;
    checks = RunChecks(s);
    check = Find(checks, "Forged Alliance");
    ASSERT_NE(check, nullptr);
    EXPECT_FALSE(check->ok);
    EXPECT_TRUE(check->warn) << "the install goes on, and brings the game";
    EXPECT_TRUE(s.needGame);
    EXPECT_TRUE(s.faInstall.empty());
  }

  TEST_F(
    SetupSteamTest,
    TheStepDownloadsIntoTheFolderGivenAndNamesItForFaPath
  )
  {
    System s = FakeSystem("-x64.zip", "main_x64.exe");
    s.faDir = mData / "game";
    s.needGame = true;
    Options o;
    o.steam = true;
    o.steamLanguage = "German";
    const auto done = SteamStep(s, o);
    ASSERT_TRUE(done) << done.error();
    ASSERT_EQ(mInto.size(), 1U);
    EXPECT_EQ(mLanguage, "German");
    EXPECT_TRUE(IsFaInstall(mData / "game"));
    EXPECT_EQ(s.faInstall, (mData / "game").lexically_normal());
    EXPECT_TRUE(s.needFaPath);
  }

  TEST_F(
    SetupSteamTest,
    WithoutAskingNothingIsDownloaded
  )
  {
    System s = FakeSystem("-x64.zip", "main_x64.exe");
    ASSERT_TRUE(SteamStep(s, {}));
    EXPECT_TRUE(mInto.empty());

    // The game is on the computer already: --steam brings no second copy of it.
    Write(mData / "installed" / "gamedata" / "units.scd", "units");
    s.faInstall = mData / "installed";
    Options o;
    o.steam = true;
    ASSERT_TRUE(SteamStep(s, o));
    EXPECT_TRUE(mInto.empty());
  }

  TEST_F(
    SetupSteamTest,
    AFailedDownloadSaysHowToGoOn
  )
  {
    CurrentHooks().steamDownload = [](const Folder&, const std::string&) -> Done {
      return std::unexpected(std::string("the network went"));
    };
    System s = FakeSystem("-x64.zip", "main_x64.exe");
    s.faDir = mData / "game";
    Options o;
    o.steam = true;
    const auto done = SteamStep(s, o);
    ASSERT_FALSE(done);
    EXPECT_NE(done.error().find("the network went"), std::string::npos);
    EXPECT_NE(done.error().find("--steam --fa-dir"), std::string::npos);
    EXPECT_TRUE(s.faInstall.empty());
  }

  TEST_F(
    SetupSteamTest,
    TheCommandLineTakesTheSteamOptions
  )
  {
    const auto o = ParseArgs({"--steam", "--steam-language", "russian"});
    ASSERT_TRUE(o) << o.error();
    EXPECT_TRUE(o->steam);
    EXPECT_EQ(o->steamLanguage, "russian");
    EXPECT_FALSE(ParseArgs({"--steam-language"}));
    EXPECT_EQ(ParseArgs({"--steam-language", "TChinese"})->steamLanguage, "tchinese");
    const auto unknown = ParseArgs({"--steam-language", "de"});
    ASSERT_FALSE(unknown);
    EXPECT_NE(unknown.error().find("german"), std::string::npos) << "names those there are: " << unknown.error();
  }

  TEST_F(
    SetupSteamTest,
    ACopySetupDidntMakeIsChangedOnlyAfterAYes
  )
  {
    System s = FakeSystem("-x64.zip", "main_x64.exe");
    s.faDir = mData / "gog";
    s.faInstall = s.faDir;
    Write(s.faDir / "gamedata" / "units.scd", "the player's");
    Options o;
    o.steam = true;
    const auto answer = [&s, &o](const char* const text) {
      std::istringstream typed(text);
      std::streambuf* const console = std::cin.rdbuf(typed.rdbuf());
      const auto done = SteamStep(s, o);
      std::cin.rdbuf(console);
      std::cin.clear();
      return done.has_value();
    };
    EXPECT_TRUE(answer("n\n"));
    EXPECT_TRUE(answer("")) << "nobody there to answer";
    EXPECT_TRUE(mInto.empty());
    EXPECT_EQ(Read(s.faDir / "gamedata" / "units.scd"), "the player's");
    EXPECT_TRUE(answer("y\n"));
    EXPECT_EQ(mInto.size(), 1U);
    o.yes = true;
    EXPECT_TRUE(answer(""));
    EXPECT_EQ(mInto.size(), 2U) << "-y answers yes";
  }

  TEST_F(
    SetupSteamTest,
    TheConsolesCodeHasEachRowInItsOwnColours
  )
  {
    const std::string text = QrText("https://s.team/q/1/1234567890123456789");
    // Version 3 has 29 modules on a side, and two more all round: 33 rows in 17 lines.
    EXPECT_EQ(std::ranges::count(text, '\n'), 17);
    EXPECT_TRUE(text.starts_with("\x1b[30;107m"));
    EXPECT_TRUE(text.ends_with("\x1b[0m\n"));
    EXPECT_TRUE(QrText(std::string(500, 'x')).empty());
  }
} // namespace scfa::setup::test
