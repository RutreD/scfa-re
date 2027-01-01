// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #779): the probe curve's text, the build and CPU it belongs to, and when
// it should be measured again. Apart from SimProbe.cpp, so tests compile it without the replay runner.
#include "headless/SimProbe.h"

#include "platform/PlatformDefines.h"
#include "scfa/core/diagnostics/BuildInfo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if SCFA_ARCH_X87 && SCFA_PLATFORM_WINDOWS
#include <intrin.h>
#elif SCFA_ARCH_X87
#include <cpuid.h>
#endif

namespace
{
  constexpr std::int64_t kStaleSeconds = 30LL * 24 * 3600;
} // namespace

std::string scfa::headless::PROBE_Build()
{
  return std::string(scfa::diag::BuildCommitShort()) + " " + scfa::diag::BuildArch();
}

std::string scfa::headless::PROBE_CpuModel()
{
  char brand[49] = {};
#if SCFA_ARCH_X87 && SCFA_PLATFORM_WINDOWS
  int regs[4] = {};
  __cpuid(regs, static_cast<int>(0x80000000u));
  if (static_cast<unsigned>(regs[0]) < 0x80000004u) {
    return {};
  }
  for (int i = 0; i < 3; ++i) {
    __cpuid(reinterpret_cast<int*>(brand + 16 * i), static_cast<int>(0x80000002u) + i);
  }
#elif SCFA_ARCH_X87
  unsigned regs[4] = {};
  if (__get_cpuid(0x80000000u, &regs[0], &regs[1], &regs[2], &regs[3]) == 0 || regs[0] < 0x80000004u) {
    return {};
  }
  for (unsigned i = 0; i < 3; ++i) {
    unsigned* const out = reinterpret_cast<unsigned*>(brand + 16 * i);
    (void)__get_cpuid(0x80000002u + i, &out[0], &out[1], &out[2], &out[3]);
  }
#endif
  std::string model(brand);
  const std::size_t first = model.find_first_not_of(' ');
  const std::size_t last = model.find_last_not_of(' ');
  return first == std::string::npos ? std::string{} : model.substr(first, last - first + 1);
}

namespace
{
  /**
   * A field of the curve text: its separators replaced, so a CPU name can't split it.
   */
  [[nodiscard]] std::string CurveField(
    std::string text
  )
  {
    for (char& ch : text) {
      if (ch == '|' || ch == ';' || ch == ':') {
        ch = ' ';
      }
    }
    return text;
  }

