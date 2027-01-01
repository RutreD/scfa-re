// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The player's own copy of a FAF game (src/moho/app/KeptReplays.h).
#include <gtest/gtest.h>

#include <barrier>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <expected>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "moho/app/KeptReplays.h"
#include "online/FafReplay.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#if SCFA_PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace
{
  /**
   * A variable for the programs that are started while it lives.
   */
  class Variable
  {
  public:
    Variable(
      const char* const name,
      const std::string& value
    )
      : mName(name)
    {
      if (const char* const before = std::getenv(name)) {
        mBefore = before;
      }
      Set(name, value.c_str());
    }
    ~Variable()
    {
      Set(mName, mBefore ? mBefore->c_str() : nullptr);
    }
    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;

  private:
    static void Set(
      const char* const name,
      const char* const value
    )
    {
#if SCFA_PLATFORM_WINDOWS
      (void)::SetEnvironmentVariableA(name, value);
#else
      (void)(value != nullptr ? ::setenv(name, value, 1) : ::unsetenv(name));
#endif
    }

    const char* mName;
    std::optional<std::string> mBefore;
  };

  class KeptReplays : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mRoot = std::filesystem::path(::testing::TempDir()) / "scfa_kept_replays";
      std::filesystem::remove_all(mRoot);
      std::filesystem::create_directories(mRoot);
      mFolder = mRoot / "replays" / "FAF"; // made by the first game
    }

    void TearDown() override
    {
      std::error_code error;
      std::filesystem::remove_all(mRoot, error);
    }

    /**
     * The head of a recording as the game writes it, with two players, then `tail`.
     */
    [[nodiscard]] static std::string Recording(
      const std::string& tail
    )
    {
      using namespace std::string_literals;
      return "Supreme Commander v1.50.3841\0\r\n\0Replay v1.9\r\n/maps/SCMP_009/SCMP_009.scmap\0\r\n\x1a\0"s +
        "\0\0\0\0"s + "\0\0\0\0"s + "\x02"s + "One\0\0\0\0\0"s + "Two\0\0\0\0\0"s + tail;
    }

    [[nodiscard]] static moho::kept::Game Game()
    {
      moho::kept::Game game;
      game.uid = "28297458";
      game.login = "One";
      game.featuredMod = "faf";
      return game;
    }

    [[nodiscard]] static std::string Read(
      const std::filesystem::path& file
    )
    {
      std::ifstream in(file, std::ios::binary);
      return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    [[nodiscard]] std::size_t Files() const
    {
      std::size_t files = 0;
      std::error_code error;
      for (const auto& entry : std::filesystem::recursive_directory_iterator(mRoot, error)) {
        files += entry.is_regular_file() ? 1u : 0u;
      }
      return files;
    }

    std::filesystem::path mRoot;
    std::filesystem::path mFolder;
  };
} // namespace

TEST_F(
  KeptReplays,
  AGameReadsBackByteForByteWithWhatTheLobbySaidOfIt
)
{
  moho::kept::Game game = Game();
  scfa::online::FafGame listed;
  listed.title = "A \"game\"";
  listed.host = "Two";
  listed.mapname = "another"; // what the game played counts, not what the lobby last heard
  listed.launchedAt = 1797793500.0;
  listed.playingSeconds = 600.0;
  listed.simMods = {{"abc", "Mod A"}}; // the host took it out before the start: the recording has none
  listed.teams = {{"2", {"One"}}, {"3", {"Two"}}, {"-1", {"Somebody"}}};
  game.listed = std::move(listed);
  const std::string recording = Recording(std::string(100000, '\7'));
  const auto file = moho::kept::Keep(mFolder, game, recording);
  ASSERT_TRUE(file) << file.error();
  EXPECT_EQ(*file, mFolder / "28297458-One.fafreplay");
  EXPECT_LT(std::filesystem::file_size(*file), recording.size() / 10);

  const auto read = scfa::online::DecodeFafReplay(Read(*file));
  ASSERT_TRUE(read) << read.error();
  EXPECT_EQ(read->stream, recording);
  EXPECT_EQ(read->header.String("compression"), "zstd"); // for other readers: ours also knows it by the bytes
  EXPECT_EQ(read->header.Number("version"), 2.0);
  EXPECT_TRUE(read->header.Bool("complete"));
  EXPECT_EQ(read->header.String("uid"), "28297458");
  EXPECT_EQ(read->header.String("recorder"), "One");
  EXPECT_EQ(read->header.String("title"), "A \"game\"");
  EXPECT_EQ(read->header.String("host"), "Two");
  EXPECT_EQ(read->header.String("mapname"), "scmp_009");
  EXPECT_EQ(read->header.String("featured_mod"), "faf");
  EXPECT_EQ(read->header.Number("launched_at"), 1797793500.0);
  EXPECT_EQ(read->header.Number("game_end"), 1797794100.0);
  EXPECT_EQ(read->header.Number("num_players"), 2.0); // without the observer
  const auto* const mods = read->header.Get("sim_mods");
  ASSERT_NE(mods, nullptr);
  EXPECT_TRUE(mods->members.empty());
  const auto* const teams = read->header.Get("teams");
  ASSERT_NE(teams, nullptr);
  ASSERT_EQ(teams->members.size(), 3u);
  EXPECT_EQ(teams->members[1].first, "3");
  EXPECT_EQ(teams->members[1].second.items.at(0).text, "Two");
  EXPECT_EQ(Files(), 1u); // nothing half-written is left beside it
}

