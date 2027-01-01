// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// scfa_netmodel: the network model of docs/measurements/NETWORK_MEASUREMENTS.md.
//
//   scfa_netmodel check <bench.jsonl>... [--out <file.json>] [--eps-plain ms] [--eps-channel ms] [--eps-server ms]
//       every (profile, configuration) cell of tools/netbench runs: the model's prediction from the run's own network
//       and settings next to what the bench measured, by the same rules as tools/netbench/report.py.
//   scfa_netmodel predict key=value ...
//       one prediction: setup=retail|tuned|channel|server latency= jitter= loss= burst= players= view= lag= and any
//       console variable the bench takes (net_SendDelay=10 ...).

#include "netmodel/Measure.h"
#include "netmodel/Model.h"
#include "netmodel/Numbers.h"
#include "netmodel/Values.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
  using namespace scfa::netmodel;
  using scfa::online::JsonArray;
  using scfa::online::JsonObject;
  using scfa::online::JsonString;
  using scfa::online::ParseJson;
  using scfa::online::ToJson;

  using Arguments = std::vector<std::string>;

  constexpr int kUsage = 2;
  constexpr int kFailed = 101; // what a run that cannot go on has always ended with

  /**
   * One place after the point.
   */
  JsonNode Rounded(
    const double x
  )
  {
    return Figure(std::round(x * 10.0) / 10.0);
  }

  JsonNode Rounded(
    const std::optional<double>& x
  )
  {
    return x ? Rounded(*x) : JsonNode();
  }

  JsonNode Rounded(
    const std::vector<double>& all
  )
  {
    std::vector<JsonNode> items;
    for (const double x : all) {
      items.push_back(Rounded(x));
    }
    return JsonArray(std::move(items));
  }

  /**
   * One figure of what the display showed, where it ran.
   */
  std::optional<double> Shown(
    const ServerPrediction& p,
    double DisplayFigures::* const figure
  )
  {
    return p.sim ? std::optional((*p.sim).*figure) : std::nullopt;
  }

  /**
   * `text` as a number that the command line has to give.
   */
  double Asked(
    const std::string& name,
    const std::string& text
  )
  {
    if (const auto value = ParseNumber(text)) {
      return *value;
    }
    throw std::runtime_error(name + ": '" + text + "' is no number");
  }

  std::string ReadFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      throw std::runtime_error(path + ": it cannot be read");
    }
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  /**
   * A run's line, with its network taken from the runner's profile table where one is given: the bench prints the loss
   * with two decimals (0.005 shows as 0.01), so the table is the exact source.
   */
  JsonNode WithProfile(
    const JsonNode& run,
    const JsonNode& profiles
  )
  {
    JsonNode out = run;
    const std::string* const name = TextAt(run, "profile");
    if (const JsonNode* const profile = name != nullptr ? profiles.Get(*name) : nullptr; profile != nullptr) {
      for (const char* const key : {"latency", "jitter", "loss", "burst", "bandwidth"}) {
        const JsonNode* const value = profile->Get(key);
        Put(out, key, value != nullptr ? *value : Figure(key == std::string("burst") ? 1.0 : 0.0));
      }
    }
    return out;
  }

  JsonNode LockstepCell(
    const Runs& runs,
    const Calibration& calibration,
    const JsonNode& profiles
  )
  {
    const JsonNode run = WithProfile(*runs[0], profiles);
    const Link link = Link::FromRun(run);
    const Setup setup = SetupFromRun(run).value();
    const JsonNode* const given = run.Get("players");
    const auto players = given != nullptr && given->kind == JsonNode::Kind::Number
      ? ParseWhole<std::uint64_t>(given->text).value_or(2)
      : 2;
    const LockstepPrediction p =
      PredictLockstep(link, setup, static_cast<std::uint32_t>(players), calibration, Event::FromRun(run, link));
    const LockstepMeasured m = MeasureLockstep(runs);
    std::vector<JsonNode> lags;
    for (std::size_t i = 0; i < p.byLag.size(); ++i) {
      // "model" is the model played beat by beat (the game's pacing over drawn delays); "formula" the first-order
      // 600 E[(Dmax - lag)+].
      lags.push_back(Named({
        {"lag", Figure(p.byLag[i].lag)},
        {"model", Rounded(p.byLagPaced[i].ms)},
        {"model_pauses", Rounded(p.byLagPaced[i].pauses)},
        {"formula", Rounded(p.byLag[i].ms)},
        {"formula_pauses", Rounded(p.byLag[i].pauses)},
        {"measured", Rounded(m.byLag[i].ms)},
        {"measured_pauses", Rounded(m.byLag[i].pauses)},
      }));
    }
    return Named({
      {"kind", JsonString("lockstep")},
      {"runs", Count(runs.size())},
      {"model",
       Named({
         {"hold", Rounded(p.hold)},
         {"p50", Rounded(p.p50)},
         {"p99", Rounded(p.streamP99)},
         {"p99_alone", Rounded(p.p99)},
         {"stall500", Rounded(StallAt(p.byLagPaced, 500.0))},
         {"stall500_formula", Rounded(StallAt(p.byLag, 500.0))},
         {"lag_needed", Rounded(p.lagNeededPaced)},
         {"lag_needed_formula", Rounded(p.lagNeeded)},
         {"copies", Rounded(p.copies)},
         {"datagrams_per_s", Rounded(p.datagramsPerS)},
         {"event_stall500", Rounded(p.stallEventMs)},
         {"q", Rounded(p.deliveryQ)},
       })},
      {"measured",
       Named({
         {"p50", Rounded(m.p50)},
         {"p99", Rounded(m.p99)},
         {"stall500", Rounded(StallAt(m.byLag, 500.0))},
         {"lag_needed", Rounded(m.lagNeeded)},
         {"datagrams_per_s", Rounded(m.datagramsPerLinkS)},
         {"bytes_per_s", Rounded(m.bytesPerLinkS)},
         {"stall500_fixed", Rounded(StallAt(m.byLagFixed, 500.0))},
         {"lag_needed_fixed", Rounded(m.lagNeededFixed)},
         {"q", Rounded(m.deliveryQ)},
       })},
      {"by_lag", JsonArray(std::move(lags))},
    });
  }

  JsonNode ServerCell(
    const Runs& runs,
    const Calibration& calibration,
    const JsonNode& profiles
  )
  {
    const JsonNode run = WithProfile(*runs[0], profiles);
    const Link link = Link::FromRun(run);
    const Setup setup = SetupFromRun(run).value();
    const ServerPrediction p = PredictServer(link, std::get<Server>(setup), calibration, Event::FromRun(run, link));
    const ServerMeasured m = MeasureServer(runs);
    std::vector<JsonNode> depths;
    for (const double x : p.depthP) {
      depths.push_back(Figure(std::round(x * 1000.0) / 1000.0));
    }
    const std::optional<double> left = Shown(p, &DisplayFigures::stallLeftPerMin);
    return Named({
      {"kind", JsonString("server")},
      {"runs", Count(runs.size())},
      {"model",
       Named({
         {"view_p50", Rounded(p.viewP50)},
         {"view_p99", Rounded(p.viewP99)},
         {"depth", Rounded(p.depth)},
         {"depth_p", JsonArray(std::move(depths))},
         {"lateness_q50", Rounded(p.latenessQ50)},
         {"lateness_q95", Rounded(p.latenessQ95)},
         {"order_p50", Rounded(p.orderP50)},
         {"order_p99", Rounded(p.orderP99)},
         // Frozen ms a minute after the first 20 s, less the made-up beats' cover, as the lab counts it: the model's
         // views through the client's display code when --display ran it, else the formula.
         {"stall_per_min", Rounded(left.value_or(p.stallPerMin))},
         {"stall_formula_per_min", Rounded(p.stallPerMin)},
         {"stall_real_per_min", Rounded(p.stallRealPerMin)},
         {"down_kbs", Rounded(p.downKbs)},
         {"up_kbs", Rounded(p.upKbs)},
         {"event_stall", Rounded(p.eventStallMs)},
         {"event_order_wait", Rounded(p.eventOrderWaitMs)},
         {"event_catchup_s", Rounded(p.eventCatchupS)},
         {"sim_stall_per_min", Rounded(Shown(p, &DisplayFigures::stallPerMin))},
         {"sim_stall_left_per_min", Rounded(left)},
         {"sim_depth", Rounded(Shown(p, &DisplayFigures::depth))},
         {"sim_wait", Rounded(Shown(p, &DisplayFigures::wait))},
         {"q", Rounded(p.orderQ)},
       })},
      {"measured",
       Named({
         {"view_p50", Rounded(m.viewP50)},
         {"view_p99", Rounded(m.viewP99)},
         {"mean_target", Rounded(m.meanTarget)},
         {"most_target", Rounded(m.mostTarget)},
         {"order_p50", Rounded(m.orderP50)},
         {"order_p99", Rounded(m.orderP99)},
         {"orders_unseen", Count(m.ordersUnseen)},
         {"stall_per_min", Rounded(m.stallLeftPerMin)},
         {"stall_display_per_min", Rounded(m.stallPerMin)},
         {"stall_real_per_min", Rounded(m.stallRealPerMin)},
         {"stall_left_per_min", Rounded(m.stallLeftPerMin)},
         {"down_kbs", Rounded(m.downKbs)},
         {"up_kbs", Rounded(m.upKbs)},
         {"q", Rounded(m.orderQ)},
       })},
    });
  }

  /**
   * What stands behind the word `name`.
   */
  std::optional<std::string> Option(
    const Arguments& arguments,
    const std::string& name
  )
  {
    const auto at = std::ranges::find(arguments, name);
    if (at == arguments.end() || std::next(at) == arguments.end()) {
      return std::nullopt;
    }
    return *std::next(at);
  }

  Calibration CalibrationFrom(
    const Arguments& arguments
  )
  {
    Calibration c;
    const auto take = [&arguments](const char* const name, double& value) {
      if (const auto text = Option(arguments, name)) {
        value = ParseNumber(*text).value_or(value);
      }
    };
    take("--eps-plain", c.epsPlain);
    take("--eps-channel", c.epsChannel);
    take("--eps-server", c.epsServer);
    take("--server-tick", c.serverTickMs);
    return c;
  }

  /**
   * The runs of a bench file, a line each. A line that is no JSON, as of a run that was stopped, is left out.
   */
  void ReadRuns(
    const std::string& path,
    std::vector<JsonNode>& runs
  )
  {
    const std::string text = ReadFile(path);
    for (std::size_t from = 0; from < text.size();) {
      const std::size_t end = std::min(text.find('\n', from), text.size());
      if (auto run = ParseJson(text.substr(from, end - from))) {
        runs.push_back(*std::move(run));
      }
      from = end + 1;
    }
  }

  /**
   * `text`, and spaces after it up to `width` letters.
   */
  std::string Padded(
    const std::string& text,
    const std::size_t width
  )
  {
    const auto letters = static_cast<std::size_t>(std::ranges::count_if(text, [](const char c) {
      return (static_cast<unsigned char>(c) & 0xC0u) != 0x80u;
    }));
    return letters < width ? text + std::string(width - letters, ' ') : text;
  }

  /**
   * One line of `check`: the model's figure, then the bench's.
   */
  std::string LineOf(
    const std::string& profile,
    const std::string& config,
    const bool server,
    const JsonNode& cell
  )
  {
    const auto at = [&cell](const char* const side, const char* const name) {
      const JsonNode* const value = Member(cell.Get(side), name);
      return value != nullptr ? ToJson(*value) : std::string("null");
    };
    const auto p = [&at](const char* const name) {
      return at("model", name);
    };
    const auto m = [&at](const char* const name) {
      return at("measured", name);
    };
    const auto both = [&](const char* const name) {
      return p(name) + "/" + m(name);
    };
    const std::string cellName = Padded(profile, 14) + " " + Padded(config, 34) + " ";
    if (server) {
      return cellName + "order p50 " + both("order_p50") + " p99 " + both("order_p99") + " view p99 " +
        both("view_p99") + " depth " + p("depth") + "(" + p("sim_depth") + ")/" + m("mean_target") + " stall " +
        p("stall_formula_per_min") + "(" + p("sim_stall_per_min") + ")/" + m("stall_display_per_min") + " left " +
        both("stall_per_min") + " real " + both("stall_real_per_min") + " KB/s " + both("down_kbs");
    }
    return cellName + "p50 " + both("p50") + " p99 " + both("p99") + " stall@500 " + both("stall500") + "(formula " +
      p("stall500_formula") + ") lag " + both("lag_needed") + "(formula " + p("lag_needed_formula") + ") dgram/s " +
      both("datagrams_per_s");
  }

  void Say(
    const std::string& line
  )
  {
    (void)std::printf("%s\n", line.c_str());
  }

  void Check(
    const Arguments& arguments
  )
  {
    const Calibration calibration = CalibrationFrom(arguments);
    JsonNode profiles;
    if (const auto path = Option(arguments, "--profiles")) {
      auto table = ParseJson(ReadFile(*path));
      if (!table) {
        throw std::runtime_error(*path + ": " + table.error());
      }
      profiles = *std::move(table);
    }
    std::vector<JsonNode> runs;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
      if (arguments[i].starts_with("--")) {
        ++i; // its value
      } else {
        ReadRuns(arguments[i], runs);
      }
    }
    // --reorder-persist <n>: the channel's reordering reset for rows that don't name one
    // (ChannelConfig::reorderPersist; 0 for a bench built before 2026-12-07, whose channel had none).
    if (const auto text = Option(arguments, "--reorder-persist")) {
      if (const auto persist = ParseNumber(*text)) {
        for (JsonNode& run : runs) {
          PutMissing(run, "reorderpersist", Figure(*persist));
        }
      }
    }
    // --convar name=value[,name=value]: a console variable's value for rows that don't name it, where the build that
    // made them had another default than the model's (net_DuplicateGapMs=0 for a bench from before 2026-12-07 22:26).
    if (const auto list = Option(arguments, "--convar")) {
      for (std::size_t from = 0; from <= list->size();) {
        const std::size_t end = std::min(list->find(',', from), list->size());
        const std::string pair = list->substr(from, end - from);
        from = end + 1;
        const std::size_t equals = pair.find('=');
        if (equals == std::string::npos) {
          continue;
        }
        for (JsonNode& run : runs) {
          PutMissing(run, "convars", JsonObject({}));
          const auto convars = std::ranges::find(run.members, "convars", &std::pair<std::string, JsonNode>::first);
          PutMissing(convars->second, pair.substr(0, equals), JsonString(pair.substr(equals + 1)));
        }
      }
    }
    std::map<std::pair<std::string, std::string>, Runs> cells;
    for (const JsonNode& run : runs) {
      const std::string* const profile = TextAt(run, "profile");
      const std::string* const config = TextAt(run, "config");
      cells[{profile != nullptr ? *profile : "?", config != nullptr ? *config : "?"}].push_back(&run);
    }
    std::vector<JsonNode> out;
    for (const auto& [name, cellRuns] : cells) {
      const std::string carrier = cellRuns[0]->String("carrier");
      const bool server = carrier == "server";
      if (!server && carrier != "plain" && carrier != "channel") {
        continue;
      }
      JsonNode cell =
        server ? ServerCell(cellRuns, calibration, profiles) : LockstepCell(cellRuns, calibration, profiles);
      Put(cell, "profile", JsonString(name.first));
      Put(cell, "config", JsonString(name.second));
      Say(LineOf(name.first, name.second, server, cell));
      out.push_back(std::move(cell));
    }
    if (const auto path = Option(arguments, "--out")) {
      const std::size_t count = out.size();
      const JsonNode document = Named({
        {"calibration",
         Named({
           {"eps_plain", Figure(calibration.epsPlain)},
           {"eps_channel", Figure(calibration.epsChannel)},
           {"eps_server", Figure(calibration.epsServer)},
           {"server_tick_ms", Figure(calibration.serverTickMs)},
         })},
        {"cells", JsonArray(std::move(out))},
      });
      std::ofstream file(*path, std::ios::binary);
      file << ToLines(document);
      file.close();
      if (!file) {
        throw std::runtime_error(*path + ": it cannot be written");
      }
      (void)std::fprintf(stderr, "wrote %zu cells to %s\n", count, path->c_str());
    }
  }

  /**
   * Every figure of a prediction by its name, a line each.
   */
  std::string Told(
    const ServerPrediction& p
  )
  {
    std::string out = "ServerPrediction {\n";
    const auto line = [&out](const char* const name, const std::string& value) {
      out += std::string("    ") + name + ": " + value + ",\n";
    };
    const auto figure = [&line](const char* const name, const double x) {
      line(name, Shortest(x));
    };
    const auto maybe = [&line](const char* const name, const std::optional<double>& x) {
      line(name, x ? "Some(\n        " + Shortest(*x) + ",\n    )" : "None");
    };
    const auto list = [&line](const char* const name, const std::vector<double>& all) {
      std::string items = "[\n";
      for (const double x : all) {
        items += "        " + Shortest(x) + ",\n";
      }
      line(name, items + "    ]");
    };
    figure("view_p50", p.viewP50);
    figure("view_p99", p.viewP99);
    figure("depth", p.depth);
    list("depth_p", p.depthP);
    figure("lateness_q50", p.latenessQ50);
    figure("lateness_q95", p.latenessQ95);
    figure("order_p50", p.orderP50);
    figure("order_p99", p.orderP99);
    figure("stall_real_per_min", p.stallRealPerMin);
    figure("stall_per_min", p.stallPerMin);
    figure("down_kbs", p.downKbs);
    figure("up_kbs", p.upKbs);
    maybe("event_stall_ms", p.eventStallMs);
    maybe("event_order_wait_ms", p.eventOrderWaitMs);
    maybe("event_catchup_s", p.eventCatchupS);
    list("order_q", p.orderQ);
    if (p.sim) {
      std::string items = "Some(\n        (\n";
      for (const double x : {p.sim->stallPerMin, p.sim->stallLeftPerMin, p.sim->depth, p.sim->wait}) {
        items += "            " + Shortest(x) + ",\n";
      }
      line("sim", items + "        ),\n    )");
    } else {
      line("sim", "None");
    }
    return out + "}";
  }

  void PredictServerRun(
    const Arguments& arguments,
    const JsonNode& run,
    const Link& link,
    const Server& server,
    const Calibration& calibration
  )
  {
    if (const auto beats = Option(arguments, "--views")) {
      // The views beat by beat as SimulateViews draws them: "<beat> <tick ms> <arrival ms>".
      const auto count = ParseWhole<std::size_t>(*beats);
      const auto text = Option(arguments, "--seed");
      const auto seed = text ? ParseWhole<std::uint64_t>(*text) : std::optional<std::uint64_t>(0x5eed);
      if (!count || !seed) {
        throw std::runtime_error("--views and --seed take a whole number");
      }
      const std::vector<double> arrivals = SimulateViews(link, server, calibration, *count, *seed);
      for (std::size_t k = 0; k < arrivals.size(); ++k) {
        Say(std::format("{} {} {}", k, Fixed(static_cast<double>(k) * kBeatMs, 3), Fixed(arrivals[k], 3)));
      }
      return;
    }
    const ServerPrediction p = PredictServer(link, server, calibration, Event::FromRun(run, link));
    if (std::ranges::find(arguments, "--json") == arguments.end()) {
      Say(Told(p));
      return;
    }
    Say(ToJson(Named({
      {"kind", JsonString("server")},
      {"order_p50", Rounded(p.orderP50)},
      {"order_p99", Rounded(p.orderP99)},
      {"view_p50", Rounded(p.viewP50)},
      {"view_p99", Rounded(p.viewP99)},
      {"depth", Rounded(p.depth)},
      {"stall_per_min", Rounded(p.stallPerMin)},
      {"stall_real_per_min", Rounded(p.stallRealPerMin)},
      {"sim_stall_per_min", Rounded(Shown(p, &DisplayFigures::stallPerMin))},
      {"sim_stall_left_per_min", Rounded(Shown(p, &DisplayFigures::stallLeftPerMin))},
      {"sim_depth", Rounded(Shown(p, &DisplayFigures::depth))},
      {"sim_wait", Rounded(Shown(p, &DisplayFigures::wait))},
      {"down_kbs", Rounded(p.downKbs)},
      {"up_kbs", Rounded(p.upKbs)},
      {"event_stall", Rounded(p.eventStallMs)},
    })));
  }

  void PredictLockstepRun(
    const Arguments& arguments,
    const JsonNode& run,
    const Link& link,
    const Setup& setup,
    const Calibration& calibration,
    const double lag
  )
  {
    const auto players = Whole<std::uint32_t>(NumberAt(run, "players", 2.0));
    const LockstepPrediction p = PredictLockstep(link, setup, players, calibration, Event::FromRun(run, link));
    const double stall = StallAt(p.byLag, lag);
    if (std::ranges::find(arguments, "--json") != arguments.end()) {
      // The game's pacing beat by beat with the issue thread running ahead while it waits (PaceAhead): its frozen time
      // and the order on screen. The earlier figures stay beside them: the pacing without the run-ahead
      // ("stall_issue_m") and the order formula lag + 50 + stall / 600 ("order_p50_formula").
      const auto row = std::ranges::find_if(p.orderByLag, [lag](const LagOrder& one) {
        return std::fabs(one.lag - lag) < 0.1;
      });
      const LagOrder order = row != p.orderByLag.end() ? *row : LagOrder{lag, kNan, kNan};
      Say(ToJson(Named({
        {"kind", JsonString("lockstep")},
        {"lag", Figure(lag)},
        {"p50", Rounded(p.p50)},
        {"p99", Rounded(p.streamP99)},
        {"stall", Rounded(stall)},
        {"stall_paced", Rounded(StallAt(p.byLagAhead, lag))},
        {"stall_issue_m", Rounded(StallAt(p.byLagPaced, lag))},
        {"order_p50", Rounded(order.p50)},
        {"order_p99", Rounded(order.p99)},
        {"order_p50_formula", Rounded(lag + 50.0 + stall / 600.0)},
        {"lag_needed", Rounded(p.lagNeeded)},
        {"datagrams_per_s", Rounded(p.datagramsPerS)},
        {"event_stall", Rounded(p.stallEventMs)},
      })));
      return;
    }
    const auto maybe = [](const std::optional<double>& x) {
      return x ? "Some(" + Shortest(*x) + ")" : std::string("None");
    };
    const auto percent = [](const std::vector<double>& bands) {
      std::string out;
      for (const double share : bands) {
        out += (out.empty() ? "" : " / ") + Fixed(100.0 * share, 3);
      }
      return out;
    };
    Say(
      std::format(
        "p50 {} p99 {} stall@{} {} (paced {}) lag needed {} (paced {}) copies {} datagrams/s {} event {}",
        Fixed(p.p50, 1),
        Fixed(p.p99, 1),
        Plain(lag),
        Fixed(stall, 1),
        Fixed(StallAt(p.byLagPaced, lag), 1),
        maybe(p.lagNeeded),
        maybe(p.lagNeededPaced),
        Fixed(p.copies, 2),
        Fixed(p.datagramsPerS, 1),
        maybe(p.stallEventMs)
      )
    );
    Say(
      "bands % [80,200) [200,420) [420,900) 900+: simulated " + percent(p.wireBands) + "  formula " +
      percent(p.distBands)
    );
  }

  /**
   * One prediction from key=value arguments, given as a bench run's JSON would hold them.
   */
  void Predict(
    const Arguments& arguments
  )
  {
    JsonNode run = JsonObject({});
    JsonNode convars = JsonObject({});
    std::string setup = "channel";
    double lag = 500.0;
    for (const std::string& argument : arguments) {
      const std::size_t equals = argument.find('=');
      if (equals == std::string::npos) {
        continue;
      }
      const std::string key = argument.substr(0, equals);
      const std::string value = argument.substr(equals + 1);
      if (key == "setup") {
        setup = value;
      } else if (key == "lag") {
        lag = Asked(key, value);
      } else if (key.starts_with("net_")) {
        Put(convars, key, JsonString(value));
      } else {
        const auto number = ParseNumber(value);
        Put(run, key, number ? Figure(*number) : JsonString(value));
      }
    }
    if (setup == "retail") {
      PutMissing(convars, "net_FastRetransmit", JsonString("0"));
      PutMissing(convars, "net_MaxSendRate", JsonString("2048"));
      PutMissing(convars, "net_MaxBacklog", JsonString("2048"));
      PutMissing(convars, "net_DuplicateGapMs", JsonString("0"));
    } else {
      PutMissing(run, "flush", Figure(1.0));
    }
    const bool plain = setup == "retail" || setup == "tuned";
    Put(run, "carrier", JsonString(plain ? "plain" : setup == "channel" ? "channel" : "server"));
    Put(run, "convars", std::move(convars));
    const Calibration calibration = CalibrationFrom(arguments);
    const Link link = Link::FromRun(run);
    const Setup given = SetupFromRun(run).value();
    if (const Server* const server = std::get_if<Server>(&given); server != nullptr) {
      PredictServerRun(arguments, run, link, *server, calibration);
    } else {
      PredictLockstepRun(arguments, run, link, given, calibration, lag);
    }
  }

  int Run(
    const Arguments& arguments
  )
  {
    gSwitches.simpleLossRules = Option(arguments, "--loss-rules") == "simple";
    if (const auto eighths = Option(arguments, "--eighths")) {
      gSwitches.reorderEighths = Asked("--eighths", *eighths);
    }
    gSwitches.displayBench = Option(arguments, "--display");
    const std::string command = arguments.empty() ? "" : arguments[0];
    if (command != "check" && command != "predict") {
      (void)std::fputs(
        "usage: scfa_netmodel check <bench.jsonl>... [--out f.json] | scfa_netmodel predict key=value ...\n", stderr
      );
      return kUsage;
    }
    const Arguments rest(arguments.begin() + 1, arguments.end());
    if (command == "check") {
      Check(rest);
    } else {
      Predict(rest);
    }
    return 0;
  }
} // namespace

int main(
  int argc,
  char** argv
)
{
  try {
    return Run(Arguments(argv + 1, argv + argc));
  } catch (const std::exception& error) {
    (void)std::fprintf(stderr, "scfa_netmodel: %s\n", error.what());
    return kFailed;
  }
}
