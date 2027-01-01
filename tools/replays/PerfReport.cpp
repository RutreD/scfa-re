// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/908
#include "Commands.h"
#include "Files.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kAbout =
      R"(The speed of a run that was played with `shard --perf`, one replay at a time in each job.

Reads every results.jsonl under --results and writes perf.md (also to the summary of a job at GitHub), perf.json,
perf.csv and perf.html (charts with a mark for each replay, and a table of all). With --base, another run's results such
as those of the commit before, the replays that both played are compared.

For each replay (tools/replays/Measure.h): wall seconds, sim seconds (the beats' times added up), game seconds (ten beats
each), the beat's mean / p50 / p95 / p99 / p99.9 / max in ms, the beats without a collection of Lua's memory
(other_p50 and other_p99), the collections (count, sum, mean, p99), the processor's seconds, the most memory, the page
faults. The computers of the jobs differ in speed: compare inside one run, or two runs over many replays.)";

    constexpr std::array kOptions = {
      Option{"--results", Option::Takes::Word, true, "the folder with the shards' results"},
      Option{"--out", Option::Takes::Word, true, "the folder for the report"},
      Option{"--title", Option::Takes::Word, false, "its first line"},
      Option{"--label", Option::Takes::Word, false, "what to call this run"},
      Option{"--base", Option::Takes::Word, false, "the results of the run to compare with"},
      Option{"--base-label", Option::Takes::Word, false, "what to call that one"},
    };

    /**
     * What perf.csv and the table have of a replay.
     */
    constexpr std::array kColumns = {
      "id",           "players",      "map",         "m28",    "verdict",    "wall_s",    "game_s",   "sim_s",
      "speed",        "beats",        "mean_ms",     "p50_ms", "p95_ms",     "p99_ms",    "p999_ms",  "max_ms",
      "other_p50_ms", "other_p99_ms", "collections", "gc_s",   "gc_mean_ms", "gc_p99_ms", "gc_share", "user_s",
      "sys_s",        "peak_rss_mb",  "minflt",      "majflt", "cpu",
    };

    /**
     * What perf.md compares, by the median of the replays.
     */
    constexpr std::array<std::pair<const char*, const char*>, 7> kMeasures = {{
      {"speed", "speed (game s / sim s)"},
      {"p50_ms", "median beat (ms)"},
      {"p99_ms", "p99 beat (ms)"},
      {"p999_ms", "p99.9 beat (ms)"},
      {"other_p99_ms", "p99 beat outside collections (ms)"},
      {"gc_mean_ms", "Lua collection (ms)"},
      {"peak_rss_mb", "peak memory (MB)"},
    }};

    constexpr std::string_view kStyle = R"(
.viz-root{color-scheme:light;--surface-1:#fff;--text-primary:#191919;--text-secondary:#666;--grid:#e6e6e6;
 --series-1:#257de0;--series-2:#f47230;font:14px/1.45 system-ui,sans-serif;color:var(--text-primary);
 background:var(--surface-1);max-width:820px;margin:24px auto;padding:0 16px}
