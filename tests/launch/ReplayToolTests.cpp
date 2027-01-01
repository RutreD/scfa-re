// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The program that plays recorded games (tools/replays): what it makes of headless's words, of damaged recordings, of
// saved points and of a plan. No game is played. It writes some kB into the folder for temporary files.

// Engine addition: https://github.com/Draiget/scfa-re/issues/908
#include "tools/replays/Api.h"
#include "ReplayFakes.h"

#include "tools/replays/Commands.h"
#include "tools/replays/Export.h"
#include "tools/replays/Plan.h"
#include "tools/replays/Prewarm.h"
#include "tools/replays/Probe.h"
#include "tools/replays/Report.h"
#include "tools/replays/Shard.h"
#include "tools/replays/Stage.h"
#include "tools/replays/Views.h"

#include "moho/sim/SimChecksumMessage.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#include <gtest/gtest.h>

#include "zstd.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#if SCFA_PLATFORM_POSIX
#include <csignal>
#include <sys/resource.h>
#endif

namespace
{
  using namespace scfa::replays;
  using namespace scfa::replays::fakes;

  void Unset(
    const char* variable
  )
  {
#if SCFA_PLATFORM_WINDOWS
    _putenv_s(variable, "");
#else
    unsetenv(variable);
#endif
  }

  class ReplayTool : public testing::Test
  {
  protected:
    ReplayTool()
    {
      // Else what is made up here would stand in the results of a job at GitHub.
      Unset("GITHUB_OUTPUT");
      Unset("GITHUB_STEP_SUMMARY");
    }

    TemporaryFolder folder{"tests"};
  };

  // ---- What headless says ----

  const std::string kSomebodys(32, 'b');

  /**
   * The checksums of the players: b and c at beat 500, and what else is given.
   */
  Checksums Recorded500(
    const Checksums& more = {}
  )
  {
    Checksums all = more;
    all[500] = {{"b", {"Somebody"}}, {"c", {"Other"}}};
    return all;
  }

  std::string Differs(
    const std::string& sim,
    const std::string& theirs,
    const char* client
  )
  {
    char line[256];
    std::snprintf(line, sizeof line, moho::kChecksumMismatchFormat, 500, sim.c_str(), theirs.c_str(), client);
    return line;
  }

  std::string Shown(
    const std::string& verdict,
    const Course& course
  )
  {
    return verdict + (course.firstDifference ? std::format(" {}", *course.firstDifference) : "");
  }

  std::string End(
    long long beat
  )
  {
    return std::format(
      "[r1] loaded in 1.0s\n[r1] GAME-ENDED beat {0}\n[r1] beats={0} last-beat={0} game-over=True\n"
      "[r1] VERDICT ended=True crash=False\n",
      beat
    );
  }

  /**
   * The verdict on a game of which headless said <log>.
   */
  std::string Judged(
    const std::string& log,
    const Checksums& recorded = {},
    const Checks& checks = {}
  )
  {
    Course course([&] {
      return recorded;
    });
    for (const std::string_view line : Lines(log)) {
      course.Read(line);
    }
    const std::optional<std::string> verdict = course.Verdict(checks, false, "0");
    return Shown(verdict ? *verdict : course.WholeGame(1000), course);
  }

  /**
   * The sim writes the line in its own words, and the program finds it by them. When only one of the two changed, each
   * game that differed from its recording passed (https://github.com/Draiget/scfa-re/pull/864).
   */
  TEST_F(
    ReplayTool,
    AGameThatDiffersIsADesync
  )
  {
    const std::string sims(32, 'a');
    EXPECT_EQ(Judged(End(1000)), "pass");
    EXPECT_EQ(Judged("[r1] " + Differs(sims, kSomebodys, "Somebody") + "\n" + End(1000)), "desync 500");
    EXPECT_EQ(
      Judged(std::format("Checksum for beat 500 mismatched: {} (sim) != {} (Somebody).\n", sims, kSomebodys)),
      "desync 500"
    ) << "The original game's words, which older logs have.";
    EXPECT_EQ(Judged("[r1] loaded in 1.0s\n[r1] beat 900 game time 0:01:30 after 3.0s\n"), "crash") << "No last word.";
    EXPECT_EQ(
      Judged("[r1] beats=900 last-beat=900 game-over=False\n[r1] VERDICT ended=False crash=False\n"), "incomplete"
    );
  }

  /**
   * Two players whose games had parted already: no build can match both.
   */
  TEST_F(
    ReplayTool,
    ASplitOfTheLiveGameIsNoneOfOurs
  )
  {
    const std::string sims(32, 'a');
    const Checksums split = {{500, {{sims, {"Other"}}, {kSomebodys, {"Somebody"}}}}};
    const std::string log = Differs(sims, kSomebodys, "Somebody") + "\n" + End(1000);
    EXPECT_EQ(Judged(log, split), "pass");
    EXPECT_EQ(Judged(Differs(sims, std::string(32, 'c'), "Other") + "\n" + log, Recorded500()), "desync 500")
      << "The sim is on neither side.";
  }

  TEST_F(
    ReplayTool,
    TheChecksOfAServersViewNeedTheirWord
  )
  {
    const std::string spy =
      "lua spy: 9 keys over 100 view beats, 5 ids (4 in marked fields); 3 keys with no route, {} outside their "
      "audience, 0 renumbered ids sent raw, 0 that did not decode; 2 unmarked ids of other armies; 1 writes of "
      "unrouted keys, 0 fan-out guard flags\n";
    const std::string oracle = "[r1] oracle check: focus -1, 1000 beats, {} entity-beats differ\n";
    const auto said = [](const std::string& words, int bad) {
      return std::vformat(words, std::make_format_args(bad)) + End(1000);
    };
    EXPECT_EQ(Judged(said(oracle, 0), {}, {.oracle = true}), "pass");
    EXPECT_EQ(Judged(said(oracle, 4), {}, {.oracle = true}), "oracle");
    EXPECT_EQ(Judged(End(1000), {}, {.oracle = true}), "oracle") << "No word of it is no pass.";
    EXPECT_EQ(Judged(said(spy, 0), {}, {.spy = true}), "pass");
    EXPECT_EQ(Judged(said(spy, 1), {}, {.spy = true}), "spy");
    EXPECT_EQ(Judged(End(1000), {}, {.spy = true}), "spy");
  }

  // ---- A stretch of a game ----

  /**
   * What matches is no pass, and only a checksum that both sides have counts. The engine drops one that came too late,
   * and says nothing that the program reads.
   */
  TEST_F(
    ReplayTool,
    AStretchThatMatchesIsNoPass
  )
  {
    const Checksums recorded = Recorded500({{450, {{"z", {"Somebody"}}}}, {550, {{"c", {"Other"}}}}});
    const auto judge = [&](const std::string& log, const std::string& sums, std::optional<long long> last) {
      Course course([] {
        return Checksums{};
      });
      for (const std::string_view line : Lines(log)) {
        course.Read(line);
      }
      if (const std::optional<std::string> verdict = course.Verdict({}, false, "0")) {
        return Shown(*verdict, course);
      }
      StretchedGame game{.id = 1, .beats = 1000, .run = folder / "run"};
      Save(game.run / "sims.txt", sums);
      game.span.emplace(490, last, recorded);
      return Shown(Stretch::Verdict(game, course), course);
    };
    EXPECT_EQ(judge(End(505), "500 b\n", 500), "stretch");
    EXPECT_EQ(judge(End(505), "500 a\n", 500), "desync 500");
    EXPECT_EQ(judge(End(505), "450 z\n", 500), "incomplete");
    EXPECT_EQ(judge(End(499), "500 b\n", 500), "incomplete");
    const std::string differs = Differs(std::string(32, 'a'), kSomebodys, "Somebody") + "\n";
    EXPECT_EQ(judge(differs + End(505), "500 b\n", 500), "desync 500");
    EXPECT_EQ(judge(End(1000), "450 z\n", {}), "incomplete");
    EXPECT_EQ(judge(End(1000), "450 z\n500 b\n", {}), "incomplete") << "one that matches hides none that is missing";
    EXPECT_EQ(judge(End(1000), "500 b\n550 d\n", {}), "stretch") << "Other left at beat 500";
  }

