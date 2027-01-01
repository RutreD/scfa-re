// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

// Added in our engine implementation (issue #779): the sim-speed probe inside the game. It plays the probe replay
// (data/scfa/maps/scfa_probe, the workload of headless/SimProbeReplay.h) on a thread of its own, with
// no world session and no window, the way headless plays a replay, while the menu or the lobby keeps running. It
// loads the map with a session loader of its own, which shares process-wide load state with the game's loader, so the
// two never load at once: it doesn't start while a session or a map load of the game's runs, and a game that starts
// or a map the lobby prefetches stops it first (`gStopBackgroundSim`), as does the app's shutdown. While a player is on
// the way back into a match it neither runs nor starts (`gHoldBackgroundSim`): the match waits for that player.
//
// The result is this PC's curve: the mean dispatch time of the regular beats at each unit step and a line through the
// collections' times over the Lua heap. It goes to the log (`simprobe:` lines), to the curve file when one is named
// (the format tools/simspeed/probe.py writes, which predict.py reads), and to the preferences: `SimProbeCurve`, the
// whole curve as text (PROBE_FormatCurve), `CPUBenchmark`, the curve on the scale of FAF's own CPU score
// (PROBE_FafCpuScore), which players without our lobby see, and `SimProbeWorkers` and `SimProbeGcWorkers`, the threads
// it ran with (SProbeWorkers): as many as a game here has, since more would measure another game than the one that is
// played. Steps and collections are measured as probe.py measures them (headless/SimProbeMeasure.h). The probe takes at
// most kSimProbeLimitSeconds: a PC that needs longer gets a curve of the steps it passed by then. A step that another
// program disturbed is measured again when a second run of the whole workload still fits.

#include <cstdint>
#include <vector>

namespace scfa::headless
{
  /**
   * One measured step of a probe curve.
   */
  struct SProbeCurveStep
  {
    int units = 0;
    double meanMs = 0.0;   // mean regular dispatch time
    double medianMs = 0.0; // median regular dispatch time
    double p99Ms = 0.0;    // 99th percentile of the regular dispatch times
  };

  /**
   * A PC's probe curve and what it was measured on.
   */
  struct SProbeCurve
  {
    std::string build;   // PROBE_Build() of the build that measured it
    std::string cpu;     // PROBE_CpuModel()
    int logicalCpus = 0; // std::thread::hardware_concurrency()
    std::int64_t unixTime = 0;
    double seconds = 0.0;  // how long the probe took
    double gcBaseMs = 0.0; // a collection's time G(H) = gcBaseMs + gcMsPerByte * H
    double gcMsPerByte = 0.0;
    std::vector<SProbeCurveStep> steps;
  };

  /**
   * The text `SimProbeCurve` holds: "1|build|cpu|cpus|unix time|seconds|gc base|gc per
   * byte|units:mean:median:p99;...".
   */
  [[nodiscard]] std::string PROBE_FormatCurve(const SProbeCurve& curve);

  /**
   * Reads PROBE_FormatCurve's text; false when it isn't one (another version, a damaged preference).
   */
  [[nodiscard]] bool PROBE_ParseCurve(const std::string& text, SProbeCurve& out);

  /**
   * The curve's regular beat at `units`, in ms: linear between the steps, the last one's line continued.
   */
  [[nodiscard]] double PROBE_BeatAt(const SProbeCurve& curve, double units);

  /**
   * The curve as FAF's CPU score: the time its lobby's Lua loop takes, in 1/100 s, drawn from 0 (fastest) to 450. That
   * loop runs no sim, so this is a rough match (tools/simspeed/README.md, "The lobby"). 0 without a curve.
   */
  [[nodiscard]] int PROBE_FafCpuScore(const SProbeCurve& curve);

  /**
   * What CPUBenchmark should hold when it holds `stored` beside this curve. Builds of December 2026 stored the beat at
   * 5,000 units in tenths of a ms: such a number becomes PROBE_FafCpuScore, any other stays, as FAF measured it.
   */
  [[nodiscard]] int PROBE_CorrectedCpuScore(const SProbeCurve& curve, int stored);

  /**
   * The build a curve belongs to: the commit and the architecture.
   */
  [[nodiscard]] std::string PROBE_Build();

  /**
   * This PC's CPU model as the CPU reports it, or "" where it can't be read.
   */
  [[nodiscard]] std::string PROBE_CpuModel();

  /**
   * Whether a stored curve should be measured again here: another build, CPU or CPU count, or older than 30 days.
   */
  [[nodiscard]] bool PROBE_CurveStale(const SProbeCurve& curve, std::int64_t nowUnix);

  /**
   * The threads a sim runs with besides its own: the sim workers, and those of its Lua collections.
   */
  struct SProbeWorkers
  {
    int sim = -1; // -1: not known, a build that didn't store it measured the curve
    int collections = -1;
    /**
     * What the settings asked for when the system gave the numbers above; -1: not known, and taken for the same.
     */
    int askedSim = -1;
    int askedCollections = -1;
    bool given = true; // false: nothing was asked of the system yet, and it may give fewer
  };

  /**
   * One worker pool: the threads its setting asks for, those it has or will ask for, and whether it asked yet.
   */
  struct SProbePool
  {
    unsigned int asked = 0;
    unsigned int has = 0;
    bool known = false;
  };

  /**
   * What a sim with these pools runs with.
   */
  [[nodiscard]] SProbeWorkers PROBE_WorkersOf(const SProbePool& sim, const SProbePool& collector);

  /**
   * What a game started here now would have: what the pools got, or what they will ask for.
   */
  [[nodiscard]] SProbeWorkers PROBE_GameWorkers();

  /**
   * Whether a curve measured with `measured` doesn't stand for a game with `game`; a count not known fits. A PC that
   * gave fewer threads than asked keeps its curve as long as the settings ask for the same and it gives no others.
   */
  [[nodiscard]] bool PROBE_WorkersChanged(const SProbeWorkers& measured, const SProbeWorkers& game);

  /**
   * What the probe does now, for the UI.
   */
  struct SProbeState
  {
    bool running = false;
    int step = -1;        // the step it measures, from 0 (the baseline), or -1 while it loads
    int steps = 0;        // steps in a run, baseline included
    double elapsed = 0.0; // seconds since it started, while it runs
    int finished = 0;     // runs that ended in this process, whatever their outcome
    std::string outcome;  // the last run's: "done", "stopped", "failed", or "" before the first
  };

  [[nodiscard]] SProbeState PROBE_State();

  /**
   * Starts the probe on its own thread; false when one runs already, or a game's session or map load is under way.
   * `curvePath`: where to write the curve file, or "".
   */
  bool PROBE_Start(const std::string& curvePath);

  /**
   * Asks a running probe to stop at its next beat and waits until its thread has ended.
   */
  void PROBE_StopAndWait();

  /**
   * While held a running probe ends at its next beat, not waited for, and none starts (`gHoldBackgroundSim`).
   */
  void PROBE_Hold(bool hold);

  /**
   * Whether a probe runs now.
   */
  [[nodiscard]] bool PROBE_Running();
} // namespace scfa::headless
