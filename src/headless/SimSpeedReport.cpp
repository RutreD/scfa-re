// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimSpeedReport.h"

#include "moho/sim/DesyncTelemetry.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace
{
  /**
   * Unit counts a report's beats are grouped by: from each to the next, the last one open.
   */
  constexpr std::array<double, 12>
    kUnitSteps{0.0, 250.0, 500.0, 1000.0, 1500.0, 2000.0, 3000.0, 4000.0, 5000.0, 6500.0, 8000.0, 10000.0};

  constexpr std::uint32_t kBeatsPerMinute = 600; // a beat is 100 ms of game time

  /**
   * The beats of one unit range.
   */
  struct SUnitRange
  {
    std::vector<double> regular;
    std::vector<double> collected;
  };

  /**
   * The beats of one game minute.
   */
  struct SMinute
  {
    std::uint32_t minute = 0;
    std::uint32_t units = 0;
    std::uint32_t heapKb = 0;
    std::uint64_t firstAt = 0; // when the last beat before it ended, or its own first one at the game's start
    std::uint64_t lastAt = 0;
    std::vector<double> beats;
  };

  [[nodiscard]] std::string Fixed(
    const double value,
    const int digits
  )
  {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    return text;
  }

  [[nodiscard]] std::size_t RangeOf(
    const double units
  )
  {
    std::size_t range = 0;
    while (range + 1 < kUnitSteps.size() && units >= kUnitSteps[range + 1]) {
      ++range;
    }
    return range;
  }
} // namespace

std::string scfa::headless::SIMSPEED_MapFolder(
  const std::string& mapFile
)
{
  const std::size_t fileAt = mapFile.find_last_of("/\\");
  if (fileAt == std::string::npos || fileAt == 0) {
    return {};
  }
  const std::size_t folderAt = mapFile.find_last_of("/\\", fileAt - 1);
  return mapFile.substr(folderAt == std::string::npos ? 0 : folderAt + 1, fileAt - (folderAt + 1));
}

std::string scfa::headless::SIMSPEED_ReportJson(
  const SSimSpeedReportGame& game,
  const std::string& curve,
  const SSimSpeedCorrection& correction,
  const std::vector<moho::SSimLoadRecord>& records
)
{
  std::array<SUnitRange, kUnitSteps.size()> ranges;
  std::vector<SMinute> minutes;
  std::vector<double> dispatch;
  std::uint32_t units = 0;
  std::uint32_t heapKb = 0;
  std::uint64_t firstAt = 0;
  std::uint64_t lastAt = 0;
  for (const moho::SSimLoadRecord& record : records) {
    if (record.kind == moho::SSimLoadRecord::EKind::Load) {
      units = record.units;
      heapKb = record.luaKilobytes;
      continue;
    }
    if (record.kind != moho::SSimLoadRecord::EKind::Dispatch) {
      continue;
    }
    const double ms = static_cast<double>(record.dispatchNanoseconds) / 1.0e6;
    const std::uint32_t minute = record.beat / kBeatsPerMinute;
    if (dispatch.empty()) {
      firstAt = record.atNanoseconds;
      lastAt = record.atNanoseconds;
    }
    if (minutes.empty() || minutes.back().minute != minute) {
      SMinute next;
      next.minute = minute;
      next.firstAt = lastAt;
      minutes.push_back(std::move(next));
    }
    dispatch.push_back(ms);
    lastAt = record.atNanoseconds;
    SMinute& last = minutes.back();
    last.units = units;
    last.heapKb = heapKb;
    last.lastAt = lastAt;
    last.beats.push_back(ms);
    SUnitRange& range = ranges[RangeOf(units)];
    (record.collections > 0u ? range.collected : range.regular).push_back(ms);
  }
  if (dispatch.size() < kSimSpeedReportMinBeats) {
    return {};
  }

  const auto seconds = [](const std::uint64_t from, const std::uint64_t to) {
    return to > from ? static_cast<double>(to - from) / 1.0e9 : 0.0;
  };
  std::string out = "{\"format\":1,\"build\":" + moho::TELEMETRY_JsonString(game.build) +
    ",\"cpus\":" + std::to_string(game.logicalCpus) + ",\"game\":{\"id\":" + moho::TELEMETRY_JsonString(game.id) +
    ",\"map\":" + moho::TELEMETRY_JsonString(game.map) + ",\"map_size\":" + Fixed(game.game.mapSize, 0) +
    ",\"players\":" + std::to_string(game.game.players) + ",\"ai\":" + (game.game.ai ? "true" : "false") +
    ",\"sim_mods\":" + std::to_string(game.simMods) + "}";
  out += ",\"curve\":" + moho::TELEMETRY_JsonString(curve) +
    ",\"correction\":{\"games\":" + std::to_string(correction.count) + ",\"factor\":" + Fixed(correction.factor, 4) +
    "}";

  // The prediction's own terms (SSimSpeedPrediction), from this PC's beats alone.
  const SSimSpeedOutcome outcome = SIMSPEED_Outcome(dispatch, game.game);
  out += ",\"outcome\":{\"beats\":" + std::to_string(dispatch.size()) +
    ",\"seconds\":" + Fixed(seconds(firstAt, lastAt), 1) + ",\"speed\":" + std::to_string(outcome.speed) +
    ",\"lowest\":" + std::to_string(outcome.lowest) + ",\"below\":" + Fixed(outcome.belowShare, 4) +
    ",\"slow_minute\":" + Fixed(outcome.slowMinute, 1) + ",\"p99_ms\":" + Fixed(outcome.p99Ms, 3) + "}";

  out += ",\"by_units\":[";
  bool first = true;
  for (std::size_t i = 0; i < ranges.size(); ++i) {
    const SUnitRange& range = ranges[i];
    if (range.regular.empty() && range.collected.empty()) {
      continue;
    }
    out += std::string(first ? "" : ",") + "{\"from\":" + Fixed(kUnitSteps[i], 0) +
      ",\"beats\":" + std::to_string(range.regular.size());
    if (!range.regular.empty()) {
      out += ",\"p50_ms\":" + Fixed(SIMSPEED_Quantile(range.regular, 0.5), 3) +
        ",\"p99_ms\":" + Fixed(SIMSPEED_Quantile(range.regular, 0.99), 3);
    }
    out += ",\"collections\":" + std::to_string(range.collected.size());
    if (!range.collected.empty()) {
      out += ",\"collection_p50_ms\":" + Fixed(SIMSPEED_Quantile(range.collected, 0.5), 3);
    }
    out += "}";
    first = false;
  }

  // One row per minute, columns named once: a long game's report stays small.
  out += "],\"minute_columns\":[\"minute\",\"beats\",\"seconds\",\"units\",\"heap_kb\",\"p50_ms\",\"p99_ms\"]"
         ",\"minutes\":[";
  for (std::size_t i = 0; i < minutes.size() && i < kSimSpeedReportMaxMinutes; ++i) {
    const SMinute& m = minutes[i];
    out += std::string(i == 0 ? "" : ",") + "[" + std::to_string(m.minute) + "," + std::to_string(m.beats.size()) +
      "," + Fixed(seconds(m.firstAt, m.lastAt), 1) + "," + std::to_string(m.units) + "," + std::to_string(m.heapKb) +
      "," + Fixed(SIMSPEED_Quantile(m.beats, 0.5), 2) + "," + Fixed(SIMSPEED_Quantile(m.beats, 0.99), 2) + "]";
  }
  out += "]}";
  return out;
}
