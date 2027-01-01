// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Shard.h"

#include "Commands.h"
#include "Measure.h"
#include "Options.h"
#include "Probe.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <iterator>
#include <limits>
#include <numeric>
#include <thread>

namespace scfa::replays
{
  namespace
  {
    constexpr const char* kResults = "results.jsonl";
    constexpr const char* kStretches = "stretch.jsonl"; ///< plan and report read every results.jsonl as whole games
    constexpr double kProgressSeconds = 30;
    constexpr int kProbeRuns = 3;
    constexpr auto kLook = std::chrono::milliseconds(200);
    constexpr long long kBeatsPerSecond = 10;

    void SetEnvironment(
      const char* name,
      const char* value
    )
    {
#if SCFA_PLATFORM_WINDOWS
      (void)_putenv_s(name, value);
#else
      (void)::setenv(name, value, 1);
#endif
    }

    /**
     * An exit code as the system shows it: on Windows a crash is a large number and no negative one.
     */
    std::string Shown(
      int exitCode
    )
    {
#if SCFA_PLATFORM_WINDOWS
      return std::to_string(static_cast<unsigned>(exitCode));
#else
      return std::to_string(exitCode);
#endif
    }

    double PlayedSeconds(
      long long beats
    )
    {
      return static_cast<double>(std::max(0LL, beats)) / kBeatsPerSecond;
    }

    JsonNode TextOrNone(
      const Words& notes
    )
    {
      std::vector<JsonNode> items;
      std::ranges::transform(notes, std::back_inserter(items), online::JsonString);
      return items.empty() ? JsonNode{} : online::JsonArray(std::move(items));
    }

    /**
     * A result's game time, wall time and speedup; "" when it didn't play a beat.
     */
    std::string SpeedOf(
      const JsonNode& entry
    )
    {
      const double game = entry.Number("game_s");
      const double wall = entry.Number("wall_s");
      return game == 0 || wall == 0 ? ""
                                    : std::format("game {}, wall {}, x{:.1f}", Clock(game), Clock(wall), game / wall);
    }
  } // namespace

  Words ShellWords(
    std::string_view text
  )
  {
    Words words;
    bool open = false; // a word has begun; '' is one too
    char quote = 0;
    for (std::size_t at = 0; at < text.size(); ++at) {
      const char c = text[at];
      if (quote == 0 && Strip(std::string_view(&c, 1)).empty()) {
        open = false;
        continue;
      }
      if (!open) {
        words.emplace_back();
        open = true;
      }
      if (quote == 0 && (c == '\'' || c == '"')) {
        quote = c;
      } else if (c == quote) {
        quote = 0;
      } else if (c == '\\' && quote != '\'' && at + 1 < text.size()) {
        const char next = text[++at];
        // In "..." it is one only before these two.
        words.back() += quote == '"' && next != '"' && next != '\\' ? std::string{c, next} : std::string(1, next);
      } else {
        words.back() += c;
      }
    }
    if (quote != 0) {
      throw Failure(std::format("a quotation mark in '{}' has no end", text));
    }
    return words;
  }

  Words HeadlessWords(
    const Prepared& prepared,
    const fs::path& log,
    long long minutes,
    long long simWorkers,
    std::string engineArgs
  )
  {
    const std::string id = std::to_string(prepared.id);
    Words words = {
      "--replay",
      TextOf(prepared.scfa),
      "/init",
      TextOf(prepared.init),
      "/nobugreport",
      "/nosound",
      "/log",
      TextOf(log),
      "--label",
      "r" + id,
      "--timeout",
      std::to_string(minutes),
      "/simworkers",
      std::to_string(simWorkers)
    };
    for (std::size_t at = engineArgs.find("{id}"); at != std::string::npos; at = engineArgs.find("{id}", at)) {
      engineArgs.replace(at, 4, id);
    }
    words.append_range(ShellWords(engineArgs));
    return words;
  }

  Shard::Shard(
    Playing how,
    std::vector<Item> replays,
    Preparer& preparer,
    std::unique_ptr<Stretch> stretch
  )
    : how_(std::move(how))
    , waiting_(std::move(replays))
    , preparer_(preparer)
    , stretch_(std::move(stretch))
    , total_(waiting_.size())
  {
    fs::create_directories(how_.out / "logs");
    if (how_.perf) {
      SetEnvironment("SCFA_LUAGC_TIMING", "1"); // headless takes it over
    }
  }

  // ---- The time ----

  double Shard::Seconds() const
  {
    return std::chrono::duration<double>(Watch::now() - began_).count();
  }