TEST_F(
  KeptReplays,
  WithoutTheLobbyTheHeaderHasWhatTheRecordingSays
)
{
  moho::kept::Game game = Game();
  game.whole = false;
  const auto file = moho::kept::Keep(mFolder, game, Recording("x"));
  ASSERT_TRUE(file) << file.error();
  const auto header = scfa::online::ReadFafReplayHeader(Read(*file));
  ASSERT_TRUE(header) << header.error();
  EXPECT_FALSE(header->Bool("complete"));
  EXPECT_EQ(header->Get("game_end"), nullptr); // no start is known, so no length
  EXPECT_EQ(header->String("mapname"), "scmp_009");
  EXPECT_EQ(header->Number("num_players"), 2.0);
  const auto* const teams = header->Get("teams");
  ASSERT_NE(teams, nullptr);
  ASSERT_EQ(teams->members.size(), 1u);
  EXPECT_EQ(teams->members[0].first, "1"); // no team
  ASSERT_EQ(teams->members[0].second.items.size(), 2u);
  EXPECT_EQ(teams->members[0].second.items[1].text, "Two");
}

TEST_F(
  KeptReplays,
  TheLobbyStandsInForAHeadThatCannotBeRead
)
{
  moho::kept::Game game = Game();
  scfa::online::FafGame listed;
  listed.mapname = "scmp_009";
  listed.simMods = {{"abc", "Mod A"}};
  game.listed = std::move(listed);
  const auto file = moho::kept::Keep(mFolder, game, "no head");
  ASSERT_TRUE(file) << file.error();
  const auto header = scfa::online::ReadFafReplayHeader(Read(*file));
  ASSERT_TRUE(header) << header.error();
  EXPECT_EQ(header->String("mapname"), "scmp_009");
  const auto* const mods = header->Get("sim_mods");
  ASSERT_NE(mods, nullptr);
  EXPECT_EQ(mods->String("abc"), "Mod A");
}

TEST_F(
  KeptReplays,
  AFileThatIsThereStays
)
{
  const std::string first = Recording("the first");
  const std::string second = Recording("the second");
  const auto one = moho::kept::Keep(mFolder, Game(), first);
  const auto two = moho::kept::Keep(mFolder, Game(), second);
  ASSERT_TRUE(one) << one.error();
  ASSERT_TRUE(two) << two.error();
  EXPECT_EQ(*two, mFolder / "28297458-One (2).fafreplay");
  EXPECT_EQ(scfa::online::DecodeFafReplay(Read(*one))->stream, first);
  EXPECT_EQ(scfa::online::DecodeFafReplay(Read(*two))->stream, second);
}

/**
 * A match that is entered again ends while its first recording is still being saved, or two games of one player end at
 * once.
 */
