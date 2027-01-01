// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "Commands.h"
#include "Options.h"
#include "Shard.h"

#include <algorithm>
#include <array>
#include <format>
#include <thread>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kAbout =
      R"(Plays one shard of a plan with headless and writes a result for each replay.

Whenever a slot is free it starts the longest replay left that still ends before --minutes are up, by the plan's estimate
and by how much longer the replays before it took. What no longer fits is not-run, so that the job ends in its time. A
replay, map or version of M28AI that the caches lack is fetched from FAF.

The verdicts: pass; desync, with the first beat that differs; incomplete, the game ended before its recording; crash;
unsupported, it needs a sim mod or another version of the game; error, it could not be got ready; not-run. A difference
that the live players already had among themselves is theirs and no desync, when the sim is on one of the sides.

--oracle-check plays unfocused and compares, each beat and for every army, what a game server would let it see with what
the sim publishes: a difference, or no word about it, is the verdict oracle. --spy-check decodes what every player would
be sent and compares it with who may see it: what somebody else should not see is the verdict spy.

--stretch FROM:TO looks at these beats alone: a search and no proof, so its results go to stretch.jsonl, and one that
matches is called stretch. It starts from the newest saved point of --points before FROM and saves one there.

Writes results.jsonl, and for each replay that did not pass its output and its log. Every 30 seconds it says how far the
job and each game are.)";

    constexpr auto kWord = Option::Takes::Word;
    constexpr auto kAlone = Option::Takes::Nothing;
    constexpr std::array kOptions = {
      Option{"--plan", kWord, true, "the run's plan"},
      Option{"--shard", kWord, true, "the number of the shard"},
      Option{"--headless", kWord, true, "the program that plays"},
      Option{"--pack", kWord, true, "the game's files (bin/init_ci.lua, gamedata, fa)"},
      Option{"--replays", kWord, true, "the cached recordings"},
      Option{"--maps", kWord, true, "the cached maps"},
      Option{"--m28", kWord, true, "the cached versions of M28AI"},
      Option{"--work", kWord, true, "a folder for the replays that play, and for what is fetched"},
      Option{"--out", kWord, true, "the folder for the results"},
      Option{"--minutes", kWord, false, "how long the job plays; 300"},
      Option{"--slots", kWord, false, "how many play at once; without it one for each processor"},
      Option{"--simworkers", kWord, false, "threads that help the sim; 1"},
      Option{
        "--engine-args",
        kWord,
        false,
        "more switches for each replay (docs/reference/SWITCHES.md); {id} is its id"
      },
      Option{"--game-version", kWord, false, "3841"},
      Option{"--oracle-check", kAlone, false, "also look at what each army is let see"},
      Option{"--spy-check", kAlone, false, "also look at what each player is sent"},
      Option{"--stretch", kWord, false, "FROM:TO, only these beats; TO may be end"},
      Option{"--points", kWord, false, "with --stretch: the folder of the saved points"},
      Option{"--points-fetched", kWord, false, "with --stretch: the bytes that were written to bring them"},
      Option{"--points-largest", kWord, false, "with --stretch: the size of the largest one known"},
      Option{"--points-share", kWord, false, "with --stretch: percent of the free disk that they may take"},
      Option{
        "--name-points",
        kAlone,
        false,
        "with --stretch: play nothing, write names.txt: each replay and its digest"
      },
      Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
      Option{"--perf", kAlone, false, "one replay at a time, timed; on Linux"},
      Option{"--load-trace", kAlone, false, "with --perf: also each game's series, for tools/simspeed"},
    };

    /**
     * Refuses options that don't go together.
     */
    void Compare(
      const Options& options
    )
    {
      const bool stretch = options.Has("--stretch");
      const bool perf = options.Has("--perf");
      const bool checks = options.Has("--oracle-check") || options.Has("--spy-check");
      if (stretch != options.Has("--points") || (options.Has("--name-points") && !stretch)) {
        throw Failure("--stretch and --points go together, and --name-points with them");
      }
      if (stretch && !options.Has("--points-share") && !options.Has("--name-points")) {
        throw Failure("--stretch needs --points-share");
      }
      if (stretch && (perf || checks)) {
        throw Failure("--stretch compares checksums only: not with --perf, --oracle-check or --spy-check");
      }
      if (options.Has("--oracle-check") && options.Has("--spy-check")) {
        throw Failure("--oracle-check and --spy-check look at the same place of the sim: one at a time");
      }
      if (options.Has("--load-trace") && !perf) {
        throw Failure("--load-trace goes with --perf");
      }
      if (perf && checks) {
        throw Failure("--perf times plain replays: not with --oracle-check or --spy-check");
      }
      if (perf && !CanMeasure()) {
        throw Failure("--perf reads what Linux says of a process");
      }
    }

    /**
     * Writes a line `<replay> <digest>` for every replay that can be played, and plays none.
     */
    void NamePoints(
      const std::vector<Shard::Item>& items,
      Preparer& preparer,
      const PointNames& names,
      const fs::path& to
    )
    {
      std::string lines;
      for (const Shard::Item& item : items) {
        try {
          const Prepared prepared = preparer.Prepare(item.id);
          if (!prepared.recorded.refused) {
            lines += std::format("{} {}\n", item.id, names.Of(prepared));
            preparer.Forget(prepared);
          }
        } catch (const std::exception& why) { // the run meets it again and records it
          Say(std::format("{}: {}", item.id, Left(why.what(), 120)));
        }
      }
      Save(to / "names.txt", lines);
    }

    Stretch::Settings StretchOf(
      const Options& options
    )
    {
      const std::string beats = options.Get("--stretch");
      const Words ends = Split(beats, ':');
      if (ends.size() != 2) {
        options.Refuse("--stretch wants FROM:TO");
      }
      Stretch::Settings settings;
      settings.first = WholeOf(ends[0]);
      settings.last = ends[1] == "end" ? std::nullopt : std::optional(WholeOf(ends[1]));
      settings.points = fs::absolute(PathOf(options.Get("--points")));
      settings.fetched = options.Whole("--points-fetched");
      settings.largest = options.Whole("--points-largest");
      settings.share = options.Whole("--points-share");
      return settings;
    }
  } // namespace

  std::vector<Shard::Item> ItemsOf(
    const JsonNode& plan,
    long long number
  )
  {
    for (const JsonNode& shard : Need(plan, "shards").items) {
      if (WholeIn(shard, "shard") != number) {
        continue;
      }
      std::vector<Shard::Item> items;
      for (const JsonNode& one : Need(shard, "replays").items) {
        items.push_back({WholeIn(one, "id"), WholeIn(one, "ticks"), WholeIn(one, "players"), WholeIn(one, "est")});
      }
      return items;
    }
    throw Failure(std::format("the plan has no shard {}", number));
  }

  int ShardCommand(
    const Words& words
  )
  {
    const Options options("shard", kAbout, kOptions, words);
    Compare(options);
    const auto folder = [&](const char* name) {
      return fs::absolute(PathOf(options.Get(name)));
    };
    Places places{
      folder("--pack"),
      folder("--replays"),
      folder("--maps"),
      folder("--m28"),
      folder("--work"),
      options.Whole("--game-version", 3841)
    };
    Playing how;
    how.headless = folder("--headless");
    how.out = folder("--out");
    how.minutes = options.Number("--minutes", 300);
    how.perf = options.Has("--perf");
    how.loadTrace = options.Has("--load-trace");
    how.slots = how.perf // a timed replay shares the computer with nothing else
      ? 1
      : static_cast<std::size_t>(std::max(1LL, options.Whole("--slots", std::thread::hardware_concurrency())));
    how.simWorkers = options.Whole("--simworkers", 1);
    how.engineArgs = options.Get("--engine-args");
    how.checks = {options.Has("--oracle-check"), options.Has("--spy-check")};

    const long long number = options.Whole("--shard");
    const std::vector<Shard::Item> items = ItemsOf(LoadJson(PathOf(options.Get("--plan"))), number);
    Say(std::format("shard {}: {} replays, {} slots, {:.0f} min", number, items.size(), how.slots, how.minutes));
    Faf faf(options.Number("--delay", 1));
    const long long gameVersion = places.gameVersion;
    const fs::path pack = places.pack;
    Preparer preparer(std::move(places), faf);

    if (options.Has("--name-points")) {
      const JsonNode settings = Object(
        {{"init", online::JsonString(preparer.Init())},
         {"version", Whole(gameVersion)},
         {"options", online::JsonString(how.engineArgs)},
         {"workers", Whole(how.simWorkers)}}
      );
      NamePoints(items, preparer, PointNames(how.headless, pack, settings), folder("--points"));
      return 0;
    }
    std::unique_ptr<Stretch> stretch;
    if (options.Has("--stretch")) {
      Stretch::Settings settings = StretchOf(options);
      LimitFiles(settings.points);
      stretch = std::make_unique<Stretch>(std::move(settings), FreeDiskAt);
    }
    Shard(std::move(how), items, preparer, std::move(stretch)).Run();
    return 0;
  }
} // namespace scfa::replays
