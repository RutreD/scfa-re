// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "PredictReplayCore.h"

namespace
{
  using namespace scfa::predict_replay;

  struct SCliOptions
  {
    std::string tracePath;
    std::vector<double> pings{100.0, 200.0, 300.0};
    double jitterMs = 0.0;
    std::uint64_t seed = 1;
    std::vector<std::int32_t> modes{0, 1, 2, 3, 4};
    std::int32_t maxExtrapolate = -1;
    bool crowdDamp = true;
    bool leadAircraft = true;
    std::size_t topEpisodes = 30;
    std::int32_t windowBeats = 10;
    std::uint32_t filterUnitId = 0;
    std::uint32_t dumpUnitId = 0;
    std::int32_t dumpFromBeat = -1;
    std::int32_t dumpToBeat = -1;
    std::string outJsonPath;
    bool leadZero = false;
  };

  void PrintUsage()
  {
    std::fprintf(
      stderr,
      "Usage: scfa_predict_replay --trace <path> [options]\n"
      "Options:\n"
      "  --trace <path>             JSONL trace from headless_x64 --predict-trace\n"
      "  --pings <csv>              RTT ms list (default: 100,200,300)\n"
      "  --jitter <ms>              One-way jitter amplitude in ms (default: 0)\n"
      "  --seed <n>                 RNG seed (default: 1)\n"
      "  --modes <csv>              Predict modes 0..4 (default: 0,1,2,3,4)\n"
      "  --max-extrapolate <n>      -1..30 cap for modes 0..2 and 4 (default: -1)\n"
      "  --crowd-damp <0|1>         Crowd oscillation damping (default: 1)\n"
      "  --air <0|1>                Lead hover aircraft (default: 1)\n"
      "  --top <n>                  Top anomaly episodes to print (default: 30)\n"
      "  --window-beats <n>         Episode merge gap in beats (default: 10)\n"
      "  --unit <id>                Filter metrics/episodes to one unit id (0=all)\n"
      "  --dump-episode <u:f:t>     Per-tick dump for unit u, beats [f..t]\n"
      "  --out-json <path>          Write JSON report to path\n"
      "  --lead-zero                Zero-latency diagnostic baseline (requires ping=0, jitter=0)\n"
    );
  }

  [[nodiscard]] bool ParseDoubleList(
    const std::string_view csv,
    std::vector<double>& out
  )
  {
    out.clear();
    std::size_t pos = 0;
    while (pos <= csv.size()) {
      const std::size_t comma = csv.find(',', pos);
      const std::string_view part = comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
      if (part.empty()) {
        return false;
      }
      std::string tmp(part);
      char* endPtr = nullptr;
      const double val = std::strtod(tmp.c_str(), &endPtr);
      if (endPtr != tmp.c_str() + tmp.size() || val < 0.0) {
        return false;
      }
      out.push_back(val);
      if (comma == std::string_view::npos) {
        break;
      }
      pos = comma + 1u;
    }
    return !out.empty();
  }

  [[nodiscard]] bool ParseModeList(
    const std::string_view csv,
    std::vector<std::int32_t>& out
  )
  {
    out.clear();
    std::size_t pos = 0;
    while (pos <= csv.size()) {
      const std::size_t comma = csv.find(',', pos);
      const std::string_view part = comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
      if (part.empty()) {
        return false;
      }
      std::string tmp(part);
      char* endPtr = nullptr;
      const long val = std::strtol(tmp.c_str(), &endPtr, 10);
      if (endPtr != tmp.c_str() + tmp.size() || val < 0 || val > 4) {
        return false;
      }
      out.push_back(static_cast<std::int32_t>(val));
      if (comma == std::string_view::npos) {
        break;
      }
      pos = comma + 1u;
    }
    return !out.empty();
  }

