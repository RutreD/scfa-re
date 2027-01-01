// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Report.h"

#include "Commands.h"
#include "Files.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <numeric>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kAbout =
      R"(Merges the shards' results into one report and judges the run.

Reads every results.jsonl under --results and writes report.json (every replay) and report.md: the counts, every replay
that did not pass with its beat and notes, the games that had split live, the ones that passed with their times, and the
time model that fits this run. report.md also goes to the summary of a job at GitHub.

--after merges an earlier run's results under this run's. --expected lists failures that are no fault of this engine:
such a replay gets the verdict expected-<verdict> and does not count. A desync there names its "beat", the first
mismatch, and one at another beat is new; "any" is for a game whose beat is another at each run. Fails when any other
replay desynced, crashed, stopped early, ran out of time, could not be got ready or got no result from its shard. With --no-fail it never does:
the report is the result, and `regressions` in report.json says what is new.)";

    constexpr std::array kOptions = {
      Option{"--plan", Option::Takes::Word, true, "the run's plan"},
      Option{"--results", Option::Takes::Word, true, "the folder with the shards' results"},
      Option{"--expected", Option::Takes::Word, false, "failures that are no fault of this engine"},
      Option{"--after", Option::Takes::Word, false, "the results of the run that this one finishes"},
      Option{"--out", Option::Takes::Word, true, "the folder for the report"},
      Option{"--title", Option::Takes::Word, false, "its first line"},
      Option{"--no-fail", Option::Takes::Nothing, false, "succeed also with new failures"},
    };

    /**
     * error: the replay could not be got ready, or its job died. What a run meant to play and did not is a failure of
     * the run and no pass. oracle and spy: the checks of a game server's view found something, or said nothing.
     */
    constexpr std::array<std::string_view, 7> kFailures =
      {"desync", "crash", "incomplete", "timeout", "error", "oracle", "spy"};
    constexpr std::array<std::string_view, 3> kNotPlayed = {"unsupported", "not-run", "not-scheduled"};
    const std::string kExpected = "expected-";
    constexpr std::size_t kPassedShown = 500; ///< GitHub cuts a summary at 1 MiB; report.json has all

    /**
     * What a table shows of a value: nothing when there is none.
     */
    std::string Shown(
      const JsonNode* node
    )
    {
      if (node == nullptr) {
        return "";
      }
      return node->kind == JsonNode::Kind::Null ? "None"
        : node->kind == JsonNode::Kind::String  ? node->text
                                                : online::ToJson(*node);
    }

    std::string Row(
      const JsonNode& one
    )
    {
      Words notes;
      if (const JsonNode* const all = one.Get("notes"); all != nullptr) {
        std::ranges::transform(all->items, std::back_inserter(notes), &JsonNode::text);
      }
      std::string detail = one.String("expected_note");
      detail = !detail.empty() ? detail : !notes.empty() ? Join(notes, "; ") : one.String("why");
      const std::string verdict = one.String("verdict");
      if (const JsonNode* const oracle = one.Get("oracle"); verdict == "oracle" && Says(oracle)) {
        detail = std::format(
          "oracle: {} of {} beats' entities differ, spatial {} of {} army-beats; {}",
          WholeIn(*oracle, "differ"),
          WholeIn(*oracle, "beats"),
          WholeIn(*oracle, "spatial_differ"),
          WholeIn(*oracle, "spatial_beats"),
          detail
        );
      }
      if (const JsonNode* const spy = one.Get("spy"); verdict == "spy" && Says(spy)) {
        detail = std::format(
          "spy: {} outside their audience, {} renumbered ids sent raw, {} undecoded, {} guard flags; {}",
          WholeIn(*spy, "outside"),
          WholeIn(*spy, "raw"),
          WholeIn(*spy, "undecoded"),
          WholeIn(*spy, "guard"),
          detail
        );
      }
      std::ranges::replace(detail, '|', '/');
      return std::format(
        "| {} | {} | {} | {}/{} | {} | {} | {} |",
        WholeIn(one, "id"),
        verdict,
        Shown(one.Get("first_beat")),
        Shown(one.Get("last_beat")),
        Shown(one.Get("length")),
        Shown(one.Get("players")),
        Shown(one.Get("map")),
        Left(detail, 160)
      );
    }

    /**
     * Failure when a desync that is expected has no beat: it would hide every other desync of its game.
     */
    void CheckExpected(
      const JsonNode& expected
    )
    {
      for (const auto& [id, entry] : expected.members) {
        const JsonNode* const beat = entry.Get("beat");
        const bool isBeat = beat != nullptr && beat->kind == JsonNode::Kind::Number && beat->number >= 0 &&
          beat->number == std::floor(beat->number);
        if (entry.String("verdict") == "desync" && !isBeat && entry.String("beat") != "any") {
          throw Failure(
            std::format(
              "replay {} is expected to desync without its \"beat\": the first mismatch, a whole number from 0, or "
              "\"any\" where it is another at each run",
              id
            )
          );
        }
      }
    }

    /**
     * Whether the failure <one> is the one that is listed. The notes of a desync at another beat name both.
     */
    bool IsKnown(
      JsonNode& one,
      const JsonNode* listed
    )
    {
      const std::string verdict = one.String("verdict");
      if (listed == nullptr || listed->String("verdict") != verdict) {
        return false;
      }
      if (verdict != "desync" || listed->String("beat") == "any") {
        return true;
      }
      const JsonNode* const first = one.Get("first_beat");
      const long long beat = WholeIn(*listed, "beat");
      if (first != nullptr && first->kind == JsonNode::Kind::Number && first->number == static_cast<double>(beat)) {
        return true;
      }
      std::vector<JsonNode> notes = {
        online::JsonString(std::format("the known desync is at beat {}, this one at {}", beat, Shown(first)))
      };
      if (const JsonNode* const all = one.Get("notes"); all != nullptr) {
        notes.append_range(all->items);
      }
      Set(one, "notes", online::JsonArray(std::move(notes)));
      return false;
    }

    /**
     * By id, as every list of the report is.
     */
    using Results = std::map<long long, JsonNode*>;

    void AddTable(
      Words& lines,
      const Results& results
    )
    {
      lines.append_range(
        Words{
          "| Replay | Verdict | First mismatch | Last beat / length | Players | Map | Notes |",
          "|---|---|---|---|---|---|---|"
        }
      );
      for (const auto& [_, one] : results) {
        lines.push_back(Row(*one));
      }
      lines.emplace_back();
    }

    void AddPassed(
      Words& lines,
      const Results& passed,
      const JsonNode* slots
    )
    {
      double game = 0;
      double wall = 0;
      Words rows;
      for (const auto& [id, one] : passed) {
        if (one->Get("game_s") == nullptr) { // results from before it was written
          Set(*one, "game_s", Real(std::max(0.0, one->Number("last_beat")) / 10.0));
        }
        const double ownGame = one->Number("game_s");
        const double ownWall = one->Number("wall_s");
        game += ownGame;
        wall += ownWall;
        rows.push_back(
          std::format(
            "| {} | {} | {} | x{:.1f} | {} | {} |",
            id,
            Clock(ownGame),
            Clock(ownWall),
            ownGame / ownWall,
            Shown(one->Get("players")),
            Shown(one->Get("map"))
          )
        );
      }
      lines.append_range(
        Words{
          std::format("## Passed ({})", passed.size()),
          "",
          std::format(
            "Replay time is the game time played (10 beats a second); wall time runs from starting headless to its "
            "exit, "
            "loading included; speedup is replay time over wall time. A runner plays {} at once.",
            slots != nullptr ? Shown(slots) : "several"
          ),
          "",
          std::format(
            "In all: {} of replay time in {} of wall time, x{:.1f}.",
            Clock(game),
            Clock(wall),
            wall > 0 ? game / wall : 0.0
          ),
          "",
          "| Replay | Replay time | Wall time | Speedup | Players | Map |",
          "|---|---|---|---|---|---|",
        }
      );
      const std::size_t shown = std::min(rows.size(), kPassedShown);
      lines.insert(lines.end(), rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(shown));
      if (rows.size() > shown) {
        lines.append_range(Words{"", std::format("{} more in report.json.", rows.size() - shown)});
      }
      lines.emplace_back();
    }
  } // namespace

  std::optional<TimeModel> FitTimeModel(
    const std::vector<JsonNode>& results
  )
  {
    using Three = std::array<double, 3>;
    // The normal equations of the three unknowns.
    std::array<Three, 3> sums{};
    Three wanted{};
    std::size_t count = 0;
    for (const JsonNode& one : results) {
      if (
        one.String("verdict") != "pass" || Says(one.Get("m28")) || !Says(one.Get("length")) || !Says(one.Get("wall_s"))
      ) {
        continue;
      }
      const double length = one.Number("length");
      const Three row = {1.0, length, length * one.Number("players")};
      for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
          sums[i][j] += row[i] * row[j];
        }
        wanted[i] += row[i] * one.Number("wall_s");
      }
      ++count;
    }
    if (count < 10) {
      return std::nullopt;
    }
    const auto determinant = [](const std::array<Three, 3>& m) {
      return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
        m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    };
    const double whole = determinant(sums);
    if (std::fabs(whole) < 1e-9) {
      return std::nullopt;
    }
    Three solved{};
    for (std::size_t k = 0; k < 3; ++k) { // Cramer's rule
      std::array<Three, 3> replaced = sums;
      for (std::size_t i = 0; i < 3; ++i) {
        replaced[i][k] = wanted[i];
      }
      solved[k] = determinant(replaced) / whole;
    }
    return TimeModel{Rounded(solved[0], 2).number, Rounded(solved[1], 6).number, Rounded(solved[2], 6).number, count};
  }

  Report Judge(
    const JsonNode& plan,
    std::vector<JsonNode> results,
    const JsonNode& expected,
    const std::string& title
  )
  {
    CheckExpected(expected);
    // Of each replay the last result, and one for each that has none.
    std::map<long long, JsonNode> last;
    for (JsonNode& one : results) {
      const long long id = WholeIn(one, "id");
      last.insert_or_assign(id, std::move(one));
    }
    const auto fill = [&](const JsonNode& one, const char* verdict, const JsonNode& why) {
      const JsonNode id = Whole(WholeIn(one, "id"));
      last.try_emplace(
        WholeIn(one, "id"), Object({{"id", id}, {"verdict", online::JsonString(verdict)}, {"why", why}})
      );
    };
    for (const JsonNode& one : Need(plan, "unsupported").items) {
      fill(one, "unsupported", Need(one, "reason"));
    }
    for (const JsonNode& one : Need(plan, "not_scheduled").items) {
      fill(one, "not-scheduled", Need(one, "why"));
    }
    for (const JsonNode& shard : Need(plan, "shards").items) {
      const std::string why = std::format("no result from shard {}", WholeIn(shard, "shard")); // its job died
      for (const JsonNode& one : Need(shard, "replays").items) {
        fill(one, "error", online::JsonString(why));
      }
    }

    Results regressions;
    Results known;
    Results fixed;
    Results split;
    Results passed;
    std::map<std::string, long long> counts;
    std::map<std::string, long long> notPlayed;
    for (auto& [id, one] : last) {
      std::string verdict = one.String("verdict");
      const JsonNode* const known_ = expected.Get(std::to_string(id));
      if (std::ranges::contains(kFailures, verdict)) {
        if (IsKnown(one, known_)) {
          // A verdict of its own, so that nothing counts it as a desync of ours.
          verdict = kExpected + verdict;
          Set(one, "verdict", online::JsonString(verdict));
          Set(one, "expected_note", online::JsonString(known_->String("note")));
          known[id] = &one;
        } else {
          regressions[id] = &one;
        }
      } else if (verdict == "pass" && known_ != nullptr) {
        fixed[id] = &one;
      }
      if (verdict == "pass" && Says(one.Get("wall_s"))) {
        passed[id] = &one;
      }
      if (Says(one.Get("live_desyncs"))) {
        split[id] = &one;
      }
      if (std::ranges::contains(kNotPlayed, verdict)) {
        const std::string why = one.String("why");
        ++notPlayed[std::format("{}: {}", verdict, why.substr(0, why.find(':')))];
      }
      ++counts[verdict];
    }
    std::vector<JsonNode> all;
    std::ranges::transform(last, std::back_inserter(all), [](const auto& one) {
      return one.second;
    });
    const std::optional<TimeModel> model = FitTimeModel(all);

    // ---- The text ----
    Words order = {"pass"};
    order.insert(order.end(), kFailures.begin(), kFailures.end());
    std::ranges::transform(kFailures, std::back_inserter(order), [](std::string_view one) {
      return kExpected + std::string(one);
    });
    order.insert(order.end(), kNotPlayed.begin(), kNotPlayed.end());
    Words said;
    for (const std::string& verdict : order) {
      if (counts.contains(verdict)) {
        const bool own = !verdict.starts_with(kExpected);
        const std::string name = own ? verdict : "expected " + verdict.substr(kExpected.size());
        said.push_back(std::format("{} {}", counts[verdict], name));
      }
    }
    const JsonNode& settings = Need(plan, "settings");
    Words lines = {
      "# " + title,
      "",
      std::format("Set `{}`, {} replays: {}.", settings.String("which"), last.size(), Join(said, ", ")),
      ""
    };
    if (regressions.empty()) {
      lines.append_range(Words{"**No new failures.**", ""});
    } else {
      lines.append_range(Words{std::format("## New failures ({})", regressions.size()), ""});
      AddTable(lines, regressions);
    }
    if (!known.empty()) {
      lines.append_range(
        Words{
          std::format("## Expected, not bugs of this engine ({})", known.size()),
          "",
          "Listed in `--expected` with why: retail fails there too, the map reads the real-time clock, or the replay "
          "cannot "
          "be got. They do not count as desyncs.",
          ""
        }
      );
      AddTable(lines, known);
    }
    if (!fixed.empty()) {
      Words ids;
      std::ranges::transform(fixed, std::back_inserter(ids), [](const auto& one) {
        return std::to_string(one.first);
      });
      lines.append_range(
        Words{std::format("## Listed as failing, now passing ({})", fixed.size()), "", Join(ids, ", "), ""}
      );
    }
    if (!split.empty()) {
      lines.append_range(
        Words{
          std::format("## Live game split, these pass ({})", split.size()),
          "",
          "The live players recorded different checksums at one beat and the sim's equals one of them, on the larger "
          "side "
          "or the smaller. No build can match both, so this is not a desync. The sim's side is still checked for the "
          "rest "
          "of the game; the listed players are not.",
          ""
        }
      );
      for (const auto& [id, one] : split) {
        Words who;
        for (const JsonNode& each : Need(*one, "live_desyncs").items) {
          who.push_back(std::format("{} at beat {}", each.String("client"), WholeIn(each, "beat")));
        }
        lines.push_back(std::format("- {}: {}", id, Join(who, ", ")));
      }
      lines.emplace_back();
    }
    if (!passed.empty()) {
      AddPassed(lines, passed, settings.Get("slots"));
    }
    if (!notPlayed.empty()) {
      const long long number =
        std::accumulate(notPlayed.begin(), notPlayed.end(), 0LL, [](long long sum, const auto& one) {
        return sum + one.second;
      });
      lines.append_range(Words{std::format("## Not played ({})", number), ""});
      for (const auto& [why, count] : notPlayed) {
        lines.push_back(std::format("- {}: {}", why, count));
      }
      lines.emplace_back();
    }
    if (model) {
      lines.append_range(
        Words{
          "## Time model",
          "",
          std::format(
            "Fitted to {} passing replays without M28AI: wall seconds = {:.1f} + ticks x ({:.6f} + {:.6f} x players).",
            model->replays,
            model->start,
            model->perTick,
            model->perTickPlayer
          ),
          ""
        }
      );
    }

    // ---- The numbers ----
    Report report;
    report.text = Join(lines, "\n") + "\n";
    std::vector<JsonNode> failed;
    for (const auto& [id, _] : regressions) {
      report.regressions.push_back(id);
      failed.push_back(Whole(id));
    }
    std::vector<JsonNode> replays;
    std::ranges::transform(last, std::back_inserter(replays), [](auto& one) {
      return std::move(one.second);
    });
    JsonNode counted = Object({});
    for (const std::string& verdict : order) {
      if (counts.contains(verdict)) {
        Set(counted, verdict, Whole(counts[verdict]));
      }
    }
    report.json = Object(
      {{"settings", settings},
       {"counts", std::move(counted)},
       {"time_model",
        model ? Object(
                  {{"a_s", Real(model->start)},
                   {"per_tick", Real(model->perTick)},
                   {"per_tick_player", Real(model->perTickPlayer)},
                   {"replays", Whole(static_cast<long long>(model->replays))}}
                )
              : JsonNode{}},
       {"regressions", online::JsonArray(std::move(failed))},
       {"replays", online::JsonArray(std::move(replays))}}
    );
    return report;
  }

  int ReportCommand(
    const Words& words
  )
  {
    const Options options("report", kAbout, kOptions, words);
    std::vector<JsonNode> results;
    for (const char* const folder : {"--after", "--results"}) { // this run's replace the earlier's
      if (options.Has(folder)) {
        for (const fs::path& path : FilesNamed(PathOf(options.Get(folder)), "results.jsonl")) {
          results.append_range(LoadJsonLines(path));
        }
      }
    }
    const fs::path expected = PathOf(options.Get("--expected"));
    const Report report = Judge(
      LoadJson(PathOf(options.Get("--plan"))),
      std::move(results),
      fs::is_regular_file(expected) ? LoadJson(expected) : Object({}),
      options.Get("--title", "Replay parity")
    );
    const fs::path out = PathOf(options.Get("--out"));
    Save(out / "report.json", Written(report.json, 1));
    Save(out / "report.md", report.text);
    TellGitHub("GITHUB_STEP_SUMMARY", report.text);
    Say(report.text);
    if (!options.Has("--no-fail")) {
      return report.regressions.empty() ? 0 : 1;
    }
    if (!report.regressions.empty()) {
      Words first;
      for (std::size_t n = 0; n < std::min<std::size_t>(report.regressions.size(), 20); ++n) {
        first.push_back(std::to_string(report.regressions[n]));
      }
      Say(std::format("::warning::{} new failures: {}", report.regressions.size(), Join(first, ", ")));
    }
    return 0;
  }
} // namespace scfa::replays
