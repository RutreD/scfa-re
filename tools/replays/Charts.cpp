// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/908
#include "Commands.h"
#include "Files.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <span>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kAbout =
      R"(The charts of the README and of docs/development/RETAIL_REPLAY_PARITY.md, from the report of a whole run.

The report has each replay's verdict, players and length. Why a checksum differs is found out by hand, so the causes come
from tools/parity-data/parity_chart.json: write the run and its causes there first. A list that doesn't add up to the
desyncs of the report is refused. Each chart is written twice, for the light and the dark theme of GitHub.

  gh run download <run id> -R Draiget/scfa-re -n report -D <folder>)";

    constexpr std::array kOptions = {
      Option{"--report", Option::Takes::Word, true, "report.json of a run"},
      Option{"--data", Option::Takes::Word, false, "the causes; tools/parity-data/parity_chart.json"},
      Option{"--out", Option::Takes::Word, false, "the folder for the charts; docs/images"},
    };

    // ---- Numbers ----

    /**
     * 43,091
     */
    std::string Grouped(
      long long number
    )
    {
      std::string text = std::to_string(number);
      for (auto at = std::ssize(text) - 3; at > 0; at -= 3) {
        text.insert(static_cast<std::size_t>(at), 1, ',');
      }
      return text;
    }

    double Share(
      double count,
      double total
    )
    {
      if (total == 0) {
        throw Failure("a part of the charts has no replay: they show a whole run, in which some did not pass");
      }
      return count / total;
    }

    std::string Percent(
      long long count,
      long long total,
      int digits = 2
    )
    {
      return std::format("{:.{}f} %", Share(100.0 * static_cast<double>(count), static_cast<double>(total)), digits);
    }

    // ---- Drawing ----

    struct Theme
    {
      std::string_view name;
      std::string_view ink;
      std::string_view muted;
      std::string_view grid;
      std::string_view wash;
      std::string_view pass;
      std::string_view runner;
      std::string_view desync;
      std::string_view blue;
      std::string_view orange;
      std::string_view aqua;
      std::string_view yellow;

      /**
       * The colour of a cause, by its name in the file.
       */
      [[nodiscard]] std::string_view Named(
        std::string_view colour
      ) const
      {
        const std::array<std::pair<std::string_view, std::string_view>, 4> all = {
          {{"blue", blue}, {"orange", orange}, {"aqua", aqua}, {"yellow", yellow}}
        };
        const auto found = std::ranges::find(all, colour, &std::pair<std::string_view, std::string_view>::first);
        if (found == all.end()) {
          throw Failure(std::format("a cause has the color '{}': there are blue, orange, aqua and yellow", colour));
        }
        return found->second;
      }
    };

    constexpr std::array kThemes = {
      Theme{
        .name = "light",
        .ink = "#1f2328",
        .muted = "#59636e",
        .grid = "#d1d9e0",
        .wash = "#1f2328",
        .pass = "#1a7f37",
        .runner = "#6e7681",
        .desync = "#6250d6",
        .blue = "#2a78d6",
        .orange = "#eb6834",
        .aqua = "#1baf7a",
        .yellow = "#eda100",
      },
      Theme{
        .name = "dark",
        .ink = "#e6edf3",
        .muted = "#9198a1",
        .grid = "#3d444d",
        .wash = "#e6edf3",
        .pass = "#238636",
        .runner = "#6e7681",
        .desync = "#9085e9",
        .blue = "#3987e5",
        .orange = "#d95926",
        .aqua = "#199e70",
        .yellow = "#c98500",
      },
    };

    std::string Escaped(
      std::string_view text
    )
    {
      std::string out;
      for (const char letter : text) {
        out += letter == '&' ? "&amp;" : letter == '<' ? "&lt;" : letter == '>' ? "&gt;" : std::string(1, letter);
      }
      return out;
    }

    /**
     * How a text stands: its size, whether it is bold, and what of it is at its place.
     */
    struct Style
    {
      int size = 13;
      bool bold = false;
      std::string_view anchor = ""; ///< middle or end; else its start
    };

    class Svg
    {
    public:
      Svg(
        int width,
        int height,
        std::string_view title,
        std::string_view about
      )
        : parts_{
            std::format(
              R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}" role="img" )"
              R"(font-family="system-ui, -apple-system, 'Segoe UI', Helvetica, Arial, sans-serif">)",
              width,
              height
            ),
            std::format("<title>{}</title>", Escaped(title)),
            std::format("<desc>{}</desc>", Escaped(about)),
          }
      {}

      void Text(
        double x,
        double y,
        std::string_view text,
        std::string_view fill,
        const Style& style = {}
      )
      {
        parts_.push_back(
          std::format(
            R"(<text x="{:.1f}" y="{:.1f}" font-size="{}" fill="{}"{}{}>{}</text>)",
            x,
            y,
            style.size,
            fill,
            style.bold ? R"( font-weight="600")" : "",
            style.anchor.empty() ? "" : std::format(R"( text-anchor="{}")", style.anchor),
            Escaped(text)
          )
        );
      }

      void Rectangle(
        double x,
        double y,
        double width,
        double height,
        std::string_view fill,
        double radius = 4
      )
      {
        parts_.push_back(
          std::format(
            R"(<rect x="{:.2f}" y="{:.2f}" width="{:.2f}" height="{:.2f}" rx="{:.2f}" fill="{}"/>)",
            x,
            y,
            width,
            height,
            std::min(radius, width / 2),
            fill
          )
        );
      }

      /**
       * The end of a bar: round where the bar ends, and square at the line that it starts from.
       */
      void BarEnd(
        double x,
        double y,
        double width,
        double height,
        std::string_view fill
      )
      {
        const double radius = std::min(4.0, width);
        parts_.push_back(
          std::format(
            R"(<path d="M{0:.2f} {1:.2f}h{2:.2f}q{3:.2f} 0 {3:.2f} {3:.2f}v{4:.2f}q0 {3:.2f} {5:.2f} {3:.2f}h{6:.2f}z" )"
            R"(fill="{7}"/>)",
            x,
            y,
            width - radius,
            radius,
            height - 2 * radius,
            -radius,
            -(width - radius),
            fill
          )
        );
      }

      void Line(
        double x1,
        double y1,
        double x2,
        double y2,
        std::string_view stroke
      )
      {
        parts_.push_back(
          std::format(R"(<line x1="{:.1f}" y1="{:.1f}" x2="{:.1f}" y2="{:.1f}" stroke="{}"/>)", x1, y1, x2, y2, stroke)
        );
      }

      void Shade(
        std::span<const std::pair<double, double>> corners,
        std::string_view fill
      )
      {
        Words points;
        std::ranges::transform(corners, std::back_inserter(points), [](const auto& corner) {
          return std::format("{:.1f},{:.1f}", corner.first, corner.second);
        });
        parts_.push_back(
          std::format(R"(<polygon points="{}" fill="{}" fill-opacity="0.08"/>)", Join(points, " "), fill)
        );
      }

      [[nodiscard]] std::string Whole() const
      {
        return Join(parts_, "\n") + "\n</svg>\n";
      }

    private:
      Words parts_;
    };

    struct Block
    {
      long long count = 0;
      std::string_view fill;
      std::string label; ///< written on it when there is room
    };

    struct Span
    {
      double x = 0;
      double width = 0;
    };

    /**
     * One whole as a bar of blocks. Returns where each block is.
     */
    std::vector<Span> DrawBlocks(
      Svg& svg,
      double width,
      double y,
      double height,
      const std::vector<Block>& blocks
    )
    {
      constexpr int kGap = 2;
      long long total = 0;
      for (const Block& block : blocks) {
        total += block.count;
      }
      const double usable = width - static_cast<double>(kGap * (std::ssize(blocks) - 1));
      std::vector<Span> spans;
      double x = 0;
      for (const Block& block : blocks) {
        const double wide = Share(usable * static_cast<double>(block.count), static_cast<double>(total));
        svg.Rectangle(x, y, wide, height, block.fill);
        if (!block.label.empty() && static_cast<double>(block.label.size() * 8 + 16) < wide) {
          svg.Text(x + 8, y + height / 2 + 5, block.label, "#ffffff", {14, true});
        }
        spans.push_back({x, wide});
        x += wide + kGap;
      }
      return spans;
    }

    // ---- The numbers of a run ----

    struct Counts
    {
      long long pass = 0;
      long long desync = 0;
      long long timeout = 0;
      long long crash = 0;
      long long error = 0;
      long long played = 0; ///< with the errors
    };

    /**
     * The replays of one line of a chart: those with as many players, or as long a game.
     */
    struct Row
    {
      std::string label;
      long long desync = 0;
      long long runner = 0;
      long long total = 0;
    };

    struct Cause
    {
      std::string label;
      long long count = 0;
      std::string color;
    };

    /**
     * What a person wrote about the run.
     */
    struct About
    {
      std::string run;
      std::string commit;
      std::string build;
      std::string dates;
      std::string causesAsOf;
      std::vector<Cause> causes;
    };

    std::string Word(
      const JsonNode& object,
      const std::string& name
    )
    {
      (void)Need(object, name);
      return object.String(name);
    }

    About ReadAbout(
      const fs::path& path
    )
    {
      const JsonNode data = LoadJson(path);
      About about{
        .run = Word(data, "run"),
        .commit = Word(data, "commit"),
        .build = Word(data, "build"),
        .dates = Word(data, "dates"),
        .causesAsOf = Word(data, "causes_as_of"),
        .causes = {},
      };
      for (const JsonNode& cause : Need(data, "desync_causes").items) {
        about.causes.push_back({Word(cause, "label"), WholeIn(cause, "count"), Word(cause, "color")});
      }
      return about;
    }

    std::size_t RowOfPlayers(
      long long players
    )
    {
      if (players < 2) {
        throw Failure(std::format("the report has a game with {} players", players));
      }
      return players <= 4 ? static_cast<std::size_t>(players - 2)
        : players <= 7    ? 3
        : players == 8    ? 4
        : players <= 11   ? 5
                          : 6;
    }

    std::size_t RowOfLength(
      long long beats
    )
    {
      constexpr std::array<int, 6> kMinutes = {10, 20, 30, 45, 60, 90}; // a minute has 600 beats
      return static_cast<std::size_t>(std::ranges::count_if(kMinutes, [beats](int minutes) {
        return beats >= minutes * 600LL;
      }));
    }

    void Count(
      Row& row,
      const std::string& verdict
    )
    {
      row.desync += verdict == "desync" ? 1 : 0;
      row.runner += verdict == "timeout" || verdict == "crash" ? 1 : 0;
      ++row.total;
    }

    // ---- The charts ----

    constexpr int kWidth = 880;

    /**
     * All replays that were played, and below them, larger, the ones that did not pass.
     */
    std::string Overview(
      const Theme& theme,
      const About& about,
      const Counts& counts
    )
    {
      const long long failed = counts.played - counts.pass;
      const long long runner = failed - counts.desync;
      const std::string title = std::format(
        "{} of {} vault replays match every recorded checksum ({})",
        Grouped(counts.pass),
        Grouped(counts.played),
        Percent(counts.pass, counts.played)
      );
      Words causes;
      for (const Cause& cause : about.causes) {
        causes.push_back(std::format("{}: {}", cause.label, cause.count));
      }
      Svg svg(
        kWidth,
        286,
        title,
        std::format(
          "{} did not pass: {}, and {} CI runner failures.", Grouped(failed), Join(causes, ", "), Grouped(runner)
        )
      );
      svg.Text(0, 20, title, theme.ink, {18, true});
      svg.Text(
        0,
        42,
        std::format(
          "CI run {}, commit {}, {}, {}. Causes as of {}.",
          about.run,
          about.commit,
          about.build,
          about.dates,
          about.causesAsOf
        ),
        theme.muted
      );

      constexpr int kTop = 58;
      constexpr int kBottom = 128;
      constexpr int kHeight = 28;
      const std::vector<Span> all = DrawBlocks(
        svg,
        kWidth,
        kTop,
        kHeight,
        {{counts.pass,
          theme.pass,
          std::format("Pass: {} ({})", Grouped(counts.pass), Percent(counts.pass, counts.played))},
         {failed, theme.ink, ""}}
      );
      const auto [x, wide] = all[1];
      const std::array<std::pair<double, double>, 4> larger = {
        {{x, kTop + kHeight + 1}, {x + wide, kTop + kHeight + 1}, {kWidth, kBottom - 2}, {0, kBottom - 2}}
      };
      svg.Shade(larger, theme.wash);
      svg.Text(
        0,
        kTop + kHeight + 21,
        std::format("The {} that did not pass ({})", Grouped(failed), Percent(failed, counts.played)),
        theme.ink,
        {13, true}
      );

      std::vector<Block> blocks;
      for (const Cause& cause : about.causes) {
        blocks.push_back({cause.count, theme.Named(cause.color), std::to_string(cause.count)});
      }
      blocks.push_back({runner, theme.runner, std::to_string(runner)});
      const std::vector<Span> spans = DrawBlocks(svg, kWidth, kBottom, kHeight, blocks);

      // What each group of blocks adds up to.
      double y = kBottom + kHeight + 8;
      const auto group = [&](double start, double end, const std::string& label) {
        svg.Line(start + 1, y, end - 1, y, theme.grid);
        svg.Line(start + 1, y - 4, start + 1, y, theme.grid);
        svg.Line(end - 1, y - 4, end - 1, y, theme.grid);
        svg.Text((start + end) / 2, y + 17, label, theme.ink, {13, true, "middle"});
      };
      const Span& lastCause = spans[spans.size() < 2 ? 0 : spans.size() - 2];
      group(
        spans.front().x,
        lastCause.x + lastCause.width,
        std::format("{} with a differing checksum ({})", counts.desync, Percent(counts.desync, counts.played))
      );
      group(spans.back().x, kWidth, std::format("{} CI runner failures ({})", runner, Percent(runner, counts.played)));

      y += 40;
      const auto legend = [&](const std::string& label, std::string_view fill) {
        svg.Rectangle(0, y - 10, 11, 11, fill, 2);
        svg.Text(18, y, label, theme.muted);
        y += 19;
      };
      for (std::size_t n = 0; n < causes.size(); ++n) {
        legend(causes[n], theme.Named(about.causes[n].color));
      }
      legend(
        std::format(
          "CI runner: {} timeouts, {} map extraction crashes, {} maps not on FAF's server",
          counts.timeout,
          counts.crash,
          counts.error
        ),
        theme.runner
      );
      return svg.Whole();
    }

    /**
     * The share of each row that did not pass. Every bar has its number, so there is only the line that they start
     * from; all have one scale, 200 px for 10 %. Returns where it ends.
     */
    int DrawPanel(
      Svg& svg,
      const Theme& theme,
      int left,
      int top,
      const std::string& title,
      const std::vector<Row>& rows
    )
    {
      constexpr int kLabels = 104;
      constexpr int kBar = 200;
      constexpr int kStep = 25;
      constexpr int kPanel = 420;
      const int first = top + 24;
      const int bottom = first + kStep * static_cast<int>(rows.size());
      svg.Text(left, top, title, theme.ink, {14, true});
      svg.Text(left + kPanel, top, "Replays", theme.muted, {12, false, "end"});
      svg.Line(left + kLabels, first - 6, left + kLabels, bottom - 6, theme.grid);
      int y = first;
      for (const Row& row : rows) {
        svg.Text(left, y + 10, row.label, theme.ink);
        const double x = left + kLabels;
        const auto wide = [&](long long count) {
          return kBar * Share(100.0 * static_cast<double>(count), static_cast<double>(row.total)) / 10;
        };
        const double desync = wide(row.desync);
        const double runner = wide(row.runner);
        if (row.desync != 0 && row.runner != 0) {
          svg.Rectangle(x, y, desync, 13, theme.desync, 0);
          svg.BarEnd(x + desync + 2, y, std::max(runner, 1.0), 13, theme.runner);
        } else if (row.desync != 0) {
          svg.BarEnd(x, y, desync, 13, theme.desync);
        } else if (row.runner != 0) {
          svg.BarEnd(x, y, runner, 13, theme.runner);
        }
        svg.Text(
          x + desync + runner + (row.desync != 0 && row.runner != 0 ? 6 : 4),
          y + 10,
          Percent(row.desync + row.runner, row.total, 1),
          theme.ink,
          {12, true}
        );
        svg.Text(left + kPanel, y + 10, Grouped(row.total), theme.muted, {12, false, "end"});
        y += kStep;
      }
      return bottom;
    }

    std::string Breakdown(
      const Theme& theme,
      const About& about,
      const std::vector<Row>& players,
      const std::vector<Row>& lengths,
      const std::string& skipped
    )
    {
      const std::string title = "Replays that did not pass, by player count and game length";
      Words each;
      for (const std::vector<Row>* const rows : {&players, &lengths}) {
        for (const Row& row : *rows) {
          each.push_back(
            std::format("{}: {} of {}", row.label, Percent(row.desync + row.runner, row.total, 1), row.total)
          );
        }
      }
      Svg svg(kWidth, 318, title, Join(each, "; ")); // room for 7 rows in each panel and the note under them
      svg.Text(0, 20, title, theme.ink, {18, true});
      svg.Text(
        0,
        42,
        std::format("CI run {}, commit {}, before the fixes. Share of each row's replays.", about.run, about.commit),
        theme.muted
      );
      svg.Rectangle(0, 56, 11, 11, theme.desync, 2);
      svg.Text(18, 66, "Checksum mismatch", theme.muted);
      svg.Rectangle(150, 56, 11, 11, theme.runner, 2);
      svg.Text(168, 66, "CI runner failure", theme.muted);
      const int left = DrawPanel(svg, theme, 0, 96, "By player count", players);
      const int right = DrawPanel(svg, theme, 460, 96, "By game length", lengths);
      svg.Text(0, std::max(left, right) + 14, skipped, theme.muted, {12});
      return svg.Whole();
    }
  } // namespace

  int ChartsCommand(
    const Words& words
  )
  {
    const Options options("charts", kAbout, kOptions, words);
    const JsonNode report = LoadJson(PathOf(options.Get("--report")));
    const fs::path data =
      options.Has("--data") ? PathOf(options.Get("--data")) : InCheckout("tools/parity-data/parity_chart.json");
    const About about = ReadAbout(data);

    std::vector<Row> players;
    for (const char* const label :
         {"2 players", "3 players", "4 players", "5–7 players", "8 players", "9–11 players", "12+ players"}) {
      players.push_back({.label = label});
    }
    std::vector<Row> lengths;
    for (const char* const label :
         {"Under 10 min", "10–20 min", "20–30 min", "30–45 min", "45–60 min", "60–90 min", "90 min or more"}) {
      lengths.push_back({.label = label});
    }
    Counts counts;
    long long withoutLength = 0;
    for (const JsonNode& one : Need(report, "replays").items) {
      std::string verdict = Word(one, "verdict");
      if (verdict == "expected-desync") {
        verdict = "desync"; // the file splits them by their cause
      }
      if (verdict == "error") {
        // One that a cancelled run never reached was not tried.
        counts.error += one.String("why").starts_with("no result from shard") ? 0 : 1;
        continue;
      }
      long long* const number = verdict == "pass" ? &counts.pass
        : verdict == "desync"                     ? &counts.desync
        : verdict == "timeout"                    ? &counts.timeout
        : verdict == "crash"                      ? &counts.crash
                                                  : nullptr;
      if (number == nullptr) {
        continue;
      }
      ++*number;
      ++counts.played;
      Count(players[RowOfPlayers(WholeIn(one, "players"))], verdict);
      if (Says(one.Get("length"))) {
        Count(lengths[RowOfLength(WholeIn(one, "length"))], verdict);
      } else {
        ++withoutLength;
      }
    }
    counts.played += counts.error;

    long long listed = 0;
    for (const Cause& cause : about.causes) {
      listed += cause.count;
    }
    if (listed != counts.desync) {
      throw Failure(std::format("{} lists {} desyncs, the report has {}", TextOf(data), listed, counts.desync));
    }

    const std::string skipped = std::format(
      "Not shown: {} replays whose map was missing, so they never loaded. The game length rows also leave out {} "
      "with no recorded length.",
      counts.error,
      withoutLength
    );
    const fs::path out = options.Has("--out") ? PathOf(options.Get("--out")) : InCheckout("docs/images");
    for (const Theme& theme : kThemes) {
      Save(out / std::format("parity-overview-{}.svg", theme.name), Overview(theme, about, counts));
      Save(
        out / std::format("parity-breakdown-{}.svg", theme.name), Breakdown(theme, about, players, lengths, skipped)
      );
    }

    Say(
      std::format(
        "pass {}, desync {}, timeout {}, crash {}, error {}, played {}",
        counts.pass,
        counts.desync,
        counts.timeout,
        counts.crash,
        counts.error,
        counts.played
      )
    );
    for (const std::vector<Row>* const rows : {&players, &lengths}) {
      for (const Row& row : *rows) {
        Say(
          std::format(
            "{:<16} desync {:4}  runner {:4}  of {:5}  not passed {}",
            row.label,
            row.desync,
            row.runner,
            row.total,
            Percent(row.desync + row.runner, row.total, 1)
          )
        );
      }
    }
    return 0;
  }
} // namespace scfa::replays