@media (prefers-color-scheme:dark){:root:where(:not([data-theme="light"])) .viz-root{color-scheme:dark;
 --surface-1:#191919;--text-primary:#efefef;--text-secondary:#9c9c9c;--grid:#333;--series-1:#338ced;--series-2:#e76624}}
body{margin:0;background:var(--surface-1)}
figure{margin:20px 0}figcaption{font-weight:600;margin-bottom:4px}
svg{width:100%;height:auto}.grid{stroke:var(--grid);stroke-width:1}.axis{fill:var(--text-secondary);font-size:11px}
.run{fill:var(--series-1);stroke:var(--surface-1);stroke-width:2}.base{fill:none;stroke:var(--series-2);stroke-width:2}
.hit{fill:transparent}.hit:hover{fill:var(--grid);opacity:.35}
.key span{display:inline-block;width:10px;height:10px;border-radius:50%;margin:0 4px 0 12px;vertical-align:-1px}
table{border-collapse:collapse;font-size:12px;width:100%}td,th{padding:3px 6px;border-bottom:1px solid var(--grid);
 text-align:right}th{color:var(--text-secondary);font-weight:600}td:first-child,th:first-child{text-align:left}
.tiles{display:flex;gap:24px;flex-wrap:wrap;margin:12px 0}.tile b{display:block;font-size:22px}.tile{color:var(--text-secondary)}
)";

    /**
     * The timed replays of a run, by id.
     */
    using Rows = std::map<long long, JsonNode>;

    const JsonNode& Of(
      const JsonNode& row,
      const std::string& name
    )
    {
      static const JsonNode kNone;
      const JsonNode* const value = row.Get(name);
      return value != nullptr ? *value : kNone;
    }

    /**
     * Whether it was measured, and so is written with a point; a count is not.
     */
    bool IsMeasured(
      const JsonNode& value
    )
    {
      return value.kind == JsonNode::Kind::Number && value.text.find_first_of(".eE") != std::string::npos;
    }

    std::string Shown(
      const JsonNode& value,
      int digits = 2
    )
    {
      return IsMeasured(value)                 ? std::format("{:.{}f}", value.number, digits)
        : value.kind == JsonNode::Kind::Null   ? "-"
        : value.kind == JsonNode::Kind::String ? value.text
                                               : online::ToJson(value);
    }

    std::string Escaped(
      std::string_view text
    )
    {
      std::string out;
      for (const char letter : text) {
        switch (letter) {
        case '&':
          out += "&amp;";
          break;
        case '<':
          out += "&lt;";
          break;
        case '>':
          out += "&gt;";
          break;
        case '"':
          out += "&quot;";
          break;
        case '\'':
          out += "&#x27;";
          break;
        default:
          out += letter;
        }
      }
      return out;
    }

    Rows TimedIn(
      const fs::path& folder
    )
    {
      Rows rows;
      for (const fs::path& path : FilesNamed(folder, "results.jsonl")) {
        for (const JsonNode& result : LoadJsonLines(path)) {
          // Only what was played to its end with every checksum the same: another one stops early, and the beats that
          // it did play would move the medians.
          const JsonNode* const perf = result.Get("perf");
          if (!Says(perf) || !Says(perf->Get("beats")) || result.String("verdict") != "pass") {
            continue;
          }
          JsonNode row = Object({});
          for (const char* const name : {"id", "players", "map", "m28", "verdict", "wall_s", "game_s"}) {
            Set(row, name, Of(result, name));
          }
          for (const auto& [name, value] : perf->members) {
            if (value.kind != JsonNode::Kind::Array) {
              Set(row, name, value);
            }
          }
          const double game = Need(*perf, "beats").number / 10.0;
          const double sim = perf->Number("sim_s");
          const double collecting = perf->Number("gc_s");
          Set(row, "quarter_mean_ms", Of(*perf, "quarter_mean_ms"));
          Set(row, "game_s", Real(game));
          Set(row, "speed", sim != 0 ? Rounded(game / sim, 2) : JsonNode{});
          Set(row, "gc_share", collecting != 0 && sim != 0 ? Rounded(collecting / sim, 4) : JsonNode{});
          rows[WholeIn(result, "id")] = std::move(row);
        }
      }
      return rows;
    }

    /**
     * Null when there is no value.
     */
    JsonNode MedianOf(
      std::vector<JsonNode> values
    )
    {
      std::erase_if(values, [](const JsonNode& value) {
        return value.kind == JsonNode::Kind::Null;
      });
      if (values.empty()) {
        return {};
      }
      std::ranges::stable_sort(values, {}, &JsonNode::number);
      const std::size_t half = values.size() / 2;
      return values.size() % 2 != 0 ? values[half] : Real((values[half - 1].number + values[half].number) / 2);
    }

    JsonNode MedianOf(
      const Rows& rows,
      const std::string& name
    )
    {
      std::vector<JsonNode> values;
      std::ranges::transform(rows, std::back_inserter(values), [&](const auto& row) {
        return Of(row.second, name);
      });
      return MedianOf(std::move(values));
    }

    // ---- perf.csv ----

    std::string Cell(
      const JsonNode& value
    )
    {
      const std::string text = value.kind == JsonNode::Kind::Null ? ""
        : value.kind == JsonNode::Kind::String                    ? value.text
                                                                  : online::ToJson(value);
      if (text.find_first_of(",\"\r\n") == std::string::npos) {
        return text;
      }
      std::string quoted = "\"";
      for (const char letter : text) {
        quoted += std::string(letter == '"' ? 2 : 1, letter);
      }
      return quoted + '"';
    }

    std::string TableOf(
      const Rows& rows
    )
    {
      std::string text = Join({kColumns.begin(), kColumns.end()}, ",") + "\r\n";
      for (const auto& [_, row] : rows) {
        Words cells;
        std::ranges::transform(kColumns, std::back_inserter(cells), [&](const char* name) {
          return Cell(Of(row, name));
        });
        text += Join(cells, ",") + "\r\n";
      }
      return text;
    }

    // ---- perf.md ----

    /**
     * A measure of the replays that both runs timed, and by how much it changed: the median of each one's change.
     */
    std::string Compared(
      const Rows& rows,
      const Rows& base,
      const std::string& name,
      const std::string& about
    )
    {
      std::vector<JsonNode> mine;
      std::vector<JsonNode> theirs;
      std::vector<JsonNode> ratios;
      for (const auto& [id, row] : rows) {
        const auto other = base.find(id);
        const JsonNode& value = Of(row, name);
        if (other == base.end() || value.kind == JsonNode::Kind::Null || !Says(&Of(other->second, name))) {
          continue;
        }
        mine.push_back(value);
        theirs.push_back(Of(other->second, name));
        ratios.push_back(Real(value.number / theirs.back().number));
      }
      const std::string change = ratios.empty()
        ? "-"
        : std::format("{:+.1f} % ({} replays, median of ratios)", 100 * (MedianOf(ratios).number - 1), ratios.size());
      return std::format(
        "| {} (median of replays) | {} | {} | {} |", about, Shown(MedianOf(mine)), Shown(MedianOf(theirs)), change
      );
    }

    std::string TextOf(
      const Options& options,
      const Rows& rows,
      const Rows& base
    )
    {
      const bool compares = !base.empty();
      Words lines = {
        "## " + options.Get("--title", "Replay speed"),
        "",
        std::format("| Measure | {} |", options.Get("--label", "this run")) +
          (compares ? std::format(" {} | change |", options.Get("--base-label", "base")) : ""),
        compares ? "|---|---|---|---|" : "|---|---|",
      };
      for (const auto& [name, about] : kMeasures) {
        lines.push_back(
          compares ? Compared(rows, base, name, about)
                   : std::format("| {} (median of replays) | {} |", about, Shown(MedianOf(rows, name)))
        );
      }
      lines.append_range(
        Words{
          "",
          std::format("{} replays timed; per replay in perf.csv / perf.html (artifact).", rows.size()),
          "",
        }
      );

      // The computers of the jobs differ: times from two processors say nothing about each other.
      std::vector<std::pair<std::string, int>> processors;
      for (const auto& [_, row] : rows) {
        if (const std::string own = row.String("cpu"); !own.empty()) {
          const auto known = std::ranges::find(processors, own, &std::pair<std::string, int>::first);
          ++(known == processors.end() ? processors.emplace_back(own, 0) : *known).second;
        }
      }
      if (!processors.empty()) {
        std::ranges::stable_sort(processors, std::greater{}, &std::pair<std::string, int>::second);
        Words each;
        std::ranges::transform(processors, std::back_inserter(each), [](const auto& one) {
          return std::format("{} ({})", one.first, one.second);
        });
        lines.append_range(Words{"Runner CPUs: " + Join(each, ", "), ""});
      }
      return Join(lines, "\n");
    }

    // ---- perf.html ----

    struct Chart
    {
      const char* title;
      const char* unit;
      const char* name; ///< of the measure
      bool byTens;      ///< each step of the axis is that many times the one before
    };

    constexpr std::array kCharts = {
      Chart{"Speed: game seconds per second of sim time", "game s / sim s", "speed", false},
      Chart{"Median beat time", "ms", "p50_ms", true},
      Chart{"p99 beat time", "ms", "p99_ms", true},
      Chart{"Lua collection, mean per collection", "ms", "gc_mean_ms", true},
      Chart{"Peak resident memory", "MB", "peak_rss_mb", false},
    };

    /**
     * A dot for each replay, sorted by its value; the other run's value as a ring.
     */
    std::string Drawn(
      const Chart& chart,
      const Rows& rows,
      const Rows& base
    )
    {
      struct Mark
      {
        const JsonNode* row;
        const JsonNode* value;
        const JsonNode* before; ///< null when the other run didn't time it
      };
      std::vector<Mark> marks;
      std::vector<JsonNode> values;
      for (const auto& [id, row] : rows) {
        const JsonNode& value = Of(row, chart.name);
        if (value.kind == JsonNode::Kind::Null) {
          continue;
        }
        const auto other = base.find(id);
        const JsonNode* const before = other == base.end() ? nullptr : &Of(other->second, chart.name);
        marks.push_back({&row, &value, before != nullptr && before->kind != JsonNode::Kind::Null ? before : nullptr});
        values.push_back(value);
        if (marks.back().before != nullptr) {
          values.push_back(*before);
        }
      }
      if (marks.empty()) {
        return "";
      }
      std::ranges::stable_sort(marks, {}, [](const Mark& mark) {
        return mark.value->number;
      });

      constexpr int kWidth = 760;
      constexpr int kHeight = 230;
      constexpr int kLeft = 56;
      constexpr int kRight = 12;
      constexpr int kTop = 28;
      constexpr int kBottom = 26;
      constexpr int kAcross = kWidth - kLeft - kRight;
      constexpr int kDown = kHeight - kTop - kBottom;
      const auto count = static_cast<double>(marks.size());

      const JsonNode low = *std::ranges::min_element(values, {}, &JsonNode::number);
      JsonNode high = *std::ranges::max_element(values, {}, &JsonNode::number);
      if (low.number == high.number) {
        high = IsMeasured(low) ? Real(low.number + 1) : Whole(static_cast<long long>(low.number) + 1);
      }
      const JsonNode middle =
        Real(chart.byTens ? std::pow(low.number * high.number, 0.5) : (low.number + high.number) / 2);
      const auto placed = [&](double value) {
        return chart.byTens ? std::log10(std::max(value, 1e-6)) : value;
      };
      const double first = placed(low.number) - 0.04 * (placed(high.number) - placed(low.number));
      const double last = placed(high.number) + 0.04 * (placed(high.number) - placed(low.number));
      const auto y = [&](double value) {
        return kTop + kDown * (1 - (placed(value) - first) / (last - first));
      };
      const auto x = [&](std::size_t at) {
        return kLeft + kAcross * (static_cast<double>(at) + 0.5) / count;
      };

      Words out = {std::format(
        R"(<figure><figcaption>{0}</figcaption><svg viewBox="0 0 {1} {2}" role="img" aria-label="{0}">)",
        Escaped(chart.title),
        kWidth,
        kHeight
      )};
      for (const JsonNode* const step : std::initializer_list<const JsonNode*>{&low, &middle, &high}) {
        out.push_back(
          std::format(
            R"(<line class="grid" x1="{}" x2="{}" y1="{:.1f}" y2="{:.1f}"/><text class="axis" x="{}" y="{:.1f}" )"
            R"(text-anchor="end">{}</text>)",
            kLeft,
            kWidth - kRight,
            y(step->number),
            y(step->number),
            kLeft - 6,
            y(step->number) + 4,
            Shown(*step, step->number >= 10 ? 1 : 2)
          )
        );
      }
      out.push_back(
        std::format(
          R"(<text class="axis" x="{}" y="{}">{}, one mark per replay, sorted</text>)",
          kLeft,
          kHeight - 6,
          Escaped(chart.unit)
        )
      );
      for (std::size_t at = 0; at < marks.size(); ++at) {
        const auto& [row, value, before] = marks[at];
        std::string tip = std::format(
          "{}: {} {} ({} players, {})",
          Shown(Of(*row, "id")),
          Shown(*value),
          chart.unit,
          Shown(Of(*row, "players")),
          Shown(Of(*row, "map"))
        );
        if (before != nullptr) {
          tip += ", base " + Shown(*before);
          if (before->number != 0) {
            tip += std::format(" ({:+.1f} %)", 100 * (value->number / before->number - 1));
          }
        }
        tip = Escaped(tip);
        if (before != nullptr) {
          out.push_back(
            std::format(
              R"(<circle class="base" cx="{:.1f}" cy="{:.1f}" r="5"><title>{}</title></circle>)",
              x(at),
              y(before->number),
              tip
            )
          );
        }
        out.push_back(
          std::format(
            R"(<circle class="run" cx="{:.1f}" cy="{:.1f}" r="4.5"><title>{}</title></circle>)",
            x(at),
            y(value->number),
            tip
          )
        );
        out.push_back(
          std::format(
            R"(<rect class="hit" x="{:.1f}" y="{}" width="{:.1f}" height="{}"><title>{}</title></rect>)",
            x(at) - kAcross / count / 2,
            kTop,
            kAcross / count,
            kDown,
            tip
          )
        );
      }
      out.emplace_back("</svg></figure>");
      return Join(out, "\n");
    }

    std::string PageOf(
      const Options& options,
      const Rows& rows,
      const Rows& base
    )
    {
      const std::string title = Escaped(options.Get("--title", "Replay speed"));
      const JsonNode share = MedianOf(rows, "gc_share");
      const std::array<std::pair<const char*, std::string>, 5> tiles = {{
        {"replays timed", std::to_string(rows.size())},
        {"median speed (game s per sim s)", Shown(MedianOf(rows, "speed"), 2)},
        {"median beat, median of replays (ms)", Shown(MedianOf(rows, "p50_ms"), 2)},
        {"p99 beat, median of replays (ms)", Shown(MedianOf(rows, "p99_ms"), 1)},
        {"Lua collection share of sim time, median",
         share.kind == JsonNode::Kind::Null ? "-" : std::format("{:.1f}", 100 * share.number)},
      }};
      Words body = {std::format(R"(<div class="viz-root"><h1>{}</h1>)", title), R"(<div class="tiles">)"};
      for (const auto& [about, value] : tiles) {
        body.push_back(std::format(R"(<div class="tile"><b>{}</b>{}</div>)", value, about));
      }
      std::string key = R"HTML(<p class="key"><span style="background:var(--series-1)"></span>)HTML" +
        Escaped(options.Get("--label", "this run"));
      if (!base.empty()) {
        key += R"(<span style="border:2px solid var(--series-2);width:7px;height:7px"></span>)" +
          Escaped(options.Get("--base-label", "base"));
      }
      body.append_range(Words{"</div>", key + "</p>"});
      for (const Chart& chart : kCharts) {
        body.push_back(Drawn(chart, rows, base));
      }

      std::string head = "<h2>All replays</h2><table><tr>";
      for (const char* const name : kColumns) {
        head += std::format("<th>{}</th>", name);
      }
      body.push_back(head + "</tr>");
      for (const auto& [_, row] : rows) {
        std::string line = "<tr>";
        for (const char* const name : kColumns) {
          line += std::format("<td>{}</td>", Escaped(Shown(Of(row, name))));
        }
        body.push_back(line + "</tr>");
      }
      body.emplace_back("</table></div>");
      return std::format(
        R"(<!DOCTYPE html><html><head><meta charset="utf-8"><title>{}</title><style>{}</style></head><body>{}</body></html>)",
        title,
        kStyle,
        Join(body, "\n")
      );
    }
  } // namespace

  int PerfReportCommand(
    const Words& words
  )
  {
    const Options options("perf-report", kAbout, kOptions, words);
    const Rows rows = TimedIn(PathOf(options.Get("--results")));
    const Rows base = options.Has("--base") ? TimedIn(PathOf(options.Get("--base"))) : Rows{};
    std::vector<JsonNode> all;
    std::ranges::transform(rows, std::back_inserter(all), [](const auto& row) {
      return row.second;
    });
    const std::string text = TextOf(options, rows, base);
    const fs::path out = PathOf(options.Get("--out"));
    Save(out / "perf.json", Written(online::JsonArray(std::move(all)), 1));
    Save(out / "perf.csv", TableOf(rows));
    Save(out / "perf.md", text);
    Save(out / "perf.html", PageOf(options, rows, base));
    TellGitHub("GITHUB_STEP_SUMMARY", text + "\n");
    Say(text);
    return 0;
  }
} // namespace scfa::replays