  [[nodiscard]] std::vector<std::string> Split(
    const std::string& text,
    const char separator
  )
  {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    for (;;) {
      const std::size_t end = text.find(separator, begin);
      parts.push_back(text.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
      if (end == std::string::npos) {
        return parts;
      }
      begin = end + 1;
    }
  }

  /**
   * A number of the curve text within [low, high]; nan, inf and anything out of range are refused, as other players
   * send this text.
   */
  [[nodiscard]] bool ToNumber(
    const std::string& text,
    double& out,
    const double low,
    const double high
  )
  {
    if (text.empty()) {
      return false;
    }
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return end != nullptr && *end == '\0' && std::isfinite(out) && out >= low && out <= high;
  }

  /**
   * Limits of a curve the parser accepts: the probe writes 6 steps of at most 8,000 units.
   */
  constexpr std::size_t kMaxCurveText = 4096;
  constexpr std::size_t kMaxCurveSteps = 32;
  constexpr double kMaxStepUnits = 1.0e6;
  constexpr double kMaxStepMs = 1.0e5;

  /**
   * FAF's score for each ms of the regular beat at 5,000 units. On three PCs it was between 3.3 (a Core i9 desktop) and
   * 7.5 (a Xeon Gold server), so 5 was about 1.5 times off at most (tools/simspeed/README.md).
   */
  constexpr double kFafScoreUnits = 5000.0;
  constexpr double kFafScorePerMs = 5.0;
} // namespace

std::string scfa::headless::PROBE_FormatCurve(
  const SProbeCurve& curve
)
{
  char number[64];
  std::string text = "1|" + CurveField(curve.build) + "|" + CurveField(curve.cpu) + "|" +
    std::to_string(curve.logicalCpus) + "|" + std::to_string(curve.unixTime) + "|";
  std::snprintf(number, sizeof(number), "%.2f|%.4f|%.6e|", curve.seconds, curve.gcBaseMs, curve.gcMsPerByte);
  text += number;
  for (std::size_t i = 0; i < curve.steps.size(); ++i) {
    const SProbeCurveStep& step = curve.steps[i];
    std::snprintf(
      number,
      sizeof(number),
      "%s%d:%.4f:%.4f:%.4f",
      i == 0 ? "" : ";",
      step.units,
      step.meanMs,
      step.medianMs,
      step.p99Ms
    );
    text += number;
  }
  return text;
}

bool scfa::headless::PROBE_ParseCurve(
  const std::string& text,
  SProbeCurve& out
)
{
  if (text.size() > kMaxCurveText) {
    return false;
  }
  const std::vector<std::string> fields = Split(text, '|');
  if (fields.size() != 9 || fields[0] != "1") {
    return false;
  }
  SProbeCurve curve;
  curve.build = fields[1];
  curve.cpu = fields[2];
  double cpus = 0.0;
  double unixTime = 0.0;
  if (
    !ToNumber(fields[3], cpus, 0.0, 1.0e5) || !ToNumber(fields[4], unixTime, 0.0, 1.0e12) ||
    !ToNumber(fields[5], curve.seconds, 0.0, 1.0e6) || !ToNumber(fields[6], curve.gcBaseMs, -kMaxStepMs, kMaxStepMs) ||
    !ToNumber(fields[7], curve.gcMsPerByte, -1.0, 1.0)
  ) {
    return false;
  }
  curve.logicalCpus = static_cast<int>(cpus);
  curve.unixTime = static_cast<std::int64_t>(unixTime);
  const std::vector<std::string> items = Split(fields[8], ';');
  if (items.size() < 2 || items.size() > kMaxCurveSteps) {
    return false;
  }
  for (const std::string& item : items) {
    const std::vector<std::string> parts = Split(item, ':');
    double units = 0.0;
    SProbeCurveStep step;
    if (
      parts.size() != 4 || !ToNumber(parts[0], units, 0.0, kMaxStepUnits) ||
      !ToNumber(parts[1], step.meanMs, 0.0, kMaxStepMs) || !ToNumber(parts[2], step.medianMs, 0.0, kMaxStepMs) ||
      !ToNumber(parts[3], step.p99Ms, 0.0, kMaxStepMs)
    ) {
      return false;
    }
    step.units = static_cast<int>(units);
    // The predictor interpolates between steps, so their unit counts must rise.
    if (!curve.steps.empty() && step.units <= curve.steps.back().units) {
      return false;
    }
    curve.steps.push_back(step);
  }
  out = std::move(curve);
  return true;
}

double scfa::headless::PROBE_BeatAt(
  const SProbeCurve& curve,
  const double units
)
{
  const std::vector<SProbeCurveStep>& steps = curve.steps;
  if (steps.size() < 2) {
    return steps.empty() ? 0.0 : steps.front().meanMs;
  }
  std::size_t i = 1;
  while (i + 1 < steps.size() && steps[i].units < units) {
    ++i;
  }
  const SProbeCurveStep& a = steps[i - 1];
  const SProbeCurveStep& b = steps[i];
  const double span = static_cast<double>(b.units - a.units);
  const double t = span > 0.0 ? (units - a.units) / span : 0.0;
  return a.meanMs + t * (b.meanMs - a.meanMs);
}

int scfa::headless::PROBE_FafCpuScore(
  const SProbeCurve& curve
)
{
  if (curve.steps.empty()) {
    return 0;
  }
  constexpr double kMost = 100000.0;
  return static_cast<int>(std::clamp(std::round(PROBE_BeatAt(curve, kFafScoreUnits) * kFafScorePerMs), 1.0, kMost));
}

int scfa::headless::PROBE_CorrectedCpuScore(
  const SProbeCurve& curve,
  const int stored
)
{
  // The text the curve is stored as rounds its times, so the old number can be one off.
  const double old = PROBE_BeatAt(curve, kFafScoreUnits) * 10.0;
  return !curve.steps.empty() && std::abs(stored - old) <= 1.5 ? PROBE_FafCpuScore(curve) : stored;
}

bool scfa::headless::PROBE_CurveStale(
  const SProbeCurve& curve,
  const std::int64_t nowUnix
)
{
  return curve.build != CurveField(PROBE_Build()) || curve.cpu != CurveField(PROBE_CpuModel()) ||
    curve.logicalCpus != static_cast<int>(std::thread::hardware_concurrency()) ||
    nowUnix - curve.unixTime > kStaleSeconds || nowUnix < curve.unixTime;
}

scfa::headless::SProbeWorkers scfa::headless::PROBE_WorkersOf(
  const SProbePool& sim,
  const SProbePool& collector
)
{
  // The collections run on their own pool while that has, or will ask for, more threads than there are sim workers.
  // Without a sim worker they use no thread (GetActiveGcPool), and their own pool is never asked for any.
  const bool ownPool = sim.has != 0u && collector.has > sim.has;
  return {
    static_cast<int>(sim.has),
    sim.has == 0u ? 0 : static_cast<int>(std::max(sim.has, collector.has)),
    static_cast<int>(sim.asked),
    static_cast<int>(std::max(sim.asked, collector.asked)),
    sim.known && (!ownPool || collector.known)
  };
}

bool scfa::headless::PROBE_WorkersChanged(
  const SProbeWorkers& measured,
  const SProbeWorkers& game
)
{
  const auto changed = [&game](const int had, const int hadAsked, const int has, const int asks) {
    return had >= 0 && ((hadAsked >= 0 ? hadAsked : had) != (asks >= 0 ? asks : has) || (game.given && had != has));
  };
  return changed(measured.sim, measured.askedSim, game.sim, game.askedSim) ||
    changed(measured.collections, measured.askedCollections, game.collections, game.askedCollections);
}
