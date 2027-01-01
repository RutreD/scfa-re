// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomeScreen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kGreen = "\x1b[32m";
    constexpr std::string_view kRed = "\x1b[31m";
    constexpr std::string_view kYellow = "\x1b[33m";
    constexpr std::string_view kCyan = "\x1b[36m";
    constexpr std::string_view kDim = "\x1b[2m";
    constexpr std::string_view kBold = "\x1b[1m";
    constexpr std::string_view kPlain = "\x1b[0m";
    constexpr std::size_t kResults = 8;

    std::string In(
      std::string_view colour,
      std::string_view text
    )
    {
      return std::format("{}{}{}", colour, text, kPlain);
    }

    std::string_view ColourOf(
      std::string_view verdict
    )
    {
      return verdict == "pass"                      ? kGreen
        : verdict == "desync" || verdict == "crash" ? kRed
        : verdict == "aborted"                      ? kDim
                                                    : kYellow;
    }

    std::string Bar(
      double done,
      std::size_t width
    )
    {
      const double part = std::isfinite(done) ? std::clamp(done, 0.0, 1.0) : 0;
      const auto filled = static_cast<std::size_t>(std::lround(part * static_cast<double>(width)));
      return '[' + std::string(filled, '#') + std::string(width - filled, '.') + ']';
    }

    /**
     * What the last fetch does, and for two minutes what it did.
     */
    Words Fetched(
      const Home& home,
      long long gameVersion
    )
    {
      const JsonNode state = home.Read("fetch.json");
      const double age = SecondsNow() - state.Number("updated_ts");
      const bool active = state.Bool("active");
      if (state.Get("heads") == nullptr || age > (active ? 300 : 120)) {
        return {};
      }
      const double ready = state.Number("ready");
      const double target = state.Number("target");
      Words lines{
        "",
        std::format(
          "{}{} {} {}/{} ready   {} looked at, {} candidates   {}",
          In(kBold, "FETCH"),
          active ? "" : In(kGreen, " done"),
          Bar(ready / target, 20),
          ready,
          target,
          state.Number("heads"),
          state.Number("candidates"),
          Clock(state.Number("updated_ts") - state.Number("started_ts"))
        ),
      };
      const std::string file = state.String("file");
      if (active && state.String("phase") == "downloading") {
        std::error_code none;
        const std::uintmax_t size = fs::file_size(PathOf(state.String("part")), none);
        lines.push_back(std::format("  downloading {}   {}", file, Megabytes(none ? 0 : static_cast<double>(size))));
      } else if (active && !file.empty()) {
        lines.push_back("  preparing " + file);
      } else if (active) {
        lines.push_back(std::format("  searching for games of version {}", gameVersion));
      }
      if (const JsonNode* const skipped = state.Get("skipped"); Says(skipped)) {
        std::vector<std::pair<std::string, JsonNode>> all = skipped->members;
        std::ranges::stable_sort(all, std::greater{}, [](const auto& one) {
          return one.second.number;
        });
        Words most;
        for (const auto& [why, count] : all) {
          if (most.size() < 5) {
            most.push_back(std::format("{} {}", why, count.number));
          }
        }
        lines.push_back(In(kDim, "  skipped: " + Join(most, ", ")));
      }
      if (const JsonNode* const recent = state.Get("recent")) {
        for (const JsonNode& one : recent->items) {
          lines.push_back("  " + In(one.text.contains(" ready") ? kGreen : kYellow, one.text));
        }
      }
      return lines;
    }

    /**
     * The last lines of the log but those of results, which stand above.
     */
    Words LogOf(
      const Home& home,
      std::size_t count
    )
    {
      const std::string log = LoadIfThere(home / "runner.log").value_or("");
      const std::string_view end = std::string_view(log).substr(log.size() - std::min<std::size_t>(log.size(), 32768));
      Words lines;
      for (const std::string_view line : Lines(end)) {
        if (!line.contains(" verdict=")) {
          lines.emplace_back(line);
        }
      }
      lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(std::min(count, lines.size())));
      return lines;
    }
  } // namespace

  std::string Fit(
    std::string_view line,
    std::size_t width
  )
  {
    std::string fitted;
    std::size_t seen = 0;
    for (std::size_t at = 0; at < line.size(); ++at) {
      if (line[at] == '\x1b') {
        const std::size_t end = std::min(line.find('m', at), line.size() - 1);
        fitted += line.substr(at, end - at + 1);
        at = end;
        continue;
      }
      seen +=
        (static_cast<unsigned char>(line[at]) & 0xC0) != 0x80 ? 1 : 0; // the further bytes of a letter don't count
      if (seen > width) {
        break;
      }
      fitted += line[at];
    }
    return fitted + std::string(kPlain);
  }

  std::string Screen(
    Home& home,
    const std::string& where,
    const std::string& message,
    std::size_t width,
    std::size_t height
  )
  {
    home.Refresh();
    const Control control = home.Told();
    const HomeConfig config = home.Config();
    const JsonNode state = home.Read("state.json");
    const std::optional<long long> runner = home.Runner();
    const std::vector<JsonNode> games = runner ? Need(state, "games").items : std::vector<JsonNode>{};
    const Build* const build = home.BuildNamed(state.String("build"));
    const std::string name = build != nullptr ? build->name : "";

    // ---- The state ----
    std::string status = In(kRed, "NOT RUNNING");
    if (runner && control.stopNow) {
      status = In(kYellow, "STOPPING: the running games are ended");
    } else if (runner && control.stop) {
      status =
        In(kYellow, std::format("STOPPING when the {} running games are over (r goes on, k ends them)", games.size()));
      status += control.paused ? In(kYellow, " + PAUSED, so they never are: r goes on") : "";
    } else if (runner) {
      status = control.paused ? In(kYellow, "PAUSED (r goes on)") : In(kGreen, "RUNNING");
    }
    Words lines{std::format(
      "{}   {}   runner {} ({})   {}",
      In(kBold, "FAF replay parity"),
      status,
      runner ? std::to_string(*runner) : "-",
      where,
      LocalTime().substr(11)
    )};
    const auto modeName = [](bool headless) {
      return headless ? "headless" : "gui";
    };
    const bool playing = build != nullptr ? build->headless : config.headless;
    lines.push_back(
      std::format(
        "build {}  {}   mode {}{}",
        In(kCyan, name.empty() ? "-" : name),
        build != nullptr ? build->commit : "",
        In(kBold, modeName(playing)),
        runner && playing != config.headless
          ? In(kYellow, std::format(" -> {} for the next games", modeName(config.headless)))
          : ""
      )
    );

    const std::map<std::string, std::size_t> verdicts = home.Verdicts(name);
    const std::vector<const Pooled*> waiting = home.Waiting(name);
    const std::size_t ready = home.Ready();
    const std::size_t done = ready - waiting.size();
    const auto parked = static_cast<std::size_t>(std::ranges::count_if(games, [](const JsonNode& game) {
      return game.String("state") == "parked";
    }));
    lines.push_back(
      std::format(
        "instances {}   running {}   parked {}   pool {} ready",
        In(kBold, std::to_string(control.instances)),
        games.size() - parked,
        parked,
        ready
      )
    );
    lines.emplace_back();
    Words tally;
    for (const char* const verdict : {"pass", "desync", "crash", "incomplete", "timeout", "launchfail"}) {
      const auto found = verdicts.find(verdict);
      if (found != verdicts.end() || std::string_view(verdict) == "pass" || std::string_view(verdict) == "desync") {
        tally.push_back(
          In(ColourOf(verdict), std::format("{} {}", verdict, found == verdicts.end() ? 0 : found->second))
        );
      }
    }
    lines.push_back(
      std::format(
        "done {} {}/{}   {}",
        Bar(static_cast<double>(done) / static_cast<double>(ready), 30),
        done,
        ready,
        Join(tally, "  ")
      )
    );

    double played = 0;
    double took = 0;
    std::vector<const Ran*> results;
    for (const Ran& game : home.Games()) {
      if (game.build == name) {
        results.push_back(&game);
        played += game.verdict == "pass" ? game.gameSeconds : 0;
        took += game.verdict == "pass" ? game.wallSeconds : 0;
      }
    }
    if (played > 0 && took > 0) {
      double left = 0;
      for (const Pooled* const one : waiting) {
        left += static_cast<double>(one->beats.value_or(0)) / 10;
      }
      for (const JsonNode& game : games) {
        left -= game.Number("game_s");
      }
      left = std::max(0.0, left);
      const double speed = played / took;
      const auto instances = static_cast<double>(std::max(1LL, control.instances));
      lines.push_back(
        std::format(
          "speed {:.1f}x game time per game   {} of game time left   about {} with {} instances",
          speed,
          Clock(left),
          Clock(left / speed / instances),
          std::max(1LL, control.instances)
        )
      );
    }
    lines.append_range(Fetched(home, config.gameVersion));

    // ---- The games ----
    lines.emplace_back();
    lines.push_back(In(kBold, "RUNNING"));
    if (games.empty()) {
      lines.push_back(In(kDim, "  (none)"));
    }
    for (const JsonNode& game : games) {
      const long long id = WholeIn(game, "id");
      const auto known = home.Pool().find(id);
      const Pooled one = known == home.Pool().end() ? Pooled{} : known->second;
      const double length = static_cast<double>(one.beats.value_or(0)) / 10;
      const double now = game.Number("game_s");
      lines.push_back(
        std::format(
          "  {}  {:<34} {:>2} pl {} {:>8} / {:<7} {:>6} wall  {}{}",
          id,
          Left(one.map, 34),
          one.players.value_or(0),
          Bar(now / length, 20),
          Clock(now),
          length > 0 ? Clock(length) : "?",
          Clock(game.Number("wall_s")),
          game.String("state"),
          one.m28 ? std::format(", M28AI v{}", *one.m28) : ""
        )
      );
    }

    lines.emplace_back();
    lines.push_back(In(kBold, "RESULTS"));
    if (results.empty()) {
      lines.push_back(In(kDim, "  (none yet)"));
    }
    for (std::size_t n = 0; n < std::min(kResults, results.size()); ++n) {
      const Ran& one = *results[results.size() - 1 - n];
      std::string more = one.firstBeat ? std::format(" first difference at beat {}", *one.firstBeat) : "";
      more += one.verdict != "pass" && one.verdict != "desync" && !one.note.empty() ? "  " + one.note : "";
      lines.push_back(
        std::format(
          "  {}  {} {}  game {}  wall {}{}",
          one.finished.size() > 11 ? one.finished.substr(11) : "",
          In(ColourOf(one.verdict), std::format("{:<10}", one.verdict)),
          one.replay,
          Clock(one.gameSeconds),
          Clock(one.wallSeconds),
          more
        )
      );
    }

    lines.emplace_back();
    lines.push_back(In(kBold, "LOG"));
    const std::size_t room = height > lines.size() + 6 ? height - lines.size() - 3 : 3;
    for (const std::string& line : LogOf(home, room)) {
      lines.push_back(In(kDim, "  " + line));
    }

    // ---- The keys ----
    const std::array<std::pair<const char*, std::string>, 9> keys = {{
      {"+/-", "instances"},
      {"p", "pause"},
      {"r", "go on"},
      {"f", "fetch 10"},
      {"a", control.autoFetch ? "auto-fetch on" : "auto-fetch off"},
      {"m", std::format("switch to {}", modeName(!config.headless))},
      {"s", "stop after these"},
      {"k", "end them now"},
      {"q", "quit"},
    }};
    Words named;
    for (const auto& [key, what] : keys) {
      named.push_back(In(kBold, std::format("[{}]", key)) + ' ' + what);
    }
    const std::size_t most = height > 4 ? height - 3 : 1; // the keys are seen in a low window too
    if (lines.size() > most) {
      lines.resize(most);
    }
    lines.emplace_back();
    lines.push_back(Join(named, "  ") + (message.empty() ? "" : "   " + In(kYellow, message)));

    std::string screen =
      std::format("\x1b]0;FAF parity {}/{}{}\x07\x1b[H", done, ready, control.paused ? " PAUSED" : "");
    for (const std::string& line : lines) {
      screen += Fit(line, width - 1) + "\x1b[K\n";
    }
    return screen + "\x1b[J";
  }
} // namespace scfa::replays