  double Shard::Left() const
  {
    return how_.minutes * 60 - Seconds();
  }

  double Shard::Factor() const
  {
    // Measured time over the plan's, from the replays that this job finished. The first measured shards had 1.17
    // to 1.34.
    double measured = 0;
    double planned = 0;
    std::size_t count = 0;
    for (const JsonNode& one : results_) {
      if (one.String("verdict") == "pass" && Says(one.Get("est_s")) && Says(one.Get("wall_s"))) {
        measured += one.Number("wall_s");
        planned += one.Number("est_s");
        ++count;
      }
    }
    return count < 3 ? 1.25 : measured / planned;
  }

  std::optional<Shard::Item> Shard::NextFitting()
  {
    const double factor = Factor();
    const auto next = std::ranges::find_if(waiting_, [&](const Item& item) {
      return static_cast<double>(item.seconds) * factor <= Left() * 0.95;
    });
    if (next == waiting_.end()) {
      return std::nullopt;
    }
    const Item item = *next;
    waiting_.erase(next);
    return item;
  }

  // ---- One game ----

  void Shard::Start(
    const Item& item
  )
  {
    Game game;
    game.item = item;
    game.prepared = preparer_.Prepare(item.id);
    if (game.prepared.recorded.refused) {
      Record(Object(
        {{"id", Whole(item.id)},
         {"verdict", online::JsonString("unsupported")},
         {"why", online::JsonString(*game.prepared.recorded.refused)}}
      ));
      return;
    }
    if (how_.loadTrace) {
      const std::string& map = *game.prepared.recorded.head.map;
      const std::optional<fs::path> folder = game.prepared.map ? game.prepared.map : preparer_.PackedMap(map);
      game.mass = online::ToJson(folder ? MassPoints(*folder) : JsonNode{});
    }
    Game& own = running_.emplace_back(std::move(game));
    own.course = Course([&own] {
      return ChecksumsOf(own.prepared.recorded.stream);
    });
    own.began = Watch::now();
    own.before = UsageOfEnded(); // one replay at a time is measured, so what comes on top is its own
    try {
      Launch(own);
    } catch (...) {
      preparer_.Forget(own.prepared);
      running_.pop_back();
      throw;
    }
  }

  void Shard::Launch(
    Game& game
  )
  {
    const fs::path& run = game.prepared.run;
    const long long minutes = std::max(1LL, static_cast<long long>(Left() / 60) + 1);
    Words words = HeadlessWords(game.prepared, run / "engine.log", minutes, how_.simWorkers, how_.engineArgs);
    if (!how_.perf) {
      // The state of the last beats, kept in memory: a desync writes it next to the log, so one that never comes back
      // can still be compared with a good run (tools/cmd/desync-diff).
      words.emplace_back("/desyncdump");
    }
    if (stretch_) {
      StretchedGame& stretched = game.stretched.emplace();
      stretched.id = game.item.id;
      stretched.beats = game.prepared.recorded.beats;
      stretched.run = run;
      stretched.scfa = game.prepared.scfa;
      words.append_range(stretch_->Begin(stretched, game.prepared.recorded.stream, game.course.notes));
    }
    if (how_.checks.oracle) {
      words.append_range(Words{"--focus", "-1", "--oracle-check"});
    }
    if (how_.checks.spy) {
      words.append_range(Words{"--view-bench", TextOf(run / "views.bench"), "--lua-routing", "--spy"});
    }
    if (how_.perf) {
      words.append_range(Words{"--tick-times", TextOf(run / "beats.txt")});
    }
    if (how_.loadTrace) {
      words.append_range(Words{"--load-trace", TextOf(run / "load.txt")});
    }
    auto program =
      platform::process::Child::Spawn(TextOf(how_.headless), words, TextOf(run), TextOf(run / "headless.out"));
    if (!program) {
      throw Failure(program.error());
    }
    game.program = std::move(*program);
  }

  void Shard::Read(
    Game& game
  )
  {
    const bool runs = game.program->Running();
    if (how_.perf && runs) {
      game.memory = PeakMemory(game.program->Id()).value_or(game.memory);
    }
    std::ifstream in(game.prepared.run / "headless.out", std::ios::binary);
    in.seekg(static_cast<std::streamoff>(game.read));
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (runs) {
      text.resize(text.rfind('\n') + 1); // it may be writing the last line
    }
    game.read += text.size();
    for (const std::string_view line : Lines(text)) {
      if (!game.course.Read(line) && game.stretched) {
        Stretch::Read(*game.stretched, line);
      }
    }
  }