TEST_F(
  KeptReplays,
  GamesKeptAtTheSameMomentAllStayWhole
)
{
  constexpr std::size_t kGames = 8;
  constexpr std::size_t kRounds = 20;
  const auto recording = [](const std::size_t game) {
    return Recording(std::string(20'000 * (game + 1), static_cast<char>('a' + game)));
  };
  for (std::size_t round = 0; round < kRounds; ++round) {
    std::filesystem::remove_all(mFolder);
    const std::string old = Recording("the one that was there");
    const auto first = moho::kept::Keep(mFolder, Game(), old);
    ASSERT_TRUE(first) << first.error();
    const std::string oldFile = Read(*first);

    std::vector<std::expected<std::filesystem::path, std::string>> kept(kGames);
    {
      std::barrier start(static_cast<std::ptrdiff_t>(kGames));
      std::vector<std::jthread> saves;
      for (std::size_t game = 0; game < kGames; ++game) {
        saves.emplace_back([&, game] {
          const std::string mine = recording(game);
          start.arrive_and_wait();
          kept[game] = moho::kept::Keep(mFolder, Game(), mine);
        });
      }
    }
    std::set<std::filesystem::path> names{*first};
    for (std::size_t game = 0; game < kGames; ++game) {
      ASSERT_TRUE(kept[game]) << kept[game].error();
      EXPECT_TRUE(names.insert(*kept[game]).second) << *kept[game] << " is another save's too";
      const auto read = scfa::online::DecodeFafReplay(Read(*kept[game]));
      ASSERT_TRUE(read) << read.error();
      EXPECT_EQ(read->stream.size(), recording(game).size());
      EXPECT_TRUE(read->stream == recording(game)) << "game " << game;
    }
    EXPECT_EQ(Read(*first), oldFile);
    EXPECT_TRUE(names.contains(mFolder / "28297458-One (9).fafreplay")) << "a free number was passed over";
    EXPECT_EQ(Files(), kGames + 1) << "a file in the making is left";
  }
}

/**
 * One of the programs of the next test, which starts it.
 */
TEST(
  KeptReplaysProgram,
  DISABLED_KeepsTenGames
)
{
  const char* const folder = std::getenv("SCFA_KEPT_REPLAYS_FOLDER");
  const char* const start = std::getenv("SCFA_KEPT_REPLAYS_START");
  ASSERT_TRUE(folder != nullptr && start != nullptr);
  while (std::chrono::system_clock::now().time_since_epoch() < std::chrono::milliseconds(std::atoll(start))) {}
  moho::kept::Game game;
  game.uid = "28297458";
  for (int number = 0; number < 10; ++number) {
    const std::string mine = std::to_string(platform::process::CurrentProcessId()) + ":" + std::to_string(number);
    const auto file = moho::kept::Keep(folder, game, mine);
    ASSERT_TRUE(file) << file.error();
  }
}

/**
 * A lock inside one program would not be enough.
 */
TEST_F(
  KeptReplays,
  GamesThatSeveralProgramsKeepAllStay
)
{
  const auto program = platform::process::CurrentProgram();
  if (!program || !platform::process::CanStart(*program)) {
    GTEST_SKIP() << "no program can be started here";
  }
  const auto start = std::chrono::system_clock::now().time_since_epoch() + std::chrono::seconds(2);
  const std::string at = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(start).count());
  std::filesystem::create_directories(mFolder);
  constexpr std::size_t kPrograms = 4;
  std::vector<std::expected<platform::process::Output, std::string>> ended(kPrograms);
  {
    // The parts that ctest divides this program into would leave the one case out of some.
    const Variable whole("GTEST_TOTAL_SHARDS", "1");
    const Variable first("GTEST_SHARD_INDEX", "0");
    const Variable folder("SCFA_KEPT_REPLAYS_FOLDER", mFolder.string());
    const Variable together("SCFA_KEPT_REPLAYS_START", at);
    std::vector<std::jthread> programs;
    for (auto& one : ended) {
      programs.emplace_back([&one, &program] {
        one = platform::process::Run(
          *program, {"--gtest_also_run_disabled_tests", "--gtest_filter=KeptReplaysProgram.*"}, std::chrono::seconds(60)
        );
      });
    }
  }
  for (const auto& one : ended) {
    ASSERT_TRUE(one) << one.error();
    EXPECT_EQ(one->exitCode, 0) << one->out;
  }
  std::set<std::string> games;
  for (const auto& entry : std::filesystem::directory_iterator(mFolder)) {
    const auto read = scfa::online::DecodeFafReplay(Read(entry.path()));
    ASSERT_TRUE(read) << entry.path() << ": " << read.error();
    games.insert(read->stream);
  }
  EXPECT_EQ(games.size(), 10 * kPrograms) << "a game was replaced by another";
  EXPECT_EQ(Files(), 10 * kPrograms) << "a file in the making is left";
}

TEST_F(
  KeptReplays,
  TheLastNumberIsUsedAndThenItIsAnError
)
{
  std::filesystem::create_directories(mFolder);
  std::ofstream(mFolder / "28297458-One.fafreplay") << "mine";
  for (int copy = 2; copy < 999; ++copy) {
    std::ofstream(mFolder / ("28297458-One (" + std::to_string(copy) + ").fafreplay")) << "mine";
  }
  const auto last = moho::kept::Keep(mFolder, Game(), Recording("x"));
  ASSERT_TRUE(last) << last.error();
  EXPECT_EQ(*last, mFolder / "28297458-One (999).fafreplay");
  const auto none = moho::kept::Keep(mFolder, Game(), Recording("y"));
  ASSERT_FALSE(none);
  EXPECT_NE(none.error().find("taken"), std::string::npos) << none.error();
  EXPECT_EQ(scfa::online::DecodeFafReplay(Read(*last))->stream, Recording("x"));
  EXPECT_EQ(Files(), 999u);
}

TEST_F(
  KeptReplays,
  AFolderThatCannotBeWrittenIsAnErrorAndLeavesNothing
)
{
  std::ofstream(mRoot / "replays") << "a file where the folder would be";
  const auto file = moho::kept::Keep(mFolder, Game(), Recording("x"));
  ASSERT_FALSE(file);
  EXPECT_NE(file.error().find("unwritable"), std::string::npos) << file.error();
  EXPECT_EQ(Files(), 1u);
}

TEST_F(
  KeptReplays,
  ANameNeverLeavesTheFolder
)
{
  moho::kept::Game game = Game();
  game.login = "../../One";
  const auto file = moho::kept::Keep(mFolder, game, Recording("x"));
  ASSERT_TRUE(file) << file.error();
  EXPECT_EQ(*file, mFolder / "28297458.fafreplay");
  for (const char* const uid : {"../28297458", "028297458", "0", ""}) { // no game numbers, or none that JSON can hold
    game.uid = uid;
    EXPECT_FALSE(moho::kept::Keep(mFolder, game, Recording("x"))) << uid;
  }
  EXPECT_EQ(Files(), 1u);
}
