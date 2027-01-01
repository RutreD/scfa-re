// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which maps and mods the launcher puts into the app's cache on Android
// (moho/app/FetchedFiles.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "moho/app/FetchedFiles.h"
#include "platform/NewFile.h"
#include "platform/PlatformDefines.h"
#include "update/Utf8Path.h"
#if SCFA_PLATFORM_POSIX
#include <sys/resource.h>

#include <csignal>
#endif

namespace
{
  class FetchedFiles : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mRoot = std::filesystem::path(::testing::TempDir()) / "scfa_fetched_files";
      std::filesystem::remove_all(mRoot);
      mFolders = {mRoot / "vault", mRoot / "cache"};
      std::filesystem::create_directories(mFolders.own);
      std::filesystem::create_directories(mFolders.cache);
    }

    void TearDown() override
    {
      std::error_code error;
      std::filesystem::remove_all(mRoot, error);
    }

    [[nodiscard]] std::filesystem::path Place(
      const std::vector<std::string>& files,
      const bool forGame = true
    ) const
    {
      return moho::fetched::Place(mFolders, files, forGame);
    }

    /**
     * A map's archive of one version, unpacked; its folder.
     */
    [[nodiscard]] std::filesystem::path Install(
      const std::string& terrain,
      const bool forGame
    ) const
    {
      const auto folder = moho::fetched::Install(
        {{"seton/", ""}, {"seton/seton_scenario.lua", "scenario"}, {"seton\\env\\seton.scmap", terrain}},
        "seton",
        mFolders,
        forGame
      );
      EXPECT_TRUE(folder) << folder.error();
      return folder.value_or(std::filesystem::path());
    }

    [[nodiscard]] static std::string Read(
      const std::filesystem::path& file
    )
    {
      std::ifstream in(file, std::ios::binary);
      return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    static void Write(
      const std::filesystem::path& file,
      const std::string& text
    )
    {
      std::filesystem::create_directories(file.parent_path());
      std::ofstream(file, std::ios::binary) << text;
    }

    std::filesystem::path mRoot;
    moho::fetched::Folders mFolders;
  };

  TEST_F(
    FetchedFiles,
    OnlyWhatAGameNeedsGoesIntoTheCache
  )
  {
    const std::vector<std::string> files{"mod_info.lua", "hook/lua/sim/unit.lua", ""};
    EXPECT_EQ(Place(files), mFolders.cache);
    EXPECT_EQ(Place(files, false), mFolders.own) << "the player chose it";
  }

  /**
   * FAF's init file mounts these for the maps and mods in the player's folders, and knows no other folder.
   */
  TEST_F(
    FetchedFiles,
    WhatLaysInAFolderOfTheGamesLanguageComesBack
  )
  {
    const std::filesystem::path product =
      std::filesystem::path("Gas Powered Games") / "Supreme Commander Forged Alliance";
    const std::filesystem::path vault = mRoot / "Documents" / "My Games" / product;
    const std::filesystem::path german = mRoot / "Documents" / "Eigene Spiele" / product;
    const std::filesystem::path french = mRoot / "Documents" / "Mes parties" / product;
    Write(vault / "mods" / "both" / "mod_info.lua", "the player's");
    Write(german / "mods" / "both" / "mod_info.lua", "an older one");
    Write(german / "mods" / "lost" / "mod_info.lua", "lost");
    Write(german / "replays" / "Ann" / "a.SCFAReplay", "a replay");
    Write(french / "maps" / "lost.v0001" / "lost_scenario.lua", "a map");
    Write(mRoot / "Documents" / "letters" / "mods" / "not one.txt", "the player's own");

    std::vector<std::filesystem::path> moved = moho::fetched::BringBack(vault);
    std::ranges::sort(moved);
    EXPECT_EQ(moved, (std::vector{vault / "maps" / "lost.v0001", vault / "mods" / "lost"}));
    EXPECT_EQ(Read(vault / "mods" / "lost" / "mod_info.lua"), "lost");
    EXPECT_EQ(Read(vault / "maps" / "lost.v0001" / "lost_scenario.lua"), "a map");
    // What the player has already stays, and so does everything that isn't a map or mod: that is BringSaves'.
    EXPECT_EQ(Read(vault / "mods" / "both" / "mod_info.lua"), "the player's");
    EXPECT_TRUE(std::filesystem::exists(german / "mods" / "both"));
    EXPECT_TRUE(std::filesystem::exists(german / "replays" / "Ann" / "a.SCFAReplay"));
    EXPECT_TRUE(std::filesystem::exists(mRoot / "Documents" / "letters" / "mods" / "not one.txt"));

    EXPECT_TRUE(moho::fetched::BringBack(vault).empty()); // nothing more at the next start
    EXPECT_TRUE(moho::fetched::BringBack(mRoot / "none" / "My Games" / product).empty());
  }

  /**
   * `<Documents>/<games>/<Company>/<Product>`
   */
  std::filesystem::path GameFolder(
    const std::filesystem::path& documents,
    const char* const games
  )
  {
    return documents / moho::PathFromUtf8(games) / "Gas Powered Games" / "Supreme Commander Forged Alliance";
  }

  /**
   * A phone had one of these for each language its game was played in.
   */
  TEST_F(
    FetchedFiles,
    SavesOfEveryLanguageMoveToOneFolder
  )
  {
    const std::filesystem::path documents = mRoot / "Documents";
    const std::filesystem::path mine = GameFolder(documents, "My Games");
    const std::filesystem::path german = GameFolder(documents, "Eigene Spiele");
    const std::filesystem::path russian = GameFolder(documents, "\u041c\u043e\u0438 \u0438\u0433\u0440\u044b");
    const std::filesystem::path polish = GameFolder(documents, "Moje gry");
    Write(mine / "replays" / "Ann" / "LastGame.SCFAReplay", "the last");
    Write(german / "replays" / "Ann" / "LastGame.SCFAReplay", "an older last");
    Write(german / "savegames" / "Ann" / "seton.SCFASave", "a save");
    Write(russian / "screenshots" / "one.png", "a picture");
    Write(russian / "mods" / "both" / "mod_info.lua", "one BringBack left");
    std::filesystem::create_directories(polish / "replays");
    Write(documents / "Moje gry" / "Another game" / "save.dat", "not ours");
    Write(documents / "letters" / "one.txt", "the player's own");

    EXPECT_EQ(moho::fetched::BringSaves(mine, false), 3u);
    EXPECT_EQ(Read(mine / "replays" / "Ann" / "LastGame.SCFAReplay"), "the last");
    EXPECT_EQ(Read(mine / "replays" / "Ann" / "LastGame (Eigene Spiele).SCFAReplay"), "an older last");
    EXPECT_EQ(Read(mine / "savegames" / "Ann" / "seton.SCFASave"), "a save");
    EXPECT_EQ(Read(mine / "screenshots" / "one.png"), "a picture");
    EXPECT_FALSE(std::filesystem::exists(documents / "Eigene Spiele"));
    EXPECT_FALSE(std::filesystem::exists(polish.parent_path()));
    EXPECT_TRUE(std::filesystem::exists(documents / "Moje gry" / "Another game" / "save.dat"));
    EXPECT_TRUE(std::filesystem::exists(russian / "mods" / "both" / "mod_info.lua"));
    EXPECT_FALSE(std::filesystem::exists(russian / "screenshots"));
    EXPECT_TRUE(std::filesystem::exists(documents / "letters" / "one.txt"));

    EXPECT_EQ(moho::fetched::BringSaves(mine, false), 0u);
    EXPECT_EQ(moho::fetched::BringSaves(mRoot / "none" / "My Games" / "a" / "b", false), 0u);
  }

  /**
   * The original game still reads the folder of its language.
   */
  TEST_F(
    FetchedFiles,
    SavesTheOriginalGameMayUseAreCopiedOnce
  )
  {
    const std::filesystem::path documents = mRoot / "Documents";
    const std::filesystem::path mine = GameFolder(documents, "My Games");
    const std::filesystem::path german = GameFolder(documents, "Eigene Spiele");
    const std::filesystem::path replay = std::filesystem::path("replays") / "Ann" / "a.SCFAReplay";
    Write(german / replay, "a replay");
    Write(german / "savegames" / "Ann" / "seton.SCFASave", "a save");
    Write(german / "screenshots" / "one.png", "a picture");
    const auto written = std::filesystem::file_time_type::clock::now() - std::chrono::hours(48);
    std::filesystem::last_write_time(german / replay, written);
    std::filesystem::create_directories(GameFolder(documents, "Moje gry"));

    EXPECT_EQ(moho::fetched::BringSaves(mine, true), 2u);
    EXPECT_EQ(Read(mine / replay), "a replay");
    EXPECT_EQ(Read(german / replay), "a replay");
    EXPECT_EQ(std::filesystem::last_write_time(mine / replay), std::filesystem::last_write_time(german / replay));
    EXPECT_FALSE(std::filesystem::exists(mine / "screenshots"));
    EXPECT_FALSE(std::filesystem::exists(documents / "Moje gry")) << "an empty one is only clutter";

    // A replay the player deletes doesn't come back at the next start.
    std::filesystem::remove(mine / replay);
    EXPECT_EQ(moho::fetched::BringSaves(mine, true), 0u);
    EXPECT_FALSE(std::filesystem::exists(mine / replay));

    // A start that ended before it was done: the next one copies the rest, and nothing twice.
    std::filesystem::remove(german / "scfa-re.txt");
    EXPECT_EQ(moho::fetched::BringSaves(mine, true), 1u);
    EXPECT_TRUE(std::filesystem::exists(mine / replay));
    EXPECT_FALSE(std::filesystem::exists(mine / "savegames" / "Ann" / "seton (Eigene Spiele).SCFASave"));
  }

  /**
   * Two starts of the program bring the same saves while a game that runs saves its own under the same names: once as
   * copies, once moved.
   */
  TEST_F(
    FetchedFiles,
    AFileThatAppearsWhileSavesAreBroughtStays
  )
  {
    constexpr std::size_t kSaves = 200;
    for (const bool keep : {true, false}) {
      const std::filesystem::path documents = mRoot / (keep ? "Copied" : "Moved");
      const std::filesystem::path mine = GameFolder(documents, "My Games") / "replays" / "Ann";
      const std::filesystem::path german = GameFolder(documents, "Eigene Spiele") / "replays" / "Ann";
      const auto name = [](const std::size_t save) {
        return std::to_string(save) + ".SCFAReplay";
      };
      for (std::size_t save = 0; save < kSaves; ++save) {
        Write(german / name(save), "brought " + std::to_string(save));
      }
      std::filesystem::create_directories(mine);
      std::vector<char> own(kSaves);
      {
        std::barrier start(3);
        std::vector<std::jthread> programs;
        for (int again = 0; again < 2; ++again) {
          programs.emplace_back([&] {
            start.arrive_and_wait();
            (void)moho::fetched::BringSaves(GameFolder(documents, "My Games"), keep);
          });
        }
        programs.emplace_back([&] {
          start.arrive_and_wait();
          for (std::size_t save = kSaves; save-- > 0;) {
            auto game = moho::fetched::WriteNew(mine, "the game's own");
            own[save] = game && game->Publish(mine / name(save)).value_or(false);
          }
        });
      }
      // The next start brings what the two hindered each other from.
      (void)moho::fetched::BringSaves(GameFolder(documents, "My Games"), keep);
      std::size_t second = 0;
      for (std::size_t save = 0; save < kSaves; ++save) {
        const std::string brought = "brought " + std::to_string(save);
        EXPECT_EQ(Read(mine / name(save)), own[save] ? "the game's own" : brought) << save;
        if (own[save]) {
          ++second;
          EXPECT_EQ(Read(mine / (std::to_string(save) + " (Eigene Spiele).SCFAReplay")), brought);
        }
        EXPECT_EQ(Read(german / name(save)), keep ? brought : std::string());
      }
      const std::filesystem::directory_iterator files(mine);
      EXPECT_EQ(std::ranges::distance(files, std::filesystem::directory_iterator()), kSaves + second)
        << "a file in the making, or a save twice";
    }
  }

  /**
   * Players linked the names to one folder themselves.
   */
  TEST_F(
    FetchedFiles,
    ALinkToTheSameFolderIsNoOtherFolder
  )
  {
    const std::filesystem::path documents = mRoot / "Documents";
    const std::filesystem::path mine = GameFolder(documents, "My Games");
    Write(mine / "replays" / "a.SCFAReplay", "a replay");
    std::error_code error;
    std::filesystem::create_directory_symlink(documents / "My Games", documents / "Eigene Spiele", error);
    if (error) {
      GTEST_SKIP() << "no right to make links here: " << error.message();
    }
    EXPECT_EQ(moho::fetched::BringSaves(mine, true), 0u);
    EXPECT_EQ(moho::fetched::BringSaves(mine, false), 0u);
    EXPECT_EQ(Read(mine / "replays" / "a.SCFAReplay"), "a replay");
  }

  TEST_F(
    FetchedFiles,
    WhatTheInitFileMountsOnTheSideStaysWithThePlayer
  )
  {
    EXPECT_EQ(Place({"mod_info.lua", "Sounds/Units.xwb"}), mFolders.own);
    EXPECT_EQ(Place({"Mission_scenario.lua", "movies/intro.sfd"}), mFolders.own);
    EXPECT_EQ(Place({"mod_info.lua", "custom-strategic-icons\\a.dds"}), mFolders.own);
    EXPECT_EQ(Place({"mod_info.lua", "custom-strategic-icons.scd"}), mFolders.own);
    EXPECT_EQ(Place({"mod_info.lua", "lua/sounds/list.lua", "sounds.lua"}), mFolders.cache);
  }

  TEST_F(
    FetchedFiles,
    AMapIsFoundInEitherFolderAndThePlayersFirst
  )
  {
    std::filesystem::create_directories(mFolders.cache / "seton");
    EXPECT_EQ(moho::fetched::Find(mFolders, "seton"), mFolders.cache / "seton");
    std::filesystem::create_directories(mFolders.own / "seton");
    EXPECT_EQ(moho::fetched::Find(mFolders, "seton"), mFolders.own / "seton");
    EXPECT_EQ(moho::fetched::Find(mFolders, "nowhere"), mFolders.own / "nowhere");
  }

  TEST_F(
    FetchedFiles,
    WhatTheGameFetchedReplacesOnlyItsOwnOlderCopy
  )
  {
    const std::filesystem::path theirs = Install("the player's", false);
    EXPECT_EQ(theirs, mFolders.own / "seton");
    EXPECT_FALSE(moho::fetched::Cached(mFolders, theirs));
    (void)Install("older", true);
    const std::filesystem::path cached = Install("newer", true);
    EXPECT_EQ(cached, mFolders.cache / "seton");
    EXPECT_TRUE(moho::fetched::Cached(mFolders, cached));
    EXPECT_EQ(Read(cached / "env" / "seton.scmap"), "newer");
    EXPECT_EQ(Read(theirs / "env" / "seton.scmap"), "the player's");
    EXPECT_FALSE(std::filesystem::exists(mFolders.cache / "seton.part"));
  }

  /**
   * The player chose it now: a copy in the cache would only take room, and come back once theirs is removed.
   */
  TEST_F(
    FetchedFiles,
    WhatThePlayerGetsTakesTheCachedCopyAway
  )
  {
    ASSERT_TRUE(std::filesystem::is_directory(Install("fetched", true)));
    const std::filesystem::path theirs = Install("chosen", false);
    EXPECT_EQ(Read(theirs / "env" / "seton.scmap"), "chosen");
    EXPECT_FALSE(std::filesystem::exists(mFolders.cache / "seton"));
  }

  TEST_F(
    FetchedFiles,
    ACachedFolderIsWholeUntilAFileOfItGoes
  )
  {
    const std::filesystem::path cached = Install("terrain", true);
    EXPECT_TRUE(moho::fetched::Whole(cached));
    std::filesystem::remove(cached / "env" / "seton.scmap");
    EXPECT_FALSE(moho::fetched::Whole(cached)) << "its scenario is still there";
    (void)Install("terrain", true);
    std::filesystem::remove(cached / ".whole");
    EXPECT_FALSE(moho::fetched::Whole(cached));
    EXPECT_FALSE(moho::fetched::Whole(mFolders.cache / "nowhere"));
  }

  /**
   * Windows, Linux and macOS have one folder for both.
   */
  TEST_F(
    FetchedFiles,
    WithoutACacheAllIsThePlayers
  )
  {
    mFolders.cache = mFolders.own;
    EXPECT_EQ(Place({"mod_info.lua"}), mFolders.own);
    EXPECT_EQ(moho::fetched::Find(mFolders, "Balance"), mFolders.own / "Balance");
    const std::filesystem::path folder = Install("terrain", true);
    EXPECT_FALSE(moho::fetched::Cached(mFolders, folder));
    EXPECT_TRUE(std::filesystem::exists(folder / "seton_scenario.lua"));
    EXPECT_FALSE(std::filesystem::exists(folder / ".whole")) << "FAF's client reads this folder too";
  }
} // namespace

#if SCFA_PLATFORM_POSIX
TEST_F(
  FetchedFiles,
  AWriteThatFailsOnlyWhenTheFileIsClosedIsAnError
)
{
  // A limit on a file's size stands in for a full disk. The bytes fit the stream's buffer, so that nothing goes to the
  // disk before the file is closed.
  rlimit before{};
  ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &before), 0);
  const auto handler = std::signal(SIGXFSZ, SIG_IGN);
  rlimit small = before;
  small.rlim_cur = 100;
  ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &small), 0);
  const auto written = moho::fetched::WriteWhole(mFolders.own / "replay", std::string(500, 'r'));
  ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &before), 0);
  (void)std::signal(SIGXFSZ, handler);
  EXPECT_FALSE(written);
  EXPECT_TRUE(std::filesystem::is_empty(mFolders.own)); // neither the file nor a part of it
}
#endif