  void Shard::Finish(
    Game& game,
    bool outOfTime
  )
  {
    game.program->Stop(std::chrono::milliseconds(0));
    Read(game);
    Course& course = game.course;
    std::optional<std::string> verdict = course.Verdict(how_.checks, outOfTime, Shown(game.program->ExitCode()));
    const Recorded& recorded = game.prepared.recorded;
    if (!verdict) {
      verdict = game.stretched ? Stretch::Verdict(*game.stretched, course) : course.WholeGame(recorded.beats);
    }

    JsonNode entry = Object({});
    if (game.stretched) {
      stretch_->End(*game.stretched, course);
      stretch_->AddTo(entry, *game.stretched);
    }
    const auto orNull = [](const std::optional<long long>& value) {
      return value ? Whole(*value) : JsonNode{};
    };
    std::vector<JsonNode> split;
    for (const auto& [client, beat] : course.split) {
      split.push_back(Object({{"client", online::JsonString(FromLatin1(client))}, {"beat", Whole(beat)}}));
    }
    const double wall = std::chrono::duration<double>(Watch::now() - game.began).count();
    Set(entry, "id", Whole(game.item.id));
    Set(entry, "verdict", online::JsonString(*verdict));
    Set(entry, "first_beat", orNull(course.firstDifference));
    Set(entry, "mismatches", course.differences != 0 ? Whole(course.differences) : JsonNode{});
    Set(entry, "live_desyncs", split.empty() ? JsonNode{} : online::JsonArray(std::move(split)));
    Set(entry, "last_beat", Whole(course.beat));
    Set(entry, "length", orNull(recorded.beats));
    Set(entry, "ended", online::JsonBool(course.ended));
    Set(entry, "game_s", course.beat > 0 ? Real(PlayedSeconds(course.beat)) : JsonNode{});
    Set(entry, "game_over", online::JsonBool(course.over));
    Set(entry, "players", Whole(game.item.players));
    Set(entry, "map", online::JsonString(*recorded.head.map));
    Set(entry, "m28", orNull(recorded.m28));
    Set(entry, "wall_s", Rounded(wall, 1));
    Set(entry, "est_s", Whole(game.item.seconds));
    Set(entry, "downloaded", game.prepared.downloaded ? online::JsonBool(true) : JsonNode{});
    Set(entry, "notes", TextOrNone(course.notes));
    Set(entry, "oracle", course.oracle);
    Set(entry, "spy", course.spy);
    if (how_.perf) {
      const Spent& before = game.before;
      const Spent after = UsageOfEnded();
      JsonNode perf = Object(
        {{"minflt", Whole(after.minorFaults - before.minorFaults)},
         {"majflt", Whole(after.majorFaults - before.majorFaults)},
         {"user_s", Rounded(after.user - before.user, 2)},
         {"sys_s", Rounded(after.system - before.system, 2)}}
      );
      if (game.memory != 0) {
        Set(perf, "peak_rss_mb", Real(game.memory));
      }
      Set(perf, "cpu", Processor());
      const fs::path& run = game.prepared.run;
      const JsonNode times =
        TimesOf(LoadIfThere(run / "beats.txt").value_or(""), LoadIfThere(run / "engine.log").value_or(""));
      perf.members.append_range(times.members);
      Set(entry, "perf", std::move(perf));
    }
    Record(std::move(entry), &game);
    if (how_.loadTrace && verdict == "pass") {
      WriteSeries(game);
    }
    game.program.reset();
    preparer_.Forget(game.prepared);
  }

  void Shard::WriteSeries(
    const Game& game
  ) const
  {
    const Recorded& recorded = game.prepared.recorded;
    const fs::path& run = game.prepared.run;
    JsonNode series = Object(
      {{"id", Whole(game.item.id)},
       {"players", Whole(game.item.players)},
       {"map", online::JsonString(*recorded.head.map)},
       {"m28", recorded.m28 ? Whole(*recorded.m28) : JsonNode{}},
       {"game", recorded.head.game},
       {"mass", game.mass.empty() ? JsonNode{} : *online::ParseJson(game.mass)},
       {"cpu", Processor()}}
    );
    AddSeries(
      series,
      LoadIfThere(run / "beats.txt").value_or(""),
      LoadIfThere(run / "load.txt").value_or(""),
      LoadIfThere(run / "engine.log").value_or("")
    );
    Save(how_.out / "series" / std::format("{}.json.gz", game.item.id), Gzip(online::ToJson(series)));
  }