  [[nodiscard]] bool ParseDumpEpisode(
    const std::string_view spec,
    std::uint32_t& unitId,
    std::int32_t& fromBeat,
    std::int32_t& toBeat
  )
  {
    const std::size_t c1 = spec.find(':');
    if (c1 == std::string_view::npos) {
      return false;
    }
    const std::size_t c2 = spec.find(':', c1 + 1u);
    if (c2 == std::string_view::npos) {
      return false;
    }
    const std::string sU(spec.substr(0, c1));
    const std::string sF(spec.substr(c1 + 1u, c2 - c1 - 1u));
    const std::string sT(spec.substr(c2 + 1u));
    char* e1 = nullptr;
    char* e2 = nullptr;
    char* e3 = nullptr;
    const unsigned long u = std::strtoul(sU.c_str(), &e1, 10);
    const long f = std::strtol(sF.c_str(), &e2, 10);
    const long t = std::strtol(sT.c_str(), &e3, 10);
    if (
      e1 != sU.c_str() + sU.size() || e2 != sF.c_str() + sF.size() || e3 != sT.c_str() + sT.size() || u == 0 || f > t
    ) {
      return false;
    }
    unitId = static_cast<std::uint32_t>(u);
    fromBeat = static_cast<std::int32_t>(f);
    toBeat = static_cast<std::int32_t>(t);
    return true;
  }

  [[nodiscard]] bool ParseDoubleArg(
    const char* const text,
    double& out
  )
  {
    if (text == nullptr || *text == '\0') {
      return false;
    }
    char* endPtr = nullptr;
    const double val = std::strtod(text, &endPtr);
    if (endPtr == text || *endPtr != '\0') {
      return false;
    }
    out = val;
    return true;
  }

  [[nodiscard]] bool ParseInt64Arg(
    const char* const text,
    std::int64_t& out
  )
  {
    if (text == nullptr || *text == '\0') {
      return false;
    }
    char* endPtr = nullptr;
    const long long val = std::strtoll(text, &endPtr, 10);
    if (endPtr == text || *endPtr != '\0') {
      return false;
    }
    out = static_cast<std::int64_t>(val);
    return true;
  }

  [[nodiscard]] bool ParseUInt64Arg(
    const char* const text,
    std::uint64_t& out
  )
  {
    if (text == nullptr || *text == '\0' || *text == '-') {
      return false;
    }
    char* endPtr = nullptr;
    const unsigned long long val = std::strtoull(text, &endPtr, 10);
    if (endPtr == text || *endPtr != '\0') {
      return false;
    }
    out = static_cast<std::uint64_t>(val);
    return true;
  }