  /**
   * B's game differs at beat 1000 and is another one from there on, so at 1050 only A counts.
   */
  TEST_F(
    ReplayTool,
    WhoHasLeftIsNotCompared
  )
  {
    const Checksums recorded = {{1000, {{"a", {"A"}}, {"b", {"B"}}}}, {1050, {{"c", {"A"}}, {"d", {"B"}}}}};
    EXPECT_EQ(Span(1000, 1050, recorded).Compare({{1000, "a"}, {1050, "c"}}), std::nullopt);
    EXPECT_EQ(Span(1000, 1050, recorded).Compare({{1000, "a"}, {1050, "d"}}), 1050);
  }

  /**
   * A run of a stretch from beat 1000 on, whose points may take 10% of a disk with <free> bytes.
   */
  struct Points
  {
    Points(
      const TemporaryFolder& folder,
      std::int64_t free,
      std::size_t games = 1,
      Stretch::Settings settings = {.share = 10},
      std::int64_t others = 0
    )
      : run(folder / "run")
      , points(folder / "points")
    {
      std::string names;
      for (std::size_t n = 0; n < games; ++n) {
        names += "a game\n";
      }
      Save(points / "names.txt", names);
      settings.first = 1000;
      settings.last = 1000;
      settings.points = points;
      stretch = std::make_unique<Stretch>(settings, [free, others, looks = 0LL](const fs::path&) mutable {
        return free - others * looks++;
      });
    }

    /**
     * Begins a game, and returns headless's options.
     */
    Words Begin(
      long long id
    )
    {
      game = {.id = id, .run = run, .scfa = run / "game.scfareplay"};
      notes.clear();
      return stretch->Begin(game, Stream(Beats(1000) + Checksum(0, 'a', 1000)), notes);
    }

    /**
     * What headless is told of the points, or why it saves none.
     */
    std::string Limits(
      long long id
    )
    {
      const Words options = Begin(id);
      const auto at = std::ranges::find(options, "--keyframe-limits");
      return at == options.end() ? Join(notes, "; ") : *(at + 1);
    }

    fs::path run;
    fs::path points;
    std::unique_ptr<Stretch> stretch;
    StretchedGame game;
    Words notes;
  };

  TEST_F(
    ReplayTool,
    PointsTakeTheirShareOfTheDiskAndNoMore
  )
  {
    constexpr std::int64_t kGB = 1'000'000'000;
    constexpr const char* kLittle =
      "no point was saved: it needs 20.0 MB, and of the 10.0 MB that a run may write for its points 10.0 MB are left";
    constexpr const char* kNothing =
      "no point was saved: nothing is left of the 0.0 MB that a run may write for its points";

    Points enough(folder, 10 * kGB, 2);
    EXPECT_EQ(enough.Limits(0), "1000000000:250000000");
    EXPECT_EQ(enough.Limits(1), "1000000000:250000000");
    Points copied(folder, 10 * kGB, 2, {.fetched = 970'000'000, .largest = 10'000'000, .share = 10});
    EXPECT_EQ(copied.Limits(0), "1097000000:31750000");
    EXPECT_EQ(copied.Limits(1), "1097000000:31750000");
    Points forOne(folder, kGB / 4, 2, {.largest = 10'000'000, .share = 10});
    EXPECT_EQ(forOne.Limits(0), "25000000:10000000");
    EXPECT_EQ(
      forOne.Limits(1),
      "no point was saved: it needs 20.0 MB, and of the 25.0 MB that a run may write for its points 5.0 MB are left"
    );
    EXPECT_EQ(
      forOne.stretch->Report(),
      "Saved points: none new (game 1: it needs 20.0 MB, and of the 25.0 MB that a run may write for its points 5.0 MB "
      "are left); this run wrote 20.0 MB for points, and may write 25.0 MB, 10% of the free disk"
    );
    Points little(folder, kGB / 10, 2, {.largest = 10'000'000, .share = 10});
    EXPECT_EQ(little.Limits(0), kLittle);
    EXPECT_EQ(little.Limits(1), kLittle);
    EXPECT_EQ(
      little.stretch->Report(),
      "Saved points: none new (game 0: it needs 20.0 MB, and of the 10.0 MB that a run may write for its points 10.0 "
      "MB "
      "are left; 1 more); this run wrote 0.0 MB for points, and may write 10.0 MB, 10% of the free disk"
    );
    Points half(folder, kGB / 10, 2, {.largest = 10'000'000, .share = 50});
    EXPECT_EQ(half.Limits(0), "50000000:12500000");
    Points none(folder, 10 * kGB, 2, {.share = 0});
    EXPECT_EQ(none.Limits(0), kNothing);
    Points shared(folder, 10 * kGB, 1, {.share = 10}, 1000);
    EXPECT_EQ(shared.Limits(0), "1000000000:499999950") << "Others write on the disk as well.";
  }

