// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The runner at home (tools/replays, `scfa_replays runner`): what it plays next, what it keeps, what it takes from the
// vault and what its console shows. A small program stands in for headless. It writes some kB into the folder for
// temporary files.

// Engine addition: https://github.com/Draiget/scfa-re/issues/908
#include "ReplayFakes.h"

#include "tools/replays/Corpus.h"
#include "tools/replays/HomePool.h"
#include "tools/replays/HomeRunner.h"
#include "tools/replays/HomeScreen.h"
#include "tools/replays/HomeSystem.h"
#include "tools/replays/Zip.h"

#include "platform/Process.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <memory>
#include <string>
#include <thread>

namespace
{
  using namespace scfa::replays;
  using namespace scfa::replays::fakes;

  constexpr std::string_view kInit = "path = {}\nif custom_vault_path then\n\tLOG('x')\n"
                                     "\tLoadVaultContent(custom_vault_path)\nend\n";
  /**
   * A game of an hour, at which the vault has it.
   */
  constexpr const char* kHour = ", \"launched_at\": 1000, \"game_end\": 4600, \"featured_mod_versions\": {\"1\": 3841}";

  class ReplayRunner : public testing::Test
  {
  protected:
    ReplayRunner()
    {
      home.Make();
      const fs::path program = PathOf(SCFA_TEST_HEADLESS);
      headless = folder / "bin" / ("headless" + TextOf(program.extension()));
      Save(folder / "bin/init_faf.lua", kInit);
      fs::copy_file(program, headless);
      for (const fs::directory_entry& beside : fs::directory_iterator(program.parent_path())) {
        if (TextOf(beside.path().filename()).starts_with("clang_rt.")) { // the DLL of a build with AddressSanitizer
          fs::copy_file(beside.path(), headless.parent_path() / beside.path().filename());
        }
      }
      Configure({});
    }

    /**
     * Writes config.json for the stand-in, with these words for it.
     */
    void Configure(
      const Words& words,
      const std::string& more = ""
    )
    {
      std::string args;
      for (const std::string& word : words) {
        args += std::format("{}\"{}\"", args.empty() ? "" : ", ", word);
      }
      Save(
        folder / "data/config.json",
        std::format(
          "{{\"headless_exe\": \"{}\", \"headless_args\": [{}], \"game_version\": 3841, \"launch_gap_seconds\": 0, "
          "\"auto_fetch\": 0, \"request_delay\": 0, \"extra_map_dirs\": [\"{}\"]{}}}",
          TextOf(headless),
          args,
          TextOf(folder / "maps"),
          more
        )
      );
    }

    /**
     * Puts a recording into the pool that can be played.
     */
    void Pool(
      long long id,
      long long players = 2
    )
    {
      Save(home.Recording(id, "fafreplay"), Recording());
      Save(home.Recording(id, "scfareplay"), Stream());
      home.Add(Pooled{.id = id, .players = players, .beats = 1000, .map = "a_map"});
    }