  [[nodiscard]] bool ParseArgs(
    const int argc,
    char** const argv,
    SCliOptions& opt
  )
  {
    for (int i = 1; i < argc; ++i) {
      const std::string_view arg(argv[i]);
      const auto needValue = [&](const char*& val) -> bool {
        if (i + 1 >= argc) {
          std::fprintf(stderr, "missing value for %s\n", argv[i]);
          return false;
        }
        val = argv[++i];
        return true;
      };
      const char* val = nullptr;
      if (arg == "--trace") {
        if (!needValue(val)) {
          return false;
        }
        opt.tracePath = val;
      } else if (arg == "--pings") {
        if (!needValue(val) || !ParseDoubleList(val, opt.pings)) {
          std::fprintf(stderr, "invalid --pings value\n");
          return false;
        }
      } else if (arg == "--jitter") {
        double parsed = 0.0;
        if (!needValue(val) || !ParseDoubleArg(val, parsed) || parsed < 0.0) {
          std::fprintf(stderr, "invalid --jitter value\n");
          return false;
        }
        opt.jitterMs = parsed;
      } else if (arg == "--seed") {
        std::uint64_t parsed = 0;
        if (!needValue(val) || !ParseUInt64Arg(val, parsed)) {
          std::fprintf(stderr, "invalid --seed value\n");
          return false;
        }
        opt.seed = parsed;
      } else if (arg == "--modes") {
        if (!needValue(val) || !ParseModeList(val, opt.modes)) {
          std::fprintf(stderr, "invalid --modes value\n");
          return false;
        }
      } else if (arg == "--max-extrapolate") {
        std::int64_t parsed = 0;
        if (!needValue(val) || !ParseInt64Arg(val, parsed) || parsed < -1 || parsed > 30) {
          std::fprintf(stderr, "invalid --max-extrapolate value (expected -1..30)\n");
          return false;
        }
        opt.maxExtrapolate = static_cast<std::int32_t>(parsed);
      } else if (arg == "--crowd-damp") {
        std::int64_t parsed = 0;
        if (!needValue(val) || !ParseInt64Arg(val, parsed) || (parsed != 0 && parsed != 1)) {
          std::fprintf(stderr, "invalid --crowd-damp value (expected 0|1)\n");
          return false;
        }
        opt.crowdDamp = parsed != 0;
      } else if (arg == "--air") {
        std::int64_t parsed = 0;
        if (!needValue(val) || !ParseInt64Arg(val, parsed) || (parsed != 0 && parsed != 1)) {
          std::fprintf(stderr, "invalid --air value (expected 0|1)\n");
          return false;
        }
        opt.leadAircraft = parsed != 0;
      } else if (arg == "--top") {
        std::int64_t parsed = 0;
        if (!needValue(val) || !ParseInt64Arg(val, parsed) || parsed < 0) {
          std::fprintf(stderr, "invalid --top value\n");
          return false;
        }
        opt.topEpisodes = static_cast<std::size_t>(parsed);
      } else if (arg == "--window-beats") {
        std::int64_t parsed = 0;
        if (!needValue(val) || !ParseInt64Arg(val, parsed) || parsed < 0) {
          std::fprintf(stderr, "invalid --window-beats value\n");
          return false;
        }
        opt.windowBeats = static_cast<std::int32_t>(parsed);
      } else if (arg == "--unit") {
        std::uint64_t parsed = 0;
        if (!needValue(val) || !ParseUInt64Arg(val, parsed) || parsed > 0xFFFFFFFFull) {
          std::fprintf(stderr, "invalid --unit value\n");
          return false;
        }
        opt.filterUnitId = static_cast<std::uint32_t>(parsed);
      } else if (arg == "--dump-episode") {
        if (!needValue(val) || !ParseDumpEpisode(val, opt.dumpUnitId, opt.dumpFromBeat, opt.dumpToBeat)) {
          std::fprintf(stderr, "invalid --dump-episode (expected unit:from:to)\n");
          return false;
        }
      } else if (arg == "--out-json") {
        if (!needValue(val)) {
          return false;
        }
        opt.outJsonPath = val;
      } else if (arg == "--lead-zero") {
        opt.leadZero = true;
      } else if (arg == "-h" || arg == "--help") {
        PrintUsage();
        std::exit(0);
      } else {
        std::fprintf(stderr, "unknown option: %s\n", argv[i]);
        return false;
      }
    }
    if (opt.tracePath.empty()) {
      std::fprintf(stderr, "--trace is required\n");
      return false;
    }
    if (opt.leadZero) {
      for (const double p : opt.pings) {
        if (p != 0.0 || opt.jitterMs != 0.0) {
          std::fprintf(stderr, "--lead-zero requires --pings 0 --jitter 0\n");
          return false;
        }
      }
    }
    return true;
  }

  void WriteJsonEscaped(
    std::FILE* const f,
    const std::string& text
  )
  {
    std::fputc('"', f);
    for (const char ch : text) {
      const auto c = static_cast<unsigned char>(ch);
      if (c == '"' || c == '\\') {
        std::fputc('\\', f);
        std::fputc(static_cast<char>(c), f);
      } else if (c < 0x20u) {
        std::fprintf(f, "\\u%04x", static_cast<unsigned>(c));
      } else {
        std::fputc(static_cast<char>(c), f);
      }
    }
    std::fputc('"', f);
  }