  /**
   * headless packs a point while it saves it and stops at its limit by itself. The program keeps one only when headless
   * called it whole.
   */
  TEST_F(
    ReplayTool,
    OnlyAWholePointIsKept
  )
  {
    const std::string kSaid = "[1] keyframe beat 990: 5000 bytes, packed 4 bytes, saved within 1 ms";
    int number = 0;
    std::string report;
    const auto keep = [&](
                        const std::map<std::string, std::string>& files,
                        const std::string& said,
                        std::optional<long long> differs = std::nullopt
                      ) {
      const TemporaryFolder own(std::format("keep{}", ++number));
      Points run(own, 1'000'000'000);
      EXPECT_EQ(run.Limits(1), "100000000:50000000");
      for (const auto& [name, data] : files) {
        Save(run.game.points / PathOf(name), data);
      }
      Stretch::Read(run.game, said);
      Course course([] {
        return Checksums{};
      });
      course.firstDifference = differs;
      run.stretch->End(run.game, course);
      report = run.stretch->Report();
      const Words kept = NamesIn(run.points / "1" / "new");
      return Join(kept, " ") + std::format(" {} ", run.stretch->Used()) + Join(course.notes, "; ");
    };
    EXPECT_EQ(keep({{"a.bin.zst", "1234"}}, kSaid), "990-5000.point.zst 8 ");
    EXPECT_EQ(
      report, "Saved points: 1 new; this run wrote 0.0 MB for points, and may write 100.0 MB, 10% of the free disk"
    );
    const std::string no = "no point was saved: ";
    EXPECT_EQ(keep({{"a.bin.zst.part", "1234"}}, ""), " 4 " + no + "headless ended without a word about it");
    EXPECT_EQ(keep({{"a.bin.zst.part", "1234"}}, kSaid), " 4 " + no + "headless has not finished it");
    EXPECT_EQ(keep({{"a.bin.zst", "123"}}, kSaid), " 3 " + no + "it has 3 bytes and not the 4 that headless said");
    EXPECT_EQ(
      keep({{"a.bin.zst", "1234"}, {"a.bin.header", "1"}}, kSaid),
      " 5 " + no + "in its folder is not one file but a.bin.header a.bin.zst"
    );
    EXPECT_EQ(
      keep({{"a.bin.zst", "1234"}}, "[1] keyframe beat 1000: 5000 bytes, packed 4 bytes, saved within 1 ms"),
      " 4 " + no + "it was saved at beat 1000, not before the stretch"
    );
    EXPECT_EQ(keep({}, ""), " 0 " + no + "headless ended without a word about it");
    EXPECT_EQ(
      keep({}, "[1] KEYFRAME-FAILED beat 990: packed it is larger than 50000000 bytes"),
      " 50000000 " + no + "packed it is larger than 50000000 bytes"
    );
    EXPECT_EQ(
      report,
      "Saved points: none new (game 1: packed it is larger than 50000000 bytes); this run wrote 50.0 MB for points, "
      "and may write 100.0 MB, 10% of the free disk"
    );
    EXPECT_EQ(
      keep({{"a.bin.zst", "1234"}}, kSaid, 989), " 4 " + no + "the game differs from its recording before beat 991"
    );
  }

  TEST_F(
    ReplayTool,
    AGameStartsFromNoDamagedPoint
  )
  {
    const auto packed = [](const std::string& data) {
      const std::unique_ptr<ZSTD_CCtx, std::size_t (*)(ZSTD_CCtx*)> with(ZSTD_createCCtx(), ZSTD_freeCCtx);
      ZSTD_CCtx_setParameter(with.get(), ZSTD_c_checksumFlag, 1); // as headless has it
      std::string file(ZSTD_compressBound(data.size()), '\0');
      file.resize(ZSTD_compress2(with.get(), file.data(), file.size(), data.data(), data.size()));
      return file;
    };
    int number = 0;
    const auto start = [&](const std::string& file, bool blocked = false) {
      const TemporaryFolder own(std::format("start{}", ++number));
      Points run(own, 1'000'000'000);
      fs::create_directories(run.run);
      Save(run.points / "1" / "990-4.point.zst", file);
      if (blocked) { // nothing can be written there, as on a full disk
        Save(run.run / "from.point" / "file", "");
      }
      const Words options = run.Begin(1);
      const bool resumes = std::ranges::contains(options, "--resume-from");
      const std::string left =
        !blocked && fs::exists(run.run / "from.point") ? Load(run.run / "from.point") : "nothing";
      return std::format("{} {} {} {}", run.game.start, resumes, left, Join(run.notes, "; "));
    };
    const std::string damaged =
      "0 false nothing the saved point 990-4.point.zst is damaged, so the game is played from its start";
    const std::string whole = packed("1234");
    EXPECT_EQ(start(whole), "990 true 1234 ");
    EXPECT_EQ(start("!" + whole.substr(1)), damaged);
    EXPECT_EQ(start(whole.substr(0, whole.size() - 1)), damaged);
    EXPECT_EQ(start(packed("12345")), damaged);
    const std::string full = start(whole, true);
    EXPECT_TRUE(
      full.starts_with("0 false nothing ") &&
      full.ends_with("could not be written, so the game is played from its start")
    ) << full;
  }

  /**
   * Whatever a fault of theirs may be: the system stops headless from filling the disk with one file, without a signal
   * that would end it.
   */
  TEST_F(
    ReplayTool,
    TheSystemLimitsTheFilesOfAStretch
  )
  {
    const auto limits = [] {
      const auto said = platform::process::Run(SCFA_TEST_HEADLESS, {"limits"}, std::chrono::seconds(60));
      return said ? said->out : said.error();
    };
#if SCFA_PLATFORM_POSIX
    rlimit before{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &before), 0);
    const Words free = Split(limits(), ' ');
    LimitFiles(folder / "");
    const Words now = Split(limits(), ' ');
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &before), 0);
    (void)std::signal(SIGXFSZ, SIG_DFL);
    ASSERT_TRUE(free.size() == 2 && now.size() == 2);
    EXPECT_EQ(free[1], "deadly");
    EXPECT_EQ(now[1], "ignored");
    EXPECT_LE(std::stoull(now[0]), static_cast<unsigned long long>(fs::space(folder / "").capacity / 2));
#else
    LimitFiles(folder / "");
    EXPECT_EQ(limits(), "no limit of the system");
#endif
  }

  // ---- Damaged recordings ----

  class PreparerWithoutMaps : public Preparer
  {
  public:
    using Preparer::Preparer;
    std::optional<fs::path> MapFolder(
      const std::string&
    ) override
    {
      return std::nullopt;
    }
  };

  constexpr std::string_view kInit = "custom_vault_path = ''\nMountDirectory(SHGetFolderPath('LOCAL_APPDATA') .. "
                                     "'Gas Powered Games/Supreme Commander Forged Alliance', '/preferences')\n";

  std::string ZipWithout(
    const TemporaryFolder& folder
  )
  {
    ZipWriter zip(folder / "nothing.zip");
    zip.Add({.name = "readme.txt"}, "no mod_info.lua", false);
    zip.Finish();
    return Load(folder / "nothing.zip");
  }

  /**
   * A damaged recording says nothing about the game in it. It is fetched again, and one that stays damaged fails the
   * check by its name, as a version of M28AI that is not there does. Only what can never be played is left out.
   */
  TEST_F(
    ReplayTool,
    ADamagedRecordingIsFetchedAgainOrNamed
  )
  {
    const std::string whole = Recording();
    const std::string cut = whole.substr(0, whole.size() - 20);
    const std::string mod = Number(1) + Table(Told("name") + Told("M28AI") + Told("version") + Number(99));
    StandInFaf faf;
    faf.answers = {
      {"1", {whole}},
      {"2", {whole}},
      {"3", {cut}},
      {"4", {Recording(Stream(), "coop")}},
      {"5", {std::nullopt, whole}},
      {"6", {Recording(Stream(Beats(1000), mod))}},
      {"m28ai.v0099.zip", {ZipWithout(folder)}},
    };

    // ---- The cache: an earlier run left recording 2 damaged, and called it unsupported ----
    const fs::path cache = folder / "cache";
    std::string lines;
    for (int id = 1; id <= 6; ++id) {
      lines += std::format("{}\t1000\t2\ta_map\tcached\n", id);
    }
    const fs::path corpus = folder / "corpus.tsv.gz";
    Save(corpus, Gzip(lines));
    Save(cache / "2.fafreplay", cut);
    Save(cache / "index.jsonl", "{\"id\": 2, \"state\": \"unsupported\", \"reason\": \"unreadable: cut\"}\n");
    FillReplays(ReadCorpus(corpus), {.folder = cache, .bucket = 0, .gameVersion = 3841}, faf);
    std::string found;
    for (const auto& [id, entry] : ReadIndexes(cache)) {
      found += std::format("{} {} {}\n", id, entry.String("state"), entry.String("reason"));
    }
    EXPECT_EQ(found, "1 ready \n2 ready \n4 unsupported featured mod coop\n5 ready \n6 ready \n");

    // ---- The plan leaves out only what can never be played ----
    const fs::path planned = folder / "plan.json";
    ASSERT_EQ(
      PlanCommand(
        {"--corpus", TextOf(corpus), "--index", TextOf(cache), "--set", "all", "--jobs", "1", "--out", TextOf(planned)}
      ),
      0
    );
    const JsonNode plan = LoadJson(planned);
    std::vector<Shard::Item> items;
    std::vector<long long> ids;
    for (const JsonNode& shard : Need(plan, "shards").items) {
      for (const JsonNode& one : Need(shard, "replays").items) {
        items.push_back({WholeIn(one, "id"), WholeIn(one, "ticks"), WholeIn(one, "players"), WholeIn(one, "est")});
        ids.push_back(items.back().id);
      }
    }
    std::ranges::sort(ids);
    EXPECT_EQ(ids, (std::vector<long long>{1, 2, 3, 5, 6}));
    ASSERT_EQ(Need(plan, "unsupported").items.size(), 1u);
    EXPECT_EQ(WholeIn(Need(plan, "unsupported").items[0], "id"), 4);

    // ---- The games, of which 1 was damaged on its way into this job ----
    Save(cache / "1.fafreplay", cut);
    Save(folder / "pack/bin/init_ci.lua", kInit);
    PreparerWithoutMaps preparer({folder / "pack", cache, folder / "maps", folder / "m28", folder / "work", 3841}, faf);
    Playing how;
    how.headless = PathOf(SCFA_TEST_HEADLESS);
    how.out = folder / "results";
    how.slots = 2;
    Shard(how, items, preparer, nullptr).Run();

    const auto report = [&] {
      return ReportCommand(
        {"--plan", TextOf(planned), "--results", TextOf(how.out), "--out", TextOf(folder / "report")}
      );
    };
    EXPECT_EQ(report(), 1);
    std::string told;
    const JsonNode json = LoadJson(folder / "report/report.json");
    for (const JsonNode& one : Need(json, "replays").items) {
      told += std::format("{} {}\n", WholeIn(one, "id"), one.String("verdict"));
    }
    EXPECT_EQ(told, "1 pass\n2 pass\n3 error\n4 unsupported\n5 pass\n6 error\n");
    EXPECT_EQ(Written(Need(json, "regressions")), "[3, 6]");

    // ---- The sets: the one that is damaged comes first, and the others are made ready all the same ----
    Save(folder / "sets/replays.tsv", "replay\n3\n6\n1\n");
    EXPECT_FALSE(ReadySets(folder / "sets", folder / "pool", preparer));
    EXPECT_EQ(Join(NamesIn(folder / "pool"), " "), "1.scfareplay");
  }

  /**
   * Windows only begins to end a program when it is told to, and a big one takes a while.
   */
  TEST_F(
    ReplayTool,
    AProgramHasEndedWhenItIsStopped
  )
  {
    for (int n = 0; n < 5; ++n) {
      const fs::path said = folder / std::format("said{}.txt", n);
      auto child = platform::process::Child::Spawn(SCFA_TEST_HEADLESS, {"differs"}, TextOf(folder / ""), TextOf(said));
      ASSERT_TRUE(child) << child.error();
      while ((*child)->Running() && LoadIfThere(said).value_or("").empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      ASSERT_TRUE((*child)->Running());
      (*child)->Stop(std::chrono::milliseconds(0));
      EXPECT_FALSE((*child)->Running());
      EXPECT_TRUE(fs::remove(said));
    }
  }

  /**
   * A game that differs is stopped there. Its last words are read and its folder goes only when it has ended: until
   * then Windows lets nobody delete what it writes.
   */
  TEST_F(
    ReplayTool,
    AGameThatDiffersIsStoppedAndLeavesNothing
  )
  {
    StandInFaf faf;
    Save(folder / "cache/1.fafreplay", Recording());
    Save(folder / "pack/bin/init_ci.lua", kInit);
    PreparerWithoutMaps preparer(
      {folder / "pack", folder / "cache", folder / "maps", folder / "m28", folder / "work", 3841}, faf
    );
    Playing how;
    how.headless = PathOf(SCFA_TEST_HEADLESS);
    how.out = folder / "results";
    how.engineArgs = "differs";
    const auto began = std::chrono::steady_clock::now();
    Shard(how, {{.id = 1, .ticks = 1000, .players = 2, .seconds = 1}}, preparer, nullptr).Run();
    EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(40));
    const auto results = LoadIfThere(folder / "results/results.jsonl");
    ASSERT_TRUE(results);
    EXPECT_NE(results->find("\"verdict\": \"desync\", \"first_beat\": 500"), std::string::npos) << *results;
    EXPECT_TRUE(fs::exists(folder / "results/logs/1.out"));
    EXPECT_EQ(Join(NamesIn(folder / "work/run"), " "), "");
    EXPECT_EQ(Join(NamesIn(folder / "pack/bin"), " "), "init_ci.lua");
  }

  // ---- A game for each who watches ----

  /**
   * How many beats follow the end of a recording depends on the time that the threads take. A beat that is missing
   * before that is a difference like any other.
   */
  TEST_F(
    ReplayTool,
    OnlyTheBeatsBehindTheEndMayBeMissing
  )
  {
    using Different = std::vector<long long>;
    const auto different = [](std::string_view one, std::string_view other) {
      const Different beats = DifferentBeats(BeatsIn(one), BeatsIn(other));
      EXPECT_EQ(beats, DifferentBeats(BeatsIn(other), BeatsIn(one)));
      return beats;
    };
    EXPECT_EQ(different("1 a\n2 b\n3 c\n", "1 a\n2 b\n3 c\n"), Different{});
    EXPECT_EQ(different("1 a\n2 b\n3 c\n", "1 a\n2 b\n"), Different{});
    EXPECT_EQ(different("1 a\n2 b\n3 c\n", "1 a\n3 c\n4 d\n"), Different{2});
    EXPECT_EQ(different("1 a\n2 b\n3 c\n", "1 a\n2 x\n3 x\n"), (Different{2, 3}));

    const std::string_view answers = "1 0 5 2 a\n1 1 5 3 b\n2 0 5 2 a\n2 1 5 3 c\n";
    EXPECT_EQ(BeatsOfArmy(answers, 1), (BeatLines{{1, "5 3 b"}, {2, "5 3 c"}}));
    EXPECT_EQ(BeatsOfArmy(answers, 2), BeatLines{});
  }

  TEST_F(
    ReplayTool,
    WhatDiffersInAPacketIsNamed
  )
  {
    const BeatLines sent = BeatsIn("7 1 0 0 0 1 0 a b c d e f g\n8 1 0 0 0 1 0 a b c d e f g\n");
    const BeatLines own = BeatsIn("7 1 0 0 0 2 0 a b c d x f g\n8 1 0 0 0 1 0 a b c d x f h\n");
    EXPECT_EQ(Join(PartsThatDiffer(sent, own, {7, 8}), ", "), "deletes on 2, armies on 1");
    const std::string_view theirs = "6 c 1 a\n7 c 0010000a a\n7 u 6 a\n7 d 9 a\n";
    const std::string_view its = "6 c 1 b\n7 c 0010000a b\n7 u 6 a\n7 x 9 a\n";
    EXPECT_EQ(
      Join(RecordsThatDiffer(theirs, its, {7}, 9), "; "),
      "changed: beat 7, create 0010000a; missing: beat 7, erase 9; too many: beat 7, delete 9"
    );
    EXPECT_EQ(Join(RecordsThatDiffer(theirs, its, {7}, 1), "; "), "changed: beat 7, create 0010000a; and 2 more");
  }

  /**
   * The words of the command, for a game that is the same whoever watches, one that is not, and one that dies.
   */
  TEST_F(
    ReplayTool,
    AGameThatDependsOnWhoWatchesIsFound
  )
  {
    StandInFaf faf;
    Save(folder / "cache/1.fafreplay", Recording());
    Save(folder / "pack/bin/init_ci.lua", kInit);
    PreparerWithoutMaps preparer(
      {folder / "pack", folder / "cache", folder / "maps", folder / "m28", folder / "work", 3841}, faf
    );
    const auto play = [&](Viewing::Compare compare, const char* args, long long records = 0) {
      Viewing how;
      how.headless = PathOf(SCFA_TEST_HEADLESS);
      how.out = folder / "views";
      how.compare = compare;
      how.records = records;
      how.slots = 2;
      how.engineArgs = args;
      testing::internal::CaptureStdout();
      const bool same = PlayViews(how, {1}, preparer);
      const std::string said = testing::internal::GetCapturedStdout();
      EXPECT_EQ(same, said.contains("1 of 1 replays are the same whoever watches")) << said;
      EXPECT_EQ(Join(NamesIn(folder / "views"), " "), same ? "" : "1");
      EXPECT_EQ(Join(NamesIn(folder / "work/run"), " "), "");
      return said;
    };
    using enum Viewing::Compare;
    const std::string kSame = "1: the same for each of 2 armies, on 10 beats\n";
    EXPECT_PRED_FORMAT2(testing::IsSubstring, kSame, play(Checksums, ""));
    EXPECT_PRED_FORMAT2(testing::IsSubstring, kSame, play(Packets, ""));
    EXPECT_PRED_FORMAT2(testing::IsSubstring, "\n  army 1: other checksums on beat 7\n", play(Checksums, "leaks"));
    EXPECT_PRED_FORMAT2(
      testing::IsSubstring,
      "\n  army 1: other packets on beat 8 (deletes on 1)\n    missing: beat 8, delete 0010000b\n",
      play(Packets, "forgets", 1)
    );
    EXPECT_PRED_FORMAT2(
      testing::IsSubstring,
      "  army 0: not compared, as the game for nobody failed: it ended with 3 at beat -1\n",
      play(Checksums, "dies")
    );
    EXPECT_PRED_FORMAT2(testing::IsSubstring, "a server would show it something else", play(Answers, "blind"))
      << "wrong in the same way in each game";
    EXPECT_PRED_FORMAT2(testing::IsSubstring, "army 0: not compared, as a game wrote no answers\n", play(Answers, ""))
      << "a build without the server's part";
  }

  // ---- Recordings ----

  TEST_F(
    ReplayTool,
    ARecordingIsReadAndCut
  )
  {
    using std::string_literals::operator""s;
    const std::string messages =
      Beats(499) + Checksum(0, 'a', 450) + Beats(1) + Checksum(0, 'b', 500) + Checksum(1, 'c', 500) + Beats(500);
    const std::string stream = Stream(messages, "", Told("Divisions") + "\3\1"s + Told("UnitCap") + Told("1000"));
    const Head head = ReadHead(stream);
    EXPECT_EQ(head.version, "Supreme Commander v1.50.3841");
    EXPECT_EQ(head.map, "a_map");
    EXPECT_TRUE(head.matchmaker);
    EXPECT_EQ(Written(head.game), "{\"unit_cap\": 1000, \"map_size\": null, \"armies\": 2, \"ai_armies\": 0}");
    EXPECT_EQ(BeatsOf(stream), 1000);
    const Checksums all = ChecksumsOf(stream);
    ASSERT_EQ(all.size(), 2u);
    const Checksums::mapped_type at500 = {{std::string(32, 'b'), {"Somebody"}}, {std::string(32, 'c'), {"Other"}}};
    EXPECT_EQ(all.at(500), at500);
    EXPECT_EQ(BeatsOf(CutAt(stream, 500)), 500);
    EXPECT_EQ(ChecksumsOf(CutAt(stream, 500)).size(), 1u) << "The checksums of beat 500 come behind it.";
    EXPECT_THROW((void)CutAt(stream, 1001), Failure);
    EXPECT_THROW((void)BeatsOf(stream.substr(0, stream.size() - 1)), Failure);
  }

  TEST_F(
    ReplayTool,
    ARecordingIsUnpackedForTheOriginalGame
  )
  {
    const std::string stream = Stream();
    EXPECT_EQ(StreamOf(Recording()), stream);
    EXPECT_EQ(StreamOf(stream), stream);
    EXPECT_THROW((void)StreamOf("{\"title\": \"no recording\"}\nxx"), Failure);

    const std::string packed = TextOf(folder / "game.fafreplay");
    const std::string out = TextOf(folder / "game.scfareplay");
    Save(PathOf(packed), Recording());
    EXPECT_EQ(UnpackCommand({"--replay", packed, "--out", out}), 0);
    EXPECT_EQ(Load(PathOf(out)), stream);
    EXPECT_EQ(
      UnpackCommand(
        {"--replay", packed, "--out", out, "--as-version", "3835", "--map-from", "A_Map", "--map-to", "B_Map"}
      ),
      0
    );
    const std::string changed = Load(PathOf(out));
    EXPECT_EQ(changed.size(), stream.size());
    EXPECT_EQ(ReadHead(changed).version, "Supreme Commander v1.50.3835");
    EXPECT_EQ(ReadHead(changed).map, "b_map");
    EXPECT_EQ(BeatsOf(changed), 1000);

    // What would move the bytes behind it is refused, and leaves the file as it was.
    const auto refused = [&](const Words& more) {
      Words words = {"--replay", packed, "--out", out};
      words.insert(words.end(), more.begin(), more.end());
      EXPECT_THROW((void)UnpackCommand(words), Failure);
      EXPECT_EQ(Load(PathOf(out)), changed);
    };
    refused({"--as-version", "384"});
    refused({"--as-version", "38x1"});
    refused({"--map-from", "A_Map", "--map-to", "LongerMap"});
    refused({"--map-from", "C_Map", "--map-to", "B_Map"}); // it names no such map
    refused({"--map-from", "A_Map"});
  }

  /**
   * Any lobby can write any value into a recording: an odd one is none, and stops nobody from reading the rest.
   */
  TEST_F(
    ReplayTool,
    ALobbysOddOptionsAreNone
  )
  {
    using std::string_literals::operator""s;
    const auto cap = [](const std::string& value) {
      return Written(*ReadHead(Stream(Beats(10), "", Told("UnitCap") + value)).game.Get("unit_cap"));
    };
    EXPECT_EQ(cap(Told("1000")), "1000");
    EXPECT_EQ(cap(Number(1500)), "1500");
    const std::vector<std::string> odd = {
      Table(""), "\3\1"s, "\2"s, Told("abc"), Told("inf"), Told("nan"), Number(std::numeric_limits<float>::infinity())
    };
    for (const std::string& value : odd) {
      EXPECT_EQ(cap(value), "null");
    }
  }

  /**
   * The list for training a computer player: what the lobby said of each player, without civilians and names.
   */
  TEST_F(
    ReplayTool,
    TheListOfGamesNamesNobody
  )
  {
    using std::string_literals::operator""s;
    const auto player = [](const std::string& name, const std::string& more) {
      return Sized(Table(Told("PlayerName") + Told(name) + more));
    };
    const std::string stream =
      "Supreme Commander v1.50.3841\0\r\n\0Replay v1.9\r\n/maps/A_Map/a_map.scmap\0\r\n\x1a\0"s + Sized(Table("")) +
      Sized(Table("")) + "\1Somebody\0"s + Low(0) + "\0\3"s +
      player(
        "Somebody",
        Told("Human") + "\3\1"s + Told("Team") + Number(2) + Told("Faction") + Number(1) + Told("StartSpot") +
          Number(3) + Told("MEAN") + Number(1234.567F) + Told("DEV") + Number(80) + Told("PL") + Number(994.567F) +
          Told("NG") + Number(12)
      ) +
      "\0\xff"s + player("civilian", Told("Civilian") + "\3\1"s) + "\xff"s +
      player("AI", Told("Human") + "\3\0"s + Told("Team") + Told("none")) + "\xff"s + Low(7) + Beats(900) + Beats(30);
    Save(folder / "games" / "12.fafreplay", Recording(stream));
    Save(folder / "games" / "3.scfareplay", stream);
    Save(folder / "games" / "4.scfareplay", stream.substr(0, 100)); // cut off
    Save(folder / "games" / "own.scfareplay", stream);              // no game of FAF
    Save(folder / "obs" / "3_0.jsonl.gz", "");

    const std::string out = TextOf(folder / "list.jsonl");
    const std::string games = TextOf(folder / "games");
    EXPECT_EQ(ManifestCommand({"--replays", games, "--out", out}), 0);
    const std::string of =
      ", \"map\": \"/maps/A_Map/a_map.scmap\", \"beats\": 930, \"armies\": [{\"army\": 0, \"team\": 2.0, "
      "\"faction\": 1.0, \"start\": 3.0, \"mean\": 1234.57, \"dev\": 80.0, \"rating\": 994.57, \"games\": 12.0, "
      "\"human\": true}, {\"army\": 2, \"team\": null, \"faction\": null, \"start\": null, \"mean\": null, "
      "\"dev\": null, \"rating\": null, \"games\": null, \"human\": false}]}\n";
    EXPECT_EQ(Load(PathOf(out)), "{\"id\": 12" + of + "{\"id\": 3" + of);
    EXPECT_EQ(ManifestCommand({"--replays", games, "--out", out, "--obs", TextOf(folder / "obs")}), 0);
    EXPECT_EQ(Load(PathOf(out)), "{\"id\": 3" + of);
    EXPECT_THROW((void)ManifestCommand({"--replays", TextOf(folder / "nowhere"), "--out", out}), Failure);
  }

  /**
   * The recording of the sim-speed probe has no commands: the script of its map orders everything, by the options.
   */
  TEST_F(
    ReplayTool,
    TheProbeIsMadeForHeadless
  )
  {
    Save(folder / "stock" / "scmp_028.scmap", "map");
    Save(folder / "stock" / "SCMP_028_save.lua", "save");
    const fs::path recording = PathOf(TextOf(folder / "probe.scfareplay"));
    const fs::path map = folder / "vault/maps/simprobe";
    MakeProbe(recording, folder / "vault", folder / "stock");
    EXPECT_EQ(Load(map / "scfa_probe.scmap"), "map");
    EXPECT_EQ(Load(map / "scfa_probe_save.lua"), "save");
    EXPECT_TRUE(fs::exists(map / "scfa_probe_script.lua"));
    EXPECT_TRUE(fs::exists(map / "scfa_probe_scenario.lua"));

    const std::string stream = Load(recording);
    const Head head = ReadHead(stream);
    EXPECT_EQ(head.scenario, "/maps/scmp_028/scmp_028.scmap");
    EXPECT_EQ(WholeIn(head.game, "armies"), 2);
    EXPECT_EQ(WholeIn(head.game, "ai_armies"), 0);
    EXPECT_NE(stream.find(Told("ScenarioFile") + Told("/maps/simprobe/scfa_probe_scenario.lua")), std::string::npos);
    EXPECT_NE(stream.find(Told("ProbeSteps") + Told("500,1500,3000,5000,8000")), std::string::npos);
    // Start 5, a baseline of 80 + 2; for each step a tick for each 500 new units, 2, 30, 80 and 2; 40 to spare.
    EXPECT_EQ(BeatsOf(stream), 5 + 82 + (1 + 2 + 3 + 4 + 6) + 5 * (2 + 30 + 80 + 2) + 40);
    EXPECT_THROW(MakeProbe(recording, folder / "vault", folder / "vault"), Failure); // no such map there
  }

  // ---- Plans and reports ----

  /**
   * The sets that are drawn stay the same ones: a failure that is new then means a change of the engine.
   */
  TEST_F(
    ReplayTool,
    ASeedDrawsTheReplaysThatItAlwaysDrew
  )
  {
    std::vector<long long> ids = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    Shuffle(ids, 1);
    EXPECT_EQ(ids, (std::vector<long long>{6, 8, 9, 7, 5, 3, 0, 4, 1, 2}));
    ids = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    Shuffle(ids, 123'456'789'012);
    EXPECT_EQ(ids, (std::vector<long long>{2, 8, 5, 7, 9, 3, 1, 4, 0, 6}));
  }

  TEST_F(
    ReplayTool,
    ABinHoldsWhatItsJobHasTimeFor
  )
  {
    std::vector<Planned> replays;
    for (const long long seconds : {10, 60, 50, 30, 40}) {
      replays.push_back({.game = {.id = seconds}, .m28 = {}, .indexed = true, .seconds = seconds});
    }
    std::vector<Bin> bins = Pack(replays, 100, 7);
    const auto shown = [&] {
      std::string text;
      for (const Bin& bin : bins) {
        text += std::format("{}:", bin.seconds);
        for (const Planned& one : bin.replays) {
          text += std::format(" {}", one.seconds);
        }
        text += '\n';
      }
      return text;
    };
    EXPECT_EQ(shown(), "100: 60 40\n90: 50 30 10\n");
    Spread(bins, 5, 2);
    EXPECT_TRUE(
      std::ranges::all_of(bins, [](const Bin& bin) {
      return bin.replays.size() <= 2;
    })
    ) << shown();
  }

  TEST_F(
    ReplayTool,
    AFailureThatIsExpectedDoesNotCount
  )
  {
    const auto result = [](long long id, const char* verdict) {
      return Object({{"id", Whole(id)}, {"verdict", scfa::online::JsonString(verdict)}});
    };
    const JsonNode plan = *scfa::online::ParseJson(
      R"({"settings": {"which": "core", "game_version": "3841"}, "unsupported": [], "not_scheduled": [], "shards": )"
      R"([{"shard": 0, "replays": [{"id": 1}, {"id": 2}, {"id": 3}, {"id": 4}]}]})"
    );
    const JsonNode expected = *scfa::online::ParseJson(
      R"({"2": {"verdict": "desync", "beat": "any", "note": "known"}, )"
      R"("3": {"verdict": "desync", "beat": 50, "note": "known"}})"
    );
    const Report report =
      Judge(plan, {result(1, "desync"), result(1, "pass"), result(2, "desync"), result(3, "crash")}, expected, "Title");
    EXPECT_EQ(report.regressions, (std::vector<long long>{3, 4}))
      << "Another verdict than the expected one, and a replay of which nobody heard:\n"
      << report.text;
  }

  /**
   * The list named only the game once, and any later desync of it passed.
   */
  TEST_F(
    ReplayTool,
    AKnownDesyncHidesNoOther
  )
  {
    const JsonNode plan = *scfa::online::ParseJson(
      R"({"settings": {"which": "core"}, "unsupported": [], "not_scheduled": [], "shards": []})"
    );
    const auto judge = [&](const std::string& entry, const std::string& result) {
      const std::string listed = "{\"1\": {\"verdict\": \"desync\"" + entry + "}}";
      return Judge(
        plan, {*scfa::online::ParseJson(R"({"id": 1, )" + result + "}")}, *scfa::online::ParseJson(listed), "Title"
      );
    };
    const std::string at500 = R"("verdict": "desync", "first_beat": 500, "notes": ["seen"])";
    EXPECT_TRUE(judge(R"(, "beat": 500)", at500).regressions.empty());
    EXPECT_TRUE(judge(R"(, "beat": "any")", at500).regressions.empty());
    const Report other = judge(R"(, "beat": 39100)", at500);
    EXPECT_EQ(other.regressions, std::vector<long long>{1});
    EXPECT_TRUE(other.text.contains("the known desync is at beat 39100, this one at 500; seen")) << other.text;
    EXPECT_EQ(judge(R"(, "beat": 0)", R"("verdict": "desync")").regressions, std::vector<long long>{1});
    for (const char* const wrong :
         {"", R"(, "beat": -1)", R"(, "beat": "50")", R"(, "beat": true)", R"(, "beat": 1.5)"}) {
      EXPECT_THROW((void)judge(wrong, at500), Failure) << wrong;
    }
    for (const char* const version : {"3835", "3840", "3841"}) {
      const fs::path list = fs::path(SCFA_SOURCE_DIR) / "tools/parity-data/expected" / (std::string(version) + ".json");
      EXPECT_NO_THROW((void)Judge(plan, {}, LoadJson(list), "Title")) << version;
    }
  }

  // ---- The report of a timed run ----

  std::string Timed(
    long long id,
    const char* verdict,
    double beat,
    const char* map = "a_map"
  )
  {
    return Written(Object(
             {{"id", Whole(id)},
              {"verdict", scfa::online::JsonString(verdict)},
              {"players", Whole(2)},
              {"map", scfa::online::JsonString(map)},
              {"perf",
               Object(
                 {{"beats", Whole(1000)},
                  {"sim_s", Real(beat * 10)},
                  {"p50_ms", Real(beat)},
                  {"cpu", scfa::online::JsonString("A processor")}}
               )}}
           )) +
      "\n";
  }

  /**
   * Only what was played to its end counts, and a change is the one of the replays that both runs timed.
   */
  TEST_F(
    ReplayTool,
    ATimedRunIsComparedReplayByReplay
  )
  {
    Save(folder / "run/results-0/results.jsonl", Timed(1, "pass", 2) + Timed(2, "desync", 900));
    Save(folder / "run/results-1/results.jsonl", Timed(3, "pass", 4, "a, \"map\" <b>") + Timed(4, "pass", 70));
    Save(folder / "before/results.jsonl", Timed(1, "pass", 4) + Timed(2, "pass", 1) + Timed(3, "pass", 5));
    const auto report = [&](const Words& more) {
      Words words = {"--results", TextOf(folder / "run"), "--out", TextOf(folder / "report"), "--label", "mine"};
      words.append_range(more);
      return PerfReportCommand(words);
    };
    ASSERT_EQ(report({}), 0);
    EXPECT_NE(
      Load(folder / "report/perf.md").find("| median beat (ms) (median of replays) | 4.00 |\n"), std::string::npos
    );
    ASSERT_EQ(report({"--base", TextOf(folder / "before")}), 0);
    const std::string text = Load(folder / "report/perf.md");
    EXPECT_NE(
      text.find(
        "| median beat (ms) (median of replays) | 3.00 | 4.50 | -35.0 % (2 replays, median of ratios) |\n"
        "| p99 beat (ms) (median of replays) | - | - | - |\n"
      ),
      std::string::npos
    ) << text;
    EXPECT_NE(text.find("\nRunner CPUs: A processor (3)\n"), std::string::npos) << text;

    const std::string table = Load(folder / "report/perf.csv");
    EXPECT_NE(table.find("\r\n3,2,\"a, \"\"map\"\" <b>\",,pass,,100.0,40.0,2.5,1000,,4.0,,"), std::string::npos)
      << table;
    const std::string page = Load(folder / "report/perf.html");
    EXPECT_NE(
      page.find("<title>3: 4.00 ms (2 players, a, &quot;map&quot; &lt;b&gt;), base 5.00 (-20.0 %)<"), std::string::npos
    );
    EXPECT_EQ(LoadJson(folder / "report/perf.json").items.size(), 3u);

    Save(folder / "nothing/results.jsonl", Timed(1, "crash", 2));
    EXPECT_EQ(PerfReportCommand({"--results", TextOf(folder / "nothing"), "--out", TextOf(folder / "report")}), 0)
      << "A run of which nothing was timed says so, and does not fail.";
  }

  // ---- The charts ----

  TEST_F(
    ReplayTool,
    TheChartsShowEachReplayOfARunOnce
  )
  {
    // Ten of each number of players and of each length, of which the first two did not pass.
    std::vector<JsonNode> replays;
    const auto add = [&](const char* verdict, long long players, long long minutes) {
      replays.push_back(Object(
        {{"verdict", scfa::online::JsonString(verdict)},
         {"players", Whole(players)},
         {"length", minutes == 0 ? JsonNode{} : Whole(minutes * 600)}}
      ));
    };
    constexpr std::array<std::pair<int, int>, 7> kGroups = {
      {{2, 9}, {3, 10}, {4, 20}, {7, 44}, {8, 45}, {11, 60}, {12, 90}}
    };
    for (const auto& [players, minutes] : kGroups) {
      add("desync", players, minutes);
      add("timeout", players, minutes);
      for (int n = 0; n < 8; ++n) {
        add("pass", players, minutes);
      }
    }
    add("expected-desync", 2, 0);
    add("error", 2, 0);
    replays.push_back(Object(
      {{"verdict", scfa::online::JsonString("error")}, {"why", scfa::online::JsonString("no result from shard 3")}}
    ));
    add("unsupported", 2, 9);
    Save(folder / "report.json", Written(Object({{"replays", scfa::online::JsonArray(replays)}})));

    const auto draw = [&](int causes) {
      Save(
        folder / "causes.json",
        std::format(
          R"({{"run": "1", "commit": "abc", "build": "x64", "dates": "today", "causes_as_of": "now", "desync_causes": )"
          R"([{{"label": "Maps & more", "count": 5, "color": "blue"}}, {{"label": "Ours", "count": {}, "color": "aqua"}}]}})",
          causes - 5
        )
      );
      return ChartsCommand(
        {"--report",
         TextOf(folder / "report.json"),
         "--data",
         TextOf(folder / "causes.json"),
         "--out",
         TextOf(folder / "charts")}
      );
    };
    EXPECT_THROW((void)draw(7), Failure) << "The causes don't add up to the desyncs.";
    EXPECT_TRUE(NamesIn(folder / "charts").empty());
    ASSERT_EQ(draw(8), 0);
    EXPECT_EQ(
      Join(NamesIn(folder / "charts"), " "),
      "parity-breakdown-dark.svg parity-breakdown-light.svg parity-overview-dark.svg parity-overview-light.svg"
    );
    const std::string overview = Load(folder / "charts/parity-overview-light.svg");
    for (const char* const part :
         {"<title>56 of 72 vault replays match every recorded checksum (77.78 %)</title>",
          ">Maps &amp; more: 5</text>",
          ">8 with a differing checksum (11.11 %)</text>",
          ">CI runner: 7 timeouts, 0 map extraction crashes, 1 maps not on FAF's server</text>"}) {
      EXPECT_NE(overview.find(part), std::string::npos) << part << '\n' << overview;
    }
    const std::string breakdown = Load(folder / "charts/parity-breakdown-dark.svg");
    for (const char* const part :
         {"2 players: 27.3 % of 11; 3 players: 20.0 % of 10; ",
          "Under 10 min: 20.0 % of 10; 10\xe2\x80\x93"
          "20 min: 20.0 % of 10; ",
          "90 min or more: 20.0 % of 10</desc>",
          "also leave out 1 with no recorded length.</text>"}) {
      EXPECT_NE(breakdown.find(part), std::string::npos) << part << '\n' << breakdown;
    }
  }

  // ---- The corpus ----

  /**
   * Answers in FAF's place, and keeps what it was asked.
   */
  class StandInApi : public Api
  {
  public:
    explicit StandInApi(
      const fs::path& tokens
    )
      : Api(tokens, 0)
    {}

    std::deque<Answer> answers;
    std::vector<Request> asked;

  protected:
    Answer Send(
      const Request& request
    ) override
    {
      asked.push_back(request);
      if (answers.empty()) {
        return {500, "nobody expected this"};
      }
      const Answer answer = answers.front();
      answers.pop_front();
      return answer;
    }
  };

  TEST_F(
    ReplayTool,
    ASignInWaitsForItsCodeAndIsKept
  )
  {
    const fs::path tokens = folder / "keys/tokens.json";
    StandInApi api(tokens);
    api.answers = {
      {200,
       R"({"verification_uri": "https://a", "user_code": "AB", "device_code": "a+b", "expires_in": 60, "interval": 0})"},
      {400, R"({"error": "authorization_pending"})"},
      {200, R"({"access_token": "one", "refresh_token": "two", "expires_in": 100})"},
    };
    api.SignIn();
    ASSERT_EQ(api.asked.size(), 3u);
    EXPECT_NE(api.asked[2].form->find("device_code=a%2Bb&"), std::string::npos) << *api.asked[2].form;
    const JsonNode kept = LoadJson(tokens);
    EXPECT_EQ(kept.String("access_token") + kept.String("refresh_token"), "onetwo");
    EXPECT_GT(WholeIn(kept, "expires_at"), 1'700'000'000);
    EXPECT_EQ(Join(NamesIn(folder / "keys"), " "), "tokens.json");
#if SCFA_PLATFORM_POSIX
    EXPECT_EQ(fs::status(tokens).permissions(), fs::perms::owner_read | fs::perms::owner_write);
#endif

    api.answers = {
      {200,
       R"({"verification_uri": "https://a", "user_code": "AB", "device_code": "c", "expires_in": 60, "interval": 0})"},
      {403, R"({"error": "access_denied"})"},
    };
    EXPECT_THROW(api.SignIn(), Failure);
    EXPECT_EQ(LoadJson(tokens).String("access_token"), "one") << "One that is refused leaves the keys that there are.";
  }

  /**
   * A key lasts an hour, and an export asks for longer than that.
   */
  TEST_F(
    ReplayTool,
    AnExportRenewsItsKeyAndABuildListsWhatCanBePlayed
  )
  {
    const fs::path tokens = folder / "tokens.json";
    Save(tokens, R"({"access_token": "old", "refresh_token": "again"})");
    const auto game = [](long long id, int players, int map) {
      std::string all;
      for (int n = 0; n < players; ++n) {
        all += std::format(R"({}{{"id": "{}"}})", n == 0 ? "" : ", ", n);
      }
      return std::format(
        R"({{"id": "{}", "attributes": {{"replayTicks": 5000, "validity": "VALID"}}, "relationships": )"
        R"({{"playerStats": {{"data": [{}]}}, "mapVersion": {{"data": {}}}}}}})",
        id,
        all,
        map == 0 ? "null" : std::format(R"({{"id": "{}"}})", map)
      );
    };
    const auto page = [](int pages, const std::string& games) {
      return Api::Answer{
        200, std::format(R"({{"data": [{}], "meta": {{"page": {{"totalPages": {}}}}}}})", games, pages)
      };
    };
    const long long core = CoreSet().front();
    StandInApi api(tokens);
    api.answers = {
      page(2, game(9, 2, 1) + ", " + game(8, 4, 2) + ", " + game(7, 1, 2)),
      {401, "{}"},
      {200, R"({"access_token": "new", "refresh_token": "later", "expires_in": 3600})"},
      page(
        2, game(6, 2, 3) + ", " + game(5, 2, 0) + ", " + game(4, 8, 4) + ", " + game(3, 2, 2) + ", " + game(core, 1, 2)
      ),
      {200,
       R"({"data": [{"id": "1", "attributes": {"folderName": "SCMP_001"}}, {"id": "2", "attributes": {"folderName": )"
       R"("Often.v0001"}}, {"id": "3", "attributes": {"folderName": "neroxis_map_generator_1"}}, {"id": "4", )"
       R"("attributes": {"folderName": "Once.v0001"}}]})"},
    };
    ExportGames(api, 3, core, folder / "export");
    ASSERT_EQ(api.asked.size(), 5u);
    EXPECT_NE(
      api.asked[0].url.find("/game?filter=id=ge=3;id=le=26902315;featuredMod.technicalName==faf;"), std::string::npos
    ) << api.asked[0].url;
    EXPECT_NE(api.asked[0].url.find("&page%5Bsize%5D=100&page%5Bnumber%5D=1&"), std::string::npos) << api.asked[0].url;
    EXPECT_NE(api.asked[2].form->find("&refresh_token=again"), std::string::npos);
    EXPECT_EQ(api.asked[3].url, api.asked[1].url) << "The page that was refused is asked for again.";
    EXPECT_EQ(api.asked[3].headers.front(), "Authorization: Bearer new");
    EXPECT_NE(api.asked[4].url.find("filter=id=in=(1,2,3,4)&"), std::string::npos) << api.asked[4].url;
    EXPECT_EQ(LoadJson(tokens).String("refresh_token"), "later");
    EXPECT_TRUE(
      Load(folder / "export/games.jsonl")
        .starts_with("{\"id\": 9, \"ticks\": 5000, \"validity\": \"VALID\", \"players\": 2, \"mapVersion\": 1}\n")
    );

    Save(folder / "maps/scmp_001/scmp_001.scmap", "");
    const fs::path corpus = folder / "corpus.tsv.gz";
    const Words words = {
      "build",
      "--export",
      TextOf(folder / "export"),
      "--retail-maps",
      TextOf(folder / "maps"),
      "--top-maps",
      "1",
      "--out",
      TextOf(corpus)
    };
    ASSERT_EQ(CorpusCommand(words), 0);
    EXPECT_EQ(
      Gunzip(Load(corpus)),
      std::format(
        "# id\tticks\tplayers\tmap\tmap_kind\n3\t5000\t2\toften.v0001\tcached\n4\t5000\t8\tonce.v0001\tdownload\n"
        "8\t5000\t4\toften.v0001\tcached\n9\t5000\t2\tscmp_001\tretail\n{}\t5000\t1\toften.v0001\tcached\n",
        core
      )
    );
    EXPECT_EQ(ReadCorpus(corpus).size(), 5u);
  }

  // ---- The rest ----

  TEST_F(
    ReplayTool,
    OptionsForTheEngineAreSplitAsAShellDoes
  )
  {
    EXPECT_EQ(ShellWords("/a  'b c' \"d \\\" e\" f\\ g ''"), (Words{"/a", "b c", "d \" e", "f g", ""}));
    EXPECT_THROW((void)ShellWords("/a 'b"), Failure);
  }

  TEST_F(
    ReplayTool,
    NoNameInAZipLeadsOutOfItsFolder
  )
  {
    ZipWriter zip(folder / "out.zip");
    zip.Add({.name = "../outside.txt"}, "x", true);
    zip.Finish();
    EXPECT_THROW(Unzip(folder / "out.zip", folder / "in"), Failure);
    EXPECT_FALSE(fs::exists(folder / "outside.txt"));
  }

  TEST_F(
    ReplayTool,
    APlaceOfAPatternTakesWhatItNames
  )
  {
    const auto found = Match("[r1] beats=12 last-beat=-3 game-over=True", "] beats=%d last-beat=%d game-over=%w");
    ASSERT_TRUE(found);
    EXPECT_EQ(Join(Words(found->begin(), found->end()), " "), "12 -3 True");
    EXPECT_FALSE(Match("beat x", "beat %d"));
    EXPECT_EQ(WholeOf("28139736"), 28139736);
    EXPECT_THROW((void)WholeOf("12a"), Failure);
  }
} // namespace
