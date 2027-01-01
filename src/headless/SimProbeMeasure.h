// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #779): what the sim-speed probe (headless/SimProbe.h) makes of a run's
// load records. Per step the mean of the regular beats, for all steps the collections with the heap and the time the
// sim thread measured, whether something else took the CPU during a step, and how a second run repairs that.
// tools/simspeed/probe.py measures headless runs the same way.

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "moho/sim/SimBeatTimes.h"

namespace scfa::headless
{
  /**
   * A step's beats, from the script's `PROBE STEP` and `PROBE END` lines; -1 for a line not logged yet.
   */
  struct SProbeStepMark
  {
    int begin = -1;
    int end = -1;
    int units = 0;
  };

  struct SProbeStepResult
  {
    int step = 0; // 0 is the baseline
    int units = 0;
    bool whole = true; // false: the run ended inside it
    double meanMs = 0.0;
    double medianMs = 0.0;
    double p99Ms = 0.0;
    std::vector<std::pair<std::uint32_t, double>> regular; // beat, ms: the beats without a collection
  };

  /**
   * A beat's collection, or the mean of its collections when it ran two.
   */
  struct SProbeCollection
  {
    std::uint32_t beat = 0;
    double heapBytes = 0.0;
    double markMs = 0.0;
    double sweepMs = 0.0;
    double dispatchMs = 0.0;
  };

  /**
   * The steps and collections a run measured.
   */
  struct SProbeParts
  {
    std::vector<SProbeStepResult> steps; // in step order from the baseline
    std::vector<SProbeCollection> collections;
  };

  /**
   * Beats left out at each end of a step, as probe.py.
   */
  inline constexpr int kSimProbeTrim = 2;
  /**
   * A step the time limit cut short counts with at least this many regular beats, half a whole step's.
   */
  inline constexpr std::size_t kSimProbePartialBeats = 40;
  /**
   * The probe ends after this long: what it measured by then is the curve.
   */
  inline constexpr double kSimProbeLimitSeconds = 60.0;
  /**
   * The least a curve needs: the baseline and two load steps.
   */
  inline constexpr std::size_t kSimProbeMinSteps = 3;
  /**
   * A step whose halves differ by more than this from what its workload explains is measured again.
   */
  inline constexpr double kSimProbeHalvesLimit = 0.15;
  /**
   * Beats shorter than this are too close to the timer's and the system's own noise for that.
   */
  inline constexpr double kSimProbeHalvesMinMs = 2.0;

  /**
   * Per step the regular beats inside it, kSimProbeTrim left out at each end, and every collection the sim thread
   * ran. A step that began and never ended counts up to its last beat, with kSimProbePartialBeats or more.
   */
  [[nodiscard]] SProbeParts
  PROBE_Measured(const std::map<int, SProbeStepMark>& marks, const std::vector<moho::SSimLoadRecord>& records);

  /**
   * How far a step's second half is from its first, relative to the faster, after taking out what the step's own
   * workload does (units meet, fight and die alike on every PC): 0 for a step no other program disturbed.
   */
  [[nodiscard]] double PROBE_HalvesDifference(const SProbeStepResult& step);

  /**
   * The steps to measure again: whole ones whose halves differ by more than kSimProbeHalvesLimit.
   */
  [[nodiscard]] std::vector<int> PROBE_DisturbedSteps(const SProbeParts& parts);

  /**
   * Whether a second run fits in kSimProbeLimitSeconds. It has to start from the empty map again, as a step's cost
   * depends on the fighting before it.
   */
  [[nodiscard]] bool PROBE_SecondRunFits(double firstRunSeconds, double secondsSoFar);

  /**
   * Every step from the run where it was faster, as another program only ever adds time, and the collections of both.
   * Not only the uneven steps: work that lasts through a step slows both its halves and shows in neither. A step the
   * second run didn't finish has other work in it and is left out.
   */
  [[nodiscard]] SProbeParts PROBE_Repaired(SProbeParts first, const SProbeParts& second);

  /**
   * Least squares G(H) = c + k H over the collections' times and heaps: { c, k }; { 0, 0 } without any.
   */
  [[nodiscard]] std::pair<double, double> PROBE_CollectionLine(const std::vector<SProbeCollection>& collections);
} // namespace scfa::headless