  void Shard::Record(
    JsonNode entry,
    const Game* game
  )
  {
    std::erase_if(entry.members, [](const auto& one) {
      return one.second.kind == JsonNode::Kind::Null;
    });
    std::string detail;
    if (stretch_) {
      detail = stretch_->Told(entry);
      std::ranges::replace(detail, '"', '\'');
      Set(entry, "told", online::JsonString(detail));
    } else if (entry.Get("first_beat") != nullptr) {
      detail = std::format("beat {}", WholeIn(entry, "first_beat"));
    } else {
      detail = SpeedOf(entry);
      detail = detail.empty() ? entry.String("why") : detail;
    }
    Append(how_.out / (stretch_ ? kStretches : kResults), Written(entry) + "\n");
    const std::string verdict = entry.String("verdict");
    const long long id = WholeIn(entry, "id");
    if (game != nullptr && verdict != "pass" && verdict != "stretch") {
      const auto keep = [&](const fs::path& file, const std::string& name) {
        std::error_code ignored;
        fs::copy_file(file, how_.out / "logs" / name, fs::copy_options::overwrite_existing, ignored);
      };
      const fs::path& run = game->prepared.run;
      keep(run / "headless.out", std::format("{}.out", id));
      keep(run / "engine.log", std::format("{}.log", id));
      for (const std::string& name : NamesIn(run)) {
        if (name.starts_with("desync_") && name.ends_with(".zip")) {
          keep(run / PathOf(name), std::format("{}.{}", id, name));
        }
      }
    }
    Say(std::format("{:<8} {:<11} {}", id, verdict, detail));
    results_.push_back(std::move(entry));
  }

  // ---- The job ----

  void Shard::Run()
  {
    if (how_.loadTrace) {
      try {
        Probe();
      } catch (const std::exception& why) { // it is extra: a failure never costs the replays
        Say(std::format("probe: {}", why.what()));
      }
    }
    while (!waiting_.empty() || !running_.empty()) {
      while (running_.size() < how_.slots && !waiting_.empty()) {
        const std::optional<Item> item = NextFitting();
        if (!item) {
          for (const Item& rest : std::exchange(waiting_, {})) {
            Record(Object(
              {{"id", Whole(rest.id)},
               {"verdict", online::JsonString("not-run")},
               {"why", online::JsonString("no time left in the job")},
               {"est_s", Whole(rest.seconds)}}
            ));
          }
          break;
        }
        try {
          Start(*item);
        } catch (const std::exception& why) {
          Record(Object(
            {{"id", Whole(item->id)},
             {"verdict", online::JsonString("error")},
             {"why", online::JsonString("prepare: " + replays::Left(why.what(), 120))}}
          ));
        }
      }
      for (auto game = running_.begin(); game != running_.end();) {
        if (game->program) {
          Read(*game);
          const bool outOfTime = Left() < 0;
          if (!game->course.firstDifference && game->program->Running() && !outOfTime) {
            ++game;
            continue;
          }
          Finish(*game, outOfTime && game->program->Running());
        }
        game = running_.erase(game);
      }
      if (!running_.empty()) {
        if (std::chrono::duration<double>(Watch::now() - shown_).count() >= kProgressSeconds) {
          Progress();
        }
        std::this_thread::sleep_for(kLook);
      }
    }
    std::vector<std::pair<std::string, long long>> counts;
    for (const JsonNode& one : results_) {
      const std::string verdict = one.String("verdict");
      auto count = std::ranges::find(counts, verdict, &std::pair<std::string, long long>::first);
      count = count == counts.end() ? counts.insert(count, {verdict, 0}) : count;
      ++count->second;
    }
    Words said;
    std::ranges::transform(counts, std::back_inserter(said), [](const auto& one) {
      return std::format("{} {}", one.second, one.first);
    });
    Say(std::format("shard done in {:.0f} min: {}", Seconds() / 60, Join(said, ", ")));
    if (stretch_) {
      Save(stretch_->Asked().points / "said.txt", stretch_->Report() + "\n");
    }
  }