    /**
     * Looks at everything until the runner ends, or for half a minute.
     */
    static bool Ends(
      HomeRunner& runner
    )
    {
      for (int n = 0; n < 600; ++n) {
        if (runner.Step()) {
          return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      return false;
    }

    /**
     * What the games came to, as <id> <verdict>. In the order of their numbers: games that play at the same time end in
     * any order.
     */
    std::string Results()
    {
      home.Refresh();
      Words results;
      for (const Ran& game : home.Games()) {
        results.push_back(std::format("{} {}", game.replay, game.verdict));
      }
      std::ranges::sort(results);
      return Join(results, ", ");
    }

    static std::unique_ptr<Faf> NoFaf(
      double
    )
    {
      return std::make_unique<StandInFaf>();
    }

    TemporaryFolder folder{"tests"};
    Home home{folder / "data", PathOf(SCFA_SOURCE_DIR)};
    fs::path headless;
  };

  TEST_F(
    ReplayRunner,
    TheCoreSetIsPlayedFirstAndNothingTwice
  )
  {
    const long long core = CoreSet()[0];
    const long long extended = ExtendedSet()[0];
    Pool(7, 1);
    Pool(8);
    Pool(9);
    Pool(extended);
    Pool(core);
    home.Add(Pooled{.id = 6, .reason = "sim mod Other"});
    home.Add(Ran{.replay = 8, .build = "b1", .verdict = "aborted"}, Object({}));
    home.Add(Ran{.replay = 9, .build = "b1", .verdict = "desync"}, Object({}));
    const auto waiting = [&](const char* build) {
      Words ids;
      for (const Pooled* one : home.Waiting(build)) {
        ids.push_back(std::to_string(one->id));
      }
      return Join(ids, " ");
    };
    EXPECT_EQ(waiting("b1"), std::format("{} {} 8 7", core, extended)) << "A game that was ended is played again.";
    EXPECT_EQ(waiting("b2"), std::format("{} {} 8 9 7", core, extended));
    EXPECT_EQ(home.Ready(), 5u);
  }

  /**
   * The console and the runner may be two programs.
   */
  TEST_F(
    ReplayRunner,
    AProgramReadsWhatAnotherWrites
  )
  {
    Home other(folder / "data", PathOf(SCFA_SOURCE_DIR));
    Pool(1);
    Append(folder / "data/pool.jsonl", "{\"id\": 2, \"mo"); // it is being written
    other.Refresh();
    EXPECT_EQ(other.Pool().size(), 1u);
    Append(folder / "data/pool.jsonl", "d\": \"faf\"}\n");
    other.Refresh();
    EXPECT_EQ(other.Pool().size(), 2u);

    (void)other.Tell([](Control& control) {
      control.instances = 7;
      control.paused = true;
    });
    EXPECT_EQ(home.Told().instances, 7);
    EXPECT_TRUE(home.Told().paused);
    Save(folder / "data/control.json", "\xEF\xBB\xBF{\"instances\": 2}"); // PowerShell writes it so
    EXPECT_EQ(home.Told().instances, 2);
    EXPECT_FALSE(home.Told().paused);

    home.SetHeadless(false);
    EXPECT_FALSE(other.Config().headless);
    EXPECT_EQ(other.Config().headlessExe, headless) << "What its user wrote stays.";
  }

  TEST_F(
    ReplayRunner,
    PlaysThePoolAndStopsWhenItIsTold
  )
  {
    Pool(1);
    Pool(2);
    HomeRunner runner(home, false, NoFaf);
    EXPECT_FALSE(runner.Step());
    EXPECT_TRUE(home.Runner()) << "Others see that it is going.";
    for (int n = 0; n < 200 && Results() != "1 pass, 2 pass"; ++n) {
      EXPECT_FALSE(runner.Step());
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_EQ(Results(), "1 pass, 2 pass");
    (void)home.Tell([](Control& control) {
      control.stop = true;
    });
    EXPECT_TRUE(runner.Step());
    ASSERT_EQ(home.Builds().size(), 1u);
    EXPECT_TRUE(fs::exists(home.Builds()[0].exe)) << "It plays a copy, so that a build can replace the program.";
    EXPECT_NE(home.Builds()[0].exe, headless);
    const std::string results = Load(folder / "data/results.txt");
    EXPECT_TRUE(results.contains("replay=2 verdict=pass first_beat=- beat=1000 game=1:40")) << results;
  }

  /**
   * FAF's init file empties the shader cache in this folder, and the game keeps its preferences and recordings there.
   */
  TEST_F(
    ReplayRunner,
    AGameKeepsItsFilesAwayFromThePlayers
  )
  {
    Pool(1);
    Pool(2); // a system that remembers its answers would send it to the first game's folders
    Configure({"folder"});
    HomeRunner runner(home, false, NoFaf);
    for (int n = 0; n < 200 && Results() != "1 pass, 2 pass"; ++n) {
      EXPECT_FALSE(runner.Step());
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_EQ(Results(), "1 pass, 2 pass");
    const std::string build = home.Builds().at(0).name;
    for (const char* const game : {"1", "2"}) {
      const fs::path profile = fs::absolute(folder / "data/profiles" / PathOf(build) / game).lexically_normal();
      const std::string said = Load(folder / std::format("data/logs/{}/{}.out", build, game));
#if SCFA_PLATFORM_WINDOWS
      EXPECT_TRUE(said.contains("folder " + fs::path(profile / "AppData/Local").make_preferred().string())) << said;
#else
      EXPECT_TRUE(said.contains("folder " + TextOf(profile / "data"))) << said;
#endif
      EXPECT_FALSE(fs::exists(profile)) << "It goes with its game.";
    }
  }

  TEST_F(
    ReplayRunner,
    KeepsWhatAnAnalysisOfADesyncNeeds
  )
  {
    Pool(1);
    Configure({"differs"});
    (void)home.Tell([](Control& control) {
      control.instances = 1;
    });
    HomeRunner runner(home, false, NoFaf);
    for (int n = 0; n < 400 && Results() != "1 desync"; ++n) {
      EXPECT_FALSE(runner.Step());
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    Pool(2);
    Configure({"waits"});
    EXPECT_FALSE(runner.Step()); // the next one starts, and is ended with the runner
    (void)home.Tell([](Control& control) {
      control.stopNow = true;
    });
    EXPECT_TRUE(runner.Step());
    EXPECT_EQ(Results(), "1 desync, 2 aborted");
    const std::string kept = std::format("data/desyncs/{}/1_beat500", home.Builds().at(0).name);
    EXPECT_EQ(Join(NamesIn(folder / kept), " "), "1.fafreplay 1.out 1.scfareplay info.json");
    EXPECT_EQ(WholeIn(LoadJson(folder / kept / "info.json"), "first_beat"), 500);
  }

  TEST_F(
    ReplayRunner,
    RecordsAGameOnceWhenItsFilesCannotBeKept
  )
  {
    Pool(1);
    Configure({"differs"});
    Save(folder / "data/desyncs", "a file where the folder should be");
    HomeRunner runner(home, false, NoFaf);
    for (int n = 0; n < 400 && Results().empty(); ++n) {
      EXPECT_FALSE(runner.Step());
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_FALSE(runner.Step());
    EXPECT_FALSE(runner.Step());
    EXPECT_EQ(Results(), "1 desync");
    EXPECT_TRUE(Load(folder / "data/runner.log").contains("the files of replay 1 aren't kept"));
  }

  TEST_F(
    ReplayRunner,
    RunsInANewFolderUntilItIsTold
  )
  {
    Pool(1);
    ASSERT_FALSE(fs::exists(folder / "data/state.json"));
    int looks = 0;
    HomeRunner(home, false, NoFaf).Run([&] {
      return Results() == "1 pass" || ++looks == 300;
    });
    EXPECT_EQ(Results(), "1 pass");
    EXPECT_FALSE(home.Runner());
  }

  /**
   * A suspended one doesn't hear that its runner died.
   */
  TEST_F(
    ReplayRunner,
    EndsTheGamesOfARunnerThatWasKilled
  )
  {
#if SCFA_PLATFORM_WINDOWS
    GTEST_SKIP() << "Windows ends them with their runner.";
#else
    const auto start = [&](const std::string& word) {
      return *platform::process::Child::Spawn(
        "/bin/sh", {"-c", "echo started; sleep 60", word}, TextOf(folder / ""), TextOf(folder / word)
      );
    };
    const auto left = start(HomeGame::TitleOf(1));
    const auto other = start("something-else");
    for (int n = 0; n < 500 && Load(folder / HomeGame::TitleOf(1)).empty();
         ++n) { // until then it is a copy of this one
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_TRUE(SetSuspended(left->Id(), true));
    EndLeftOver(left->Id(), HomeGame::TitleOf(1));
    EndLeftOver(other->Id(), HomeGame::TitleOf(1));
    for (int n = 0; n < 100 && left->Running(); ++n) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_FALSE(left->Running());
    EXPECT_TRUE(other->Running());
#endif
  }

  /**
   * A broken program would else fail each recording of the pool.
   */
  TEST_F(
    ReplayRunner,
    PausesWhenNoGameStarts
  )
  {
    for (const long long id : {1, 2, 3, 4}) {
      Pool(id);
    }
    Configure({"dies"});
    (void)home.Tell([](Control& control) {
      control.instances = 1;
    });
    HomeRunner runner(home, false, NoFaf);
    for (int n = 0; n < 400 && !home.Told().paused; ++n) {
      EXPECT_FALSE(runner.Step());
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(home.Told().paused);
    EXPECT_EQ(Results(), "1 launchfail, 1 launchfail, 1 launchfail");
    EXPECT_EQ(home.Waiting(home.Builds().at(0).name).size(), 4u) << "None of them was judged.";
  }

  TEST_F(
    ReplayRunner,
    TheInitFileBringsMapsModAndHook
  )
  {
    fs::create_directories(folder / "maps");
    Save(folder / "data/mods/m28ai.v0099/M28AI/mod_info.lua", "");
    const HomeConfig config = home.Config();
    EXPECT_EQ(WriteHomeInit(home, config, folder / "bin", std::nullopt), "init_parity.lua");
    EXPECT_FALSE(Load(folder / "bin/init_parity.lua").contains("m28ai"));
    EXPECT_EQ(WriteHomeInit(home, config, folder / "bin", 99), "init_parity_m28_v0099.lua");
    const std::string init = Load(folder / "bin/init_parity_m28_v0099.lua");
    std::size_t at = 0;
    for (const std::string& part :
         {std::format("custom_vault_path = '{}'", TextOf(fs::absolute(folder / "data/vault"))),
          std::string("if custom_vault_path then"),
          std::string("\tLoadVaultContent(custom_vault_path)"),
          std::format("\tMountMapContent('{}')", TextOf(folder / "maps")),
          std::string("/m28ai.v0099/M28AI', '/mods/m28ai')\nend"),
          std::string("/tools/replay-parity/hook', mountpoint = '/parityhook' }")}) {
      at = init.find(part, at);
      ASSERT_NE(at, std::string::npos) << part << " is not at its place in\n" << init;
    }
    EXPECT_THROW((void)WriteHomeInit(home, config, folder / "bin", 98), Failure) << "That version isn't there.";
    Save(folder / "bin/init_faf.lua", "path = {}\n");
    EXPECT_THROW((void)WriteHomeInit(home, config, folder / "bin", std::nullopt), Failure);
  }

  // ---- The vault ----

  std::string MapZip(
    const TemporaryFolder& folder
  )
  {
    ZipWriter zip(folder / "map.zip");
    zip.Add({.name = "a_map/a_map_scenario.lua"}, "", false);
    zip.Finish();
    return Load(folder / "map.zip");
  }

  TEST_F(
    ReplayRunner,
    TakesFromTheVaultWhatCanBePlayed
  )
  {
    Configure({}, ", \"scan_range\": [101, 107]");
    StandInFaf faf;
    faf.answers["101"] = {Recording(Stream(), "faf", kHour)};
    faf.answers["102"] = {Recording(Stream(), "coop", kHour)};
    faf.answers["103"] = {Recording(Stream(), "faf", ", \"featured_mod_versions\": {\"1\": 3840}")};
    faf.answers["104"] = {Recording(Stream(), "faf", std::string(kHour) + ", \"complete\": false")};
    faf.answers["105"] = {Recording(Stream(), "faf", ", \"featured_mod_versions\": {\"1\": 3841}")};
    faf.answers["106"] = {
      Recording(Stream(Beats(1000), Told("mod") + Table(Told("name") + Told("Other"))), "faf", kHour)
    };
    faf.answers["a_map.zip"] = {MapZip(folder)};
    std::string said;
    Filler filler(home, faf, [&](const std::string& line) {
      said += line + '\n';
    });
    filler.Fetch(5, [] {
      return false;
    });
    EXPECT_EQ(home.Ready(), 1u) << said;
    EXPECT_TRUE(home.Pool().at(101).reason.empty());
    EXPECT_EQ(Load(home.Recording(101, "scfareplay")), Stream());
    EXPECT_TRUE(fs::exists(folder / "data/vault/maps/a_map/a_map_scenario.lua"));
    EXPECT_TRUE(said.contains("gave up")) << "The range has no more: " << said;
    const JsonNode state = home.Read("fetch.json");
    EXPECT_FALSE(state.Bool("active"));
    const JsonNode& skipped = Need(state, "skipped");
    for (const char* const why : {"coop", "v3840", "incomplete", "short"}) {
      EXPECT_EQ(skipped.Number(why), 1) << why;
    }

    std::string again;
    Filler second(home, faf, [&](const std::string& line) {
      again += line + '\n';
    });
    second.Fetch(1, [] {
      return false;
    });
    EXPECT_TRUE(again.contains("gave up after 0")) << "It looks at none twice: " << again;
  }

  TEST_F(
    ReplayRunner,
    ALostDownloadIsTriedAgain
  )
  {
    Save(folder / "in/1.fafreplay", Recording(Stream(), "faf", kHour));
    Save(folder / "in/2.fafreplay", Recording(Stream(), "faf", kHour).substr(0, 200));
    Save(folder / "in/3.fafreplay", Recording(Stream(), "coop", kHour));
    StandInFaf faf;
    const auto quiet = [](const std::string&) {};
    Filler(home, faf, quiet).Import(folder / "in");
    EXPECT_TRUE(home.Pool().at(1).reason.starts_with("map a_map: ")) << home.Pool().at(1).reason;
    EXPECT_TRUE(home.Pool().at(2).reason.starts_with("unreadable: ")) << home.Pool().at(2).reason;
    EXPECT_FALSE(home.Pool().at(3).again) << "That can never be played.";

    faf.answers["a_map.zip"] = {MapZip(folder)};
    faf.answers["2"] = {Recording(Stream(), "faf", kHour)};
    Filler(home, faf, quiet).Retry();
    EXPECT_EQ(home.Ready(), 2u);
  }

  // ---- The console ----

  TEST_F(
    ReplayRunner,
    TheScreenFitsItsWindow
  )
  {
    EXPECT_EQ(Fit("\x1b[31mabc\x1b[0mdef", 4), "\x1b[31mabc\x1b[0md\x1b[0m");
    EXPECT_EQ(Fit("\xC3\xA9\xC3\xA9\xC3\xA9", 2), "\xC3\xA9\xC3\xA9\x1b[0m");

    Pool(1);
    Pool(2);
    home.Add(Build{.name = "b1", .exe = headless, .commit = "abc a change"});
    home.Add(
      Ran{.replay = 1, .build = "b1", .finished = "2026-12-29 01:02:03", .verdict = "desync", .firstBeat = 500},
      Object({})
    );
    home.Write(
      "state.json",
      Object({
        {"updated_ts", Real(SecondsNow())},
        {"pid", Whole(77)},
        {"running", scfa::online::JsonBool(true)},
        {"build", scfa::online::JsonString("b1")},
        {"games",
         scfa::online::JsonArray(
           {Object({{"id", Whole(2)}, {"state", scfa::online::JsonString("running")}, {"game_s", Real(50)}})}
         )},
      })
    );
    for (int n = 0; n < 60; ++n) {
      home.Log(std::format("line {}", n));
    }
    const std::string screen = Screen(home, "here", "a message", 200, 40);
    for (const char* const part : {
           "runner 77 (here)",
           "abc a change",
           "1/2",
           "desync 1",
           "01:02:03",
           "first difference at beat 500",
           "[##########..........]",
           "line 59",
           "[q]",
           "a message",
         }) {
      EXPECT_TRUE(screen.contains(part)) << part << " is missing in\n" << screen;
    }
    EXPECT_FALSE(screen.contains("line 0\x1b"));
    for (const std::size_t height : {40, 20, 10}) {
      const std::string low = Screen(home, "here", "", 60, height);
      EXPECT_LT(std::ranges::count(low, '\n'), static_cast<std::ptrdiff_t>(height)) << "A line more would scroll it.";
      EXPECT_TRUE(low.contains("[+/-]"));
    }
  }
} // namespace
