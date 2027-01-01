// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimProbeMeasure.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <numeric>

namespace
{
  /**
   * Per step, the mean of its second half's regular beats over its first half's on an undisturbed PC, from the
   * baseline: the median of 60 runs on 20 CI machines (tools/simspeed/probe.py HALVES_TREND, the same numbers).
   */
  constexpr double kHalvesTrend[] = {1.470, 0.993, 1.176, 0.840, 1.093, 0.959};

  [[nodiscard]] double Mean(
    const std::vector<std::pair<std::uint32_t, double>>& beats,
    const std::size_t from,
    const std::size_t to
  )
  {
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) {
      sum += beats[i].second;
    }
    return to > from ? sum / static_cast<double>(to - from) : 0.0;
  }

  /**
   * The units the load samples inside the step saw, as probe.py takes them: the curves of both must agree.
   */
  [[nodiscard]] int SampledUnits(
    const std::vector<moho::SSimLoadRecord>& records,
    const int begin,
    const int end,
    const int logged
  )
  {
    std::vector<std::uint32_t> sampled;
    for (const moho::SSimLoadRecord& r : records) {
      const int beat = static_cast<int>(r.beat);
      if (r.kind == moho::SSimLoadRecord::EKind::Load && beat >= begin && beat <= end) {
        sampled.push_back(r.units);
      }
    }
    if (sampled.empty()) {
      return logged;
    }
    std::sort(sampled.begin(), sampled.end());
    const std::size_t half = sampled.size() / 2;
    return sampled.size() % 2 != 0 ? static_cast<int>(sampled[half])
                                   : static_cast<int>((sampled[half - 1] + sampled[half]) / 2u);
  }
} // namespace

scfa::headless::SProbeParts scfa::headless::PROBE_Measured(
  const std::map<int, SProbeStepMark>& marks,
  const std::vector<moho::SSimLoadRecord>& records
)
{
  SProbeParts out;
  int lastBeat = -1;
  for (const moho::SSimLoadRecord& r : records) {
    if (r.kind == moho::SSimLoadRecord::EKind::Dispatch) {
      lastBeat = std::max(lastBeat, static_cast<int>(r.beat));
      if (r.collections > 0u && r.markNanoseconds > 0u) {
        // A forced collection can follow a natural one in the same beat: their mean, which a straight line keeps.
        const double count = static_cast<double>(r.collections);
        out.collections.push_back(
          {r.beat,
           static_cast<double>(r.collectedBytes) / count,
           static_cast<double>(r.markNanoseconds) / 1.0e6 / count,
           static_cast<double>(r.sweepNanoseconds) / 1.0e6 / count,
           static_cast<double>(r.dispatchNanoseconds) / 1.0e6}
        );
      }
    }
  }
  for (const auto& [step, mark] : marks) {
    if (mark.begin < 0) {
      continue;
    }
    const bool whole = mark.end >= 0;
    const int end = whole ? mark.end : lastBeat;
    SProbeStepResult s;
    s.step = step;
    s.whole = whole;
    s.units = SampledUnits(records, mark.begin, end, mark.units);
    for (const moho::SSimLoadRecord& r : records) {
      const int beat = static_cast<int>(r.beat);
      if (
        r.kind == moho::SSimLoadRecord::EKind::Dispatch && r.collections == 0u && beat >= mark.begin + kSimProbeTrim &&
        beat <= end - kSimProbeTrim
      ) {
        s.regular.emplace_back(r.beat, static_cast<double>(r.dispatchNanoseconds) / 1.0e6);
      }
    }
    if (s.regular.empty() || (!whole && s.regular.size() < kSimProbePartialBeats)) {
      continue;
    }
    std::vector<double> sorted;
    for (const auto& [beat, ms] : s.regular) {
      sorted.push_back(ms);
    }
    std::sort(sorted.begin(), sorted.end());
    s.meanMs = std::accumulate(sorted.begin(), sorted.end(), 0.0) / static_cast<double>(sorted.size());
    s.medianMs = sorted[sorted.size() / 2];
    s.p99Ms = sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(0.99 * static_cast<double>(sorted.size())))];
    out.steps.push_back(std::move(s));
  }
  return out;
}

double scfa::headless::PROBE_HalvesDifference(
  const SProbeStepResult& step
)
{
  const std::size_t half = step.regular.size() / 2;
  if (half < 2 || step.step < 0 || step.step >= static_cast<int>(std::size(kHalvesTrend))) {
    return 0.0;
  }
  const double first = Mean(step.regular, 0, half);
  const double second = Mean(step.regular, half, step.regular.size()) / kHalvesTrend[step.step];
  const double faster = std::min(first, second);
  return faster > 0.0 ? std::max(first, second) / faster - 1.0 : 0.0;
}

std::vector<int> scfa::headless::PROBE_DisturbedSteps(
  const SProbeParts& parts
)
{
  std::vector<int> out;
  for (const SProbeStepResult& s : parts.steps) {
    if (s.meanMs >= kSimProbeHalvesMinMs && PROBE_HalvesDifference(s) > kSimProbeHalvesLimit) {
      out.push_back(s.step);
    }
  }
  return out;
}

bool scfa::headless::PROBE_SecondRunFits(
  const double firstRunSeconds,
  const double secondsSoFar
)
{
  return secondsSoFar + firstRunSeconds <= kSimProbeLimitSeconds;
}

scfa::headless::SProbeParts scfa::headless::PROBE_Repaired(
  SProbeParts first,
  const SProbeParts& second
)
{
  for (SProbeStepResult& step : first.steps) {
    for (const SProbeStepResult& again : second.steps) {
      if (again.step == step.step && again.whole && again.meanMs < step.meanMs) {
        step = again;
        break;
      }
    }
  }
  first.collections.insert(first.collections.end(), second.collections.begin(), second.collections.end());
  return first;
}

std::pair<double, double> scfa::headless::PROBE_CollectionLine(
  const std::vector<SProbeCollection>& collections
)
{
  if (collections.empty()) {
    return {0.0, 0.0};
  }
  const double count = static_cast<double>(collections.size());
  double heap = 0.0;
  double ms = 0.0;
  for (const SProbeCollection& c : collections) {
    heap += c.heapBytes / count;
    ms += (c.markMs + c.sweepMs) / count;
  }
  double sxx = 0.0;
  double sxy = 0.0;
  for (const SProbeCollection& c : collections) {
    sxx += (c.heapBytes - heap) * (c.heapBytes - heap);
    sxy += (c.heapBytes - heap) * (c.markMs + c.sweepMs - ms);
  }
  const double k = sxx > 0.0 ? sxy / sxx : 0.0;
  return {ms - k * heap, k};
}