  [[nodiscard]] bool WriteJsonReport(
    const std::string& path,
    const STraceData& trace,
    const SCliOptions& opt,
    const std::vector<SReplayResult>& results,
    const std::map<double, std::pair<double, double>>& mode0React
  )
  {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || f == nullptr) {
      return false;
    }
    std::fprintf(f, "{\n  \"trace\": ");
    WriteJsonEscaped(f, opt.tracePath);
    std::fprintf(
      f,
      ",\n  \"army\": %d,\n  \"beats\": %zu,\n  \"jitterMs\": %.3f,\n  \"seed\": %llu,\n  \"runs\": [\n",
      trace.header.army,
      trace.beats.size(),
      opt.jitterMs,
      static_cast<unsigned long long>(opt.seed)
    );
    for (std::size_t i = 0; i < results.size(); ++i) {
      const SReplayResult& r = results[i];
      const SReplayMetrics& m = r.metrics;
      double dMove = 0.0;
      double dStop = 0.0;
      const auto baseIt = mode0React.find(r.config.pingMs);
      if (baseIt != mode0React.end()) {
        dMove = m.moveReactP50Beats - baseIt->second.first;
        dStop = m.stopReactP50Beats - baseIt->second.second;
      }
      std::fprintf(
        f,
        "    {\n"
        "      \"mode\": %d, \"pingMs\": %.1f, \"leadZero\": %s,\n"
        "      \"moveReactCount\": %llu, \"moveReactP50\": %.4f, \"moveReactP95\": %.4f, \"dMoveReactP50\": %.4f,\n"
        "      \"stopReactCount\": %llu, \"stopReactP50\": %.4f, \"stopReactP95\": %.4f, \"dStopReactP50\": %.4f,\n"
        "      \"stopOvershootMean\": %.4f, \"stopOvershootMax\": %.4f,\n"
        "      \"errDrawnMean\": %.5f, \"errDrawnP95\": %.5f, \"errDrawnMax\": %.5f,\n"
        "      \"errRawMean\": %.5f, \"errRawP95\": %.5f, \"errDisplayMean\": %.5f, \"effectiveLeadMean\": %.4f,\n"
        "      \"backPct\": %.4f, \"slidePct\": %.4f, \"maxStep\": %.4f, \"snaps\": %llu,\n"
        "      \"turnViolations\": %llu, \"correctionMost\": %.4f, \"answerOrderLost\": %llu,\n"
        "      \"samples\": %llu, \"groundNonRevSamples\": %llu,\n"
        "      \"topEpisodes\": [\n",
        r.config.mode,
        r.config.pingMs,
        r.config.leadZero ? "true" : "false",
        static_cast<unsigned long long>(m.moveReactCount),
        m.moveReactP50Beats,
        m.moveReactP95Beats,
        dMove,
        static_cast<unsigned long long>(m.stopReactCount),
        m.stopReactP50Beats,
        m.stopReactP95Beats,
        dStop,
        m.stopOvershootMean,
        m.stopOvershootMax,
        m.errDrawnMean,
        m.errDrawnP95,
        m.errDrawnMax,
        m.errRawMean,
        m.errRawP95,
        m.errDisplayMean,
        m.effectiveLeadMean,
        m.backPct,
        m.slidePct,
        m.maxStep,
        static_cast<unsigned long long>(m.snaps),
        static_cast<unsigned long long>(m.turnViolations),
        m.correctionMost,
        static_cast<unsigned long long>(m.answerOrderLost),
        static_cast<unsigned long long>(m.samples),
        static_cast<unsigned long long>(m.groundNonRevSamples)
      );
      const std::size_t nEp = std::min(opt.topEpisodes, r.episodes.size());
      for (std::size_t ei = 0; ei < nEp; ++ei) {
        const SAnomalyEpisode& ep = r.episodes[ei];
        std::fprintf(
          f,
          "        {\"unitId\": %u, \"from\": %d, \"to\": %d, \"severity\": %.3f, \"maxErr\": %.3f, \"maxStep\": %.3f, "
          "\"slides\": %llu, \"backs\": %llu, \"turnViolations\": %llu, \"cmd\": \"%s\", \"turnDeg\": %.1f, "
          "\"queued\": %s, \"form\": %s, \"engages\": %s, \"approach\": %s, \"hasPath\": %s, \"nbr4\": %u, "
          "\"hover\": %s, \"ground\": %s}%s\n",
          ep.unitId,
          ep.beatStart,
          ep.beatEnd,
          ep.severity,
          ep.maxErr,
          ep.maxStep,
          static_cast<unsigned long long>(ep.slideCount),
          static_cast<unsigned long long>(ep.backCount),
          static_cast<unsigned long long>(ep.turnViolations),
          CommandTypeName(ep.lastCmdType),
          ep.turnAngleDeg,
          ep.queued ? "true" : "false",
          ep.inFormation ? "true" : "false",
          ep.engages ? "true" : "false",
          ep.approach ? "true" : "false",
          ep.hasPath ? "true" : "false",
          ep.neighborsWithin4,
          ep.isHover ? "true" : "false",
          ep.isGroundFollow ? "true" : "false",
          (ei + 1u < nEp) ? "," : ""
        );
      }
      std::fprintf(f, "      ]\n    }%s\n", (i + 1u < results.size()) ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
    std::fclose(f);
    return true;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  SCliOptions opt;
  if (!ParseArgs(argc, argv, opt)) {
    PrintUsage();
    return 1;
  }

  STraceData trace;
  std::string error;
  if (!LoadTraceJsonl(opt.tracePath, trace, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 2;
  }

  std::printf(
    "trace: %s | army=%d beats=%zu map=%.0fx%.0f hmap=%dx%d beatSec=%.3f\n",
    opt.tracePath.c_str(),
    trace.header.army,
    trace.beats.size(),
    trace.header.mapX,
    trace.header.mapZ,
    trace.header.hmapW,
    trace.header.hmapH,
    trace.header.beatSec
  );

  std::vector<SReplayResult> results;
  std::map<double, std::pair<double, double>> mode0React;

  for (const double ping : opt.pings) {
    for (const std::int32_t mode : opt.modes) {
      SReplayRunConfig cfg;
      cfg.mode = mode;
      cfg.pingMs = ping;
      cfg.jitterMs = opt.jitterMs;
      cfg.seed = opt.seed;
      cfg.maxExtrapolate = opt.maxExtrapolate;
      cfg.crowdDamp = opt.crowdDamp;
      cfg.leadAircraft = opt.leadAircraft;
      cfg.filterUnitId = opt.filterUnitId;
      cfg.leadZero = opt.leadZero;
      cfg.windowBeats = opt.windowBeats;
      cfg.dumpUnitId = opt.dumpUnitId;
      cfg.dumpFromBeat = opt.dumpFromBeat;
      cfg.dumpToBeat = opt.dumpToBeat;

      SReplayResult res = RunPredictReplay(trace, cfg);
      if (mode == 0) {
        mode0React[ping] = {res.metrics.moveReactP50Beats, res.metrics.stopReactP50Beats};
      }
      results.push_back(std::move(res));
    }
  }

  std::printf(
    "\n%-4s %-5s | %-11s %-11s %-7s | %-7s %-7s %-7s %-7s %-6s | %-6s %-6s %-6s %-5s %-6s %-7s\n",
    "mode",
    "ping",
    "moveR(d)",
    "stopR(d)",
    "ovshM",
    "errD",
    "errP95",
    "errMax",
    "errRaw",
    "effL",
    "back%",
    "slide%",
    "maxSt",
    "snap",
    "turnV",
    "ansLost"
  );
  std::printf(
    "--------------------------------------------------------------------------------------------------------------"
    "------------------------\n"
  );
  for (const SReplayResult& r : results) {
    const SReplayMetrics& m = r.metrics;
    double dMove = 0.0;
    double dStop = 0.0;
    const auto baseIt = mode0React.find(r.config.pingMs);
    if (baseIt != mode0React.end()) {
      dMove = m.moveReactP50Beats - baseIt->second.first;
      dStop = m.stopReactP50Beats - baseIt->second.second;
    }
    std::printf(
      "%-4d %5.0f | %4.1f(%+4.1f) %4.1f(%+4.1f) %7.2f | %7.3f %7.3f %7.3f %7.3f %6.2f | %6.2f %6.2f %6.2f %5llu %6llu "
      "%7llu\n",
      r.config.mode,
      r.config.pingMs,
      m.moveReactP50Beats,
      dMove,
      m.stopReactP50Beats,
      dStop,
      m.stopOvershootMean,
      m.errDrawnMean,
      m.errDrawnP95,
      m.errDrawnMax,
      m.errRawMean,
      m.effectiveLeadMean,
      m.backPct,
      m.slidePct,
      m.maxStep,
      static_cast<unsigned long long>(m.snaps),
      static_cast<unsigned long long>(m.turnViolations),
      static_cast<unsigned long long>(m.answerOrderLost)
    );
  }

  if (opt.topEpisodes > 0 && !results.empty()) {
    const SReplayResult& show = results.front();
    const std::size_t nEp = std::min(opt.topEpisodes, show.episodes.size());
    std::printf(
      "\ntop %zu episodes (mode=%d ping=%.0fms, total=%zu):\n",
      nEp,
      show.config.mode,
      show.config.pingMs,
      show.episodes.size()
    );
    for (std::size_t i = 0; i < nEp; ++i) {
      const SAnomalyEpisode& ep = show.episodes[i];
      std::printf(
        "  #%-2zu u=%-8u b=[%d..%d] sev=%6.2f err=%5.2f step=%5.2f sld=%llu bck=%llu tv=%llu cmd=%-12s turn=%5.1f "
        "q=%d fm=%d eng=%d app=%d path=%d nbr4=%u hov=%d gnd=%d\n",
        i + 1u,
        ep.unitId,
        ep.beatStart,
        ep.beatEnd,
        ep.severity,
        ep.maxErr,
        ep.maxStep,
        static_cast<unsigned long long>(ep.slideCount),
        static_cast<unsigned long long>(ep.backCount),
        static_cast<unsigned long long>(ep.turnViolations),
        CommandTypeName(ep.lastCmdType),
        ep.turnAngleDeg,
        ep.queued ? 1 : 0,
        ep.inFormation ? 1 : 0,
        ep.engages ? 1 : 0,
        ep.approach ? 1 : 0,
        ep.hasPath ? 1 : 0,
        ep.neighborsWithin4,
        ep.isHover ? 1 : 0,
        ep.isGroundFollow ? 1 : 0
      );
    }
  }

  if (opt.dumpUnitId != 0 && !results.empty()) {
    const SReplayResult& show = results.front();
    std::printf(
      "\ndump episode u=%u b=[%d..%d] (mode=%d ping=%.0fms, %zu frames):\n",
      opt.dumpUnitId,
      opt.dumpFromBeat,
      opt.dumpToBeat,
      show.config.mode,
      show.config.pingMs,
      show.dump.size()
    );
    std::printf(
      "  %-5s %-22s %-22s %-22s %-5s %-15s %-4s %-6s %-6s %-6s\n",
      "beat",
      "true(x,y,z)",
      "raw(x,y,z)",
      "shown(x,y,z)",
      "effL",
      "goal(x,z)",
      "path",
      "err",
      "dYaw",
      "step"
    );
    for (const SDumpFrame& df : show.dump) {
      char bufT[48] = "-";
      char bufR[48] = "-";
      char bufG[48] = "-";
      if (df.hasTruth) {
        std::snprintf(bufT, sizeof(bufT), "%.2f,%.2f,%.2f", df.truth.px, df.truth.py, df.truth.pz);
      }
      if (df.hasRaw) {
        std::snprintf(bufR, sizeof(bufR), "%.2f,%.2f,%.2f", df.raw.px, df.raw.py, df.raw.pz);
      }
      if (df.hasGoal) {
        std::snprintf(bufG, sizeof(bufG), "%.1f,%.1f", df.goalX, df.goalZ);
      }
      std::printf(
        "  %-5d %-22s %-22s %6.2f,%6.2f,%6.2f   %4.2f  %-15s %-4d %6.3f %6.2f %6.3f\n",
        df.beat,
        bufT,
        bufR,
        df.shown.px,
        df.shown.py,
        df.shown.pz,
        df.effLead,
        bufG,
        df.hasPath ? 1 : 0,
        df.err,
        df.dYawDeg,
        df.stepLen
      );
    }
  }

  if (!opt.outJsonPath.empty()) {
    if (!WriteJsonReport(opt.outJsonPath, trace, opt, results, mode0React)) {
      std::fprintf(stderr, "error: failed to write JSON report to %s\n", opt.outJsonPath.c_str());
      return 3;
    }
    std::printf("\nwrote JSON report: %s\n", opt.outJsonPath.c_str());
  }

  return 0;
}