  void Shard::Progress()
  {
    shown_ = Watch::now();
    const long long last = stretch_ && stretch_->Asked().last.value_or(0) != 0 ? *stretch_->Asked().last
                                                                               : std::numeric_limits<long long>::max();
    double played = 0;
    double left = 0;
    double planned = 0; // the plan's seconds, for before any beat
    double slowest = 0; // the job lasts at least as long as its slowest game
    for (const JsonNode& one : results_) {
      played += one.Number("game_s");
    }
    for (const Item& item : waiting_) {
      left += PlayedSeconds(std::min(item.ticks, last)); // of a stretch, the beats up to its end
      planned += static_cast<double>(item.seconds);
    }
    Words rows;
    for (const Game& game : running_) {
      const long long start = game.stretched ? game.stretched->start : 0;
      const long long length = game.prepared.recorded.beats.value_or(0);
      const long long beats = std::max(1LL, std::min(length != 0 ? length : game.item.ticks, last) - start);
      const double done = PlayedSeconds(game.course.beat - start);
      const double all = PlayedSeconds(beats);
      const double wall = std::chrono::duration<double>(shown_ - game.began).count();
      const double rate = wall > 0 ? done / wall : 0;
      // One that still loads has no rate: what the plan said, less the time that it has had.
      const double rest = rate > 0 ? (all - done) / rate : std::max(0.0, static_cast<double>(game.item.seconds) - wall);
      played += done;
      left += std::max(0.0, all - done);
      planned += rest;
      slowest = std::max(slowest, rest);
      rows.push_back(
        std::format(
          "  {:<8} beat {:.0f}/{} ({:.0f}%), game {} of {}, wall {}, x{:.1f}, about {} left{}",
          game.item.id,
          done * kBeatsPerSecond,
          beats,
          100 * done / all,
          Clock(done),
          Clock(all),
          Clock(wall),
          rate,
          Clock(rest),
          rate > 0 ? "" : " (planned)"
        )
      );
    }
    const double wall = Seconds();
    const double rate = played / std::max(wall, 0.001);
    const double rest =
      std::max(rate > 0 ? left / rate : planned / static_cast<double>(std::max<std::size_t>(1, how_.slots)), slowest);
    Say(
      std::format(
        "[{}] {}/{} replays done, {} playing, {} waiting; game {} of {} played ({:.0f}%), x{:.1f} over all slots, "
        "about {} "
        "left{}",
        Clock(wall),
        results_.size(),
        total_,
        running_.size(),
        waiting_.size(),
        Clock(played),
        Clock(played + left),
        played + left > 0 ? 100 * played / (played + left) : 0.0,
        rate,
        Clock(rest),
        rate > 0 ? "" : " (planned)"
      )
    );
    for (const std::string& row : rows) {
      Say(row);
    }
  }

  void Shard::Probe()
  {
    // The probe of the sim-speed model (tools/simspeed) is played alone before the replays, so each job's processor has
    // a curve of it next to its replays' series (issue #779). Its scenario loads the stock map SCMP_028. A pack without
    // the stock maps gets FAF's copy of it, the same map, under that name.
    const std::optional<fs::path> packed = preparer_.PackedMap("SCMP_028");
    const fs::path stock = packed ? *packed : preparer_.MapFolder("scmp_028").value();
    const TemporaryFolder work("probe");
    const fs::path vault = work / "vault";
    const fs::path scfa = work / "probe.scfareplay";
    MakeProbe(scfa, vault, stock);
    if (!packed) {
      CopyTree(stock, vault / "maps" / "scmp_028");
    }
    Save(work / "prefs/Game.prefs", PrefsFor("simprobe", false));
    const fs::path init = preparer_.WriteInit("probe", vault, work / "prefs");
    const fs::path out = fs::absolute(how_.out / "probe");
    Save(out / "cpu.txt", Processor().text + "\n");
    for (int n = 1; n <= kProbeRuns; ++n) {
      const std::string base = TextOf(out / std::to_string(n));
      const auto began = Watch::now();
      auto program = platform::process::Child::Spawn(
        TextOf(how_.headless),
        {"--replay",
         TextOf(scfa),
         "/init",
         TextOf(init),
         "/nobugreport",
         "/nosound",
         "/log",
         base + ".log",
         "--label",
         std::format("probe{}", n),
         "--timeout",
         "10",
         "/simworkers",
         std::to_string(how_.simWorkers),
         "--load-trace",
         base + ".lt"},
        TextOf(work / ""),
        base + ".out"
      );
      if (!program) {
        throw Failure(program.error());
      }
      while ((*program)->Running()) {
        std::this_thread::sleep_for(kLook);
      }
      Say(
        std::format(
          "probe {}: exit {} in {:.0f} s",
          n,
          Shown((*program)->ExitCode()),
          std::chrono::duration<double>(Watch::now() - began).count()
        )
      );
    }
    fs::remove(init);
  }
} // namespace scfa::replays
