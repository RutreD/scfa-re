// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomeRunner.h"

#include "HomePool.h"

#include "platform/Process.h"

#include <algorithm>
#include <exception>
#include <format>

namespace scfa::replays
{
  namespace
  {
    using namespace std::chrono_literals;

    constexpr auto kSearch = 60s;      ///< between two looks for a new build
    constexpr double kDeadStart = 30;  ///< seconds: who ends that soon and unloaded says nothing about the recording
    constexpr int kMostDeadStarts = 3; ///< in a row, then something is wrong with the program or its files
    constexpr int kMostErrors = 30;    ///< in a row, a second apart

    /**
     * What git says to <words>; nothing when it can't.
     */
    std::string Git(
      const Words& words
    )
    {
      try {
        const auto said = platform::process::Run(ProgramNamed("git"), words, 60s);
        return said && said->exitCode == 0 ? std::string(Strip(said->out)) : "";
      } catch (const Failure&) {
        return "";
      }
    }
  } // namespace

  // ---- Fetching ----

  Fetching::Fetching(
    const Home& home,
    MakeFaf faf
  )
    : home_(home)
    , faf_(std::move(faf))
  {}

  Fetching::~Fetching()
  {
    Stop();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  void Fetching::Start(
    long long count
  )
  {
    if (going_) {
      return;
    }
    if (thread_.joinable()) {
      thread_.join();
    }
    going_ = true;
    thread_ = std::thread([this, count] {
      try {
        const std::unique_ptr<Faf> faf = faf_(home_.Config().pause);
        Filler filler(home_, *faf, [&](const std::string& line) {
          home_.Log("fetch: " + line);
        });
        filler.Fetch(count, [this] {
          return stop_.load();
        });
      } catch (const std::exception& why) {
        home_.Log(std::format("fetch failed: {}", why.what()));
      }
      going_ = false;
    });
  }

  void Fetching::Stop()
  {
    stop_ = true;
  }

  // ---- The runner ----

  HomeRunner::HomeRunner(
    Home home,
    bool aloud,
    Fetching::MakeFaf faf
  )
    : home_(std::move(home))
    , aloud_(aloud)
    , fetching_(home_, std::move(faf))
  {}

  void HomeRunner::Say(
    const std::string& text
  ) const
  {
    home_.Log(text, aloud_);
  }

  void HomeRunner::Run(
    const std::function<bool()>& quits
  )
  {
    Say(std::format("runner started, data {}", TextOf(home_ / "")));
    const JsonNode before = home_.Read("state.json"); // {} at the first start
    if (const JsonNode* const games = before.Get("games")) {
      for (const JsonNode& game : games->items) {
        EndLeftOver(WholeIn(game, "pid"), HomeGame::TitleOf(WholeIn(game, "id")));
      }
    }
    int errors = 0;
    std::exception_ptr last;
    for (bool done = false; !done;) {
      try {
        done = Step();
        errors = 0;
      } catch (const std::exception& why) { // such as a file that another program holds
        Say(std::format("runner error ({} in a row): {}", ++errors, why.what()));
        if (!build_ || errors == kMostErrors) {
          last = std::current_exception();
          done = true;
        }
      }
      for (int wait = 0; wait < 10 && !done; ++wait) {
        std::this_thread::sleep_for(100ms);
        done = quits();
      }
    }
    Abort();
    fetching_.Stop();
    (void)home_.Tell([](Control& control) {
      control.stop = control.stopNow = false;
    });
    WriteState(false);
    Say("runner stopped");
    if (last) {
      std::rethrow_exception(last);
    }
  }

  bool HomeRunner::Step()
  {
    const Control control = home_.Told();
    if (control.stopNow) {
      Abort();
      return true;
    }
    const HomeConfig config = home_.Config();
    home_.Refresh();
    FindBuild(config);
    for (auto game = games_.begin(); game != games_.end();) {
      const auto one = game++;
      if (const std::optional<std::string> verdict = one->Look()) {
        std::list<HomeGame> over; // out of the list first: whatever fails now, it isn't finished twice
        over.splice(over.end(), games_, one);
        Finish(over.front(), *verdict);
      }
    }
    const bool room = Share(home_.Told().paused ? 0 : static_cast<std::size_t>(control.instances));
    if (room && !control.stop) {
      Launch(config, control);
    }
    if (control.stop && games_.empty()) {
      return true;
    }
    WriteState(true);
    return false;
  }

  // ---- The build ----

  void HomeRunner::FindBuild(
    const HomeConfig& config
  )
  {
    const fs::path& program = config.Tested();
    const bool other = program != source_; // the mode was changed: that counts at once
    const Watch::time_point now = Watch::now();
    if (!other && searched_ && now - *searched_ < kSearch) {
      return;
    }
    searched_ = now;
    std::error_code none;
    const std::uintmax_t size = fs::file_size(program, none);
    if (none) {
      if (!build_) {
        throw Failure(std::format("{} is not there; config.json names the program to test", TextOf(program)));
      }
      if (missing_ != TextOf(program)) {
        missing_ = TextOf(program);
        Say(std::format("{} is not there: build {} stays", missing_, build_->name));
      }
      return;
    }
    missing_.clear();
    const fs::file_time_type written = fs::last_write_time(program);
    const std::string seen = std::format("{} {}", size, written.time_since_epoch().count());
    if (!other && (!config.followExe || seen == seen_)) {
      return;
    }
    if (!other && fs::file_time_type::clock::now() - written < 60s) {
      return; // it may still be written
    }
    const std::string before = build_ ? build_->name : "";
    build_ = Snapshot(program, config.headless);
    source_ = program;
    seen_ = seen;
    if (build_->name != before) {
      idle_ = false;
      Say(
        std::format(
          "build {} ({}, {}) {}",
          build_->name,
          config.headless ? "headless" : "gui",
          TextOf(build_->exe),
          build_->commit
        )
      );
    }
  }

  Build HomeRunner::Snapshot(
    const fs::path& program,
    bool headless
  )
  {
    const std::string name = FileDigest(program).substr(0, 10);
    if (const Build* const known = home_.BuildNamed(name); known != nullptr && fs::exists(known->exe)) {
      return *known;
    }
    fs::path copy = program.parent_path() / PathOf(std::format("{}_parity_{}", TextOf(program.stem()), name));
    copy += program.extension();
    if (!fs::exists(copy)) {
      fs::path part = copy;
      part += ".part";
      fs::copy_file(program, part, fs::copy_options::overwrite_existing);
      Replace(part, copy);
    }
    Build build{.name = name, .exe = copy, .headless = headless, .commit = Commit(), .made = LocalTime()};
    home_.Add(build);
    return build;
  }

  std::string HomeRunner::Commit() const
  {
    const std::string tree = TextOf(home_.InTree("."));
    const std::string head = Git({"-C", tree, "log", "-1", "--format=%h %cs %s"});
    const std::string changed = Git({"-C", tree, "status", "--porcelain", "--untracked-files=no", "--", "src"});
    return head + (changed.empty() ? "" : " (+src changes)");
  }

  // ---- The games ----

  void HomeRunner::Keep(
    const HomeGame& game,
    const Ran& result
  ) const
  {
    const bool desync = result.verdict == "desync";
    const std::string what = desync ? std::format("beat{}", *result.firstBeat) : result.verdict;
    const std::string folder =
      std::format("{}/{}/{}_{}", desync ? "desyncs" : "crashes", result.build, result.replay, what);
    fs::create_directories(home_ / folder);
    std::vector<fs::path> files = game.Logs();
    files.push_back(home_.Recording(result.replay, "fafreplay"));
    files.push_back(home_.Recording(result.replay, "scfareplay"));
    for (const fs::path& file : files) {
      if (fs::is_regular_file(file)) {
        fs::copy_file(file, home_ / folder / file.filename(), fs::copy_options::overwrite_existing);
      }
    }
    JsonNode info = Object({
      {"replay", Whole(result.replay)},
      {"build", online::JsonString(result.build)},
      {"commit", online::JsonString(game.Played().commit)},
      {"verdict", online::JsonString(result.verdict)},
      {"first_beat", result.firstBeat ? Whole(*result.firstBeat) : JsonNode{}},
      {"game_s", Rounded(result.gameSeconds, 1)},
      {"note", online::JsonString(result.note)},
      {"replay_url", online::JsonString(std::format("https://replay.faforever.com/{}", result.replay))},
    });
    const JsonNode more = game.More();
    info.members.append_range(more.members);
    home_.Write(folder + "/info.json", info);
  }

  void HomeRunner::Finish(
    HomeGame& game,
    std::string verdict
  )
  {
    if (verdict == "crash" && !game.Loaded() && game.Seconds() < kDeadStart) {
      verdict = "launchfail"; // it is played again
      ++deadStarts_;
    } else {
      deadStarts_ = 0;
    }
    game.Stop();
    const Ran result = game.Result(verdict);
    home_.Add(result, game.More());
    const std::string line = std::format(
      "build={} replay={} verdict={} first_beat={} beat={} game={} wall={} {}",
      result.build,
      result.replay,
      verdict,
      result.firstBeat ? std::to_string(*result.firstBeat) : "-",
      WholeIn(game.State(), "beat"),
      Clock(result.gameSeconds),
      Clock(result.wallSeconds),
      result.note
    );
    Append(home_ / "results.txt", std::format("{} {}\n", LocalTime(), Strip(line)));
    Say(std::string(Strip(line)));
    if (verdict != "pass") {
      try {
        Keep(game, result);
      } catch (const std::exception& why) { // such as a full disk
        Say(std::format("the files of replay {} aren't kept: {}", result.replay, why.what()));
      }
    }
    if (deadStarts_ == kMostDeadStarts) {
      deadStarts_ = 0;
      (void)home_.Tell([](Control& control) {
        control.paused = true;
      });
      Say(
        std::format(
          "PAUSED: {} games in a row ended before they were loaded ({}); `resume` goes on", kMostDeadStarts, result.note
        )
      );
    }
  }

  void HomeRunner::Abort()
  {
    for (HomeGame& game : games_) {
      game.Stop();
      Ran result = game.Result("aborted");
      result.note = "stopped by the user";
      home_.Add(result, game.More());
    }
    games_.clear();
  }

  bool HomeRunner::Share(
    std::size_t count
  )
  {
    std::size_t going = 0;
    for (HomeGame& game : games_) {
      game.Suspend(going >= count);
      going += game.Suspended() ? 0 : 1;
    }
    return going < count;
  }

  void HomeRunner::Launch(
    const HomeConfig& config,
    const Control& control
  )
  {
    const Watch::time_point now = Watch::now();
    if (launched_ && std::chrono::duration<double>(now - *launched_).count() < config.launchGapSeconds) {
      return;
    }
    const std::vector<const Pooled*> waiting = home_.Waiting(build_->name);
    const auto next = std::ranges::find_if(waiting, [&](const Pooled* one) {
      return !skipped_.contains(one->id) && std::ranges::none_of(games_, [&](const HomeGame& game) {
        return game.Recording().id == one->id;
      });
    });
    if (next != waiting.end()) {
      const Pooled one = **next;
      idle_ = false;
      launched_ = now;
      try {
        games_.emplace_back(home_, config, one, *build_);
        Say(
          std::format(
            "start replay {} ({}, {} players, {}{})",
            one.id,
            one.map,
            one.players.value_or(0),
            one.beats ? Clock(static_cast<double>(*one.beats) / 10) : "length unknown",
            one.m28 ? std::format(", M28AI v{}", *one.m28) : ""
          )
        );
      } catch (const std::exception& why) { // such as a log that a program still holds: the others go first
        skipped_.insert(one.id);
        Say(
          std::format("replay {} doesn't start and is left out until the runner starts again: {}", one.id, why.what())
        );
      }
      return;
    }
    if (fetching_.Going() || home_.Fetches()) {
      return;
    }
    if (control.autoFetch && config.autoFetch > 0) {
      if (!idle_) {
        Say(
          std::format(
            "build {} played all recordings: {} more of game version {} are fetched",
            build_->name,
            config.autoFetch,
            config.gameVersion
          )
        );
        idle_ = true;
        fetching_.Start(config.autoFetch);
      } else if (!launched_ || now - *launched_ > 10min) { // the last fetch brought none
        idle_ = false;
        launched_ = now;
      }
    } else if (games_.empty() && !idle_) {
      Say(std::format("build {} played all recordings; a new build or `fetch` brings more", build_->name));
      idle_ = true;
    }
  }

  void HomeRunner::WriteState(
    bool running
  ) const
  {
    std::vector<JsonNode> games;
    std::ranges::transform(games_, std::back_inserter(games), &HomeGame::State);
    home_.Write(
      "state.json",
      Object({
        {"updated", online::JsonString(LocalTime())},
        {"updated_ts", Real(SecondsNow())},
        {"pid", Whole(static_cast<long long>(platform::process::CurrentProcessId()))},
        {"running", online::JsonBool(running)},
        {"build", online::JsonString(build_ ? build_->name : "")},
        {"games", online::JsonArray(std::move(games))},
      })
    );
  }
} // namespace scfa::replays
