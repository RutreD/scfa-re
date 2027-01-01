// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimProbe.h"

#include "headless/ReplayRunner.h"
#include "headless/SimProbeMeasure.h"
#include "headless/SimProbeReplay.h"
#include "moho/console/CConFunc.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimBeatTimes.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WldSessionState.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace
{
  using scfa::headless::kSimProbeSteps;
  constexpr int kLoggedUnits = 5000; // the log line names the regular beat at this many probe units
  constexpr const char* kRoot = "/scfa/maps/scfa_probe";

  std::atomic<bool> gRunning{false};
  std::atomic<bool> gStop{false};
  std::atomic<bool> gHeld{false}; // PROBE_Hold
  std::mutex gThreadLock;
  std::atomic<int> gStep{-1};
  std::atomic<int> gFinished{0};
  std::atomic<std::int64_t> gStartedAt{0}; // steady clock, nanoseconds
  std::mutex gOutcomeLock;
  std::string gOutcome;

  /**
   * Ends a run: its outcome for PROBE_State, and the probe no longer running.
   */
  void Finish(
    const char* const outcome
  )
  {
    {
      const std::lock_guard<std::mutex> lock(gOutcomeLock);
      gOutcome = outcome;
    }
    gFinished.fetch_add(1);
    gStep.store(-1);
    gRunning.store(false);
  }

  /**
   * The probe's thread; one still running when the process ends is stopped and waited for.
   */
  struct SProbeThread
  {
    std::thread thread;

    ~SProbeThread()
    {
      if (thread.joinable()) {
        gStop.store(true);
        thread.join();
      }
    }
  };

  /**
   * Stopped before the end by `gStopBackgroundSim`, which is PROBE_StopAndWait.
   */
  SProbeThread gProbe;

  using scfa::headless::SProbeCollection;
  using scfa::headless::SProbeParts;
  using scfa::headless::SProbeStepMark;
  using scfa::headless::SProbeStepResult;

  /**
   * The script's `PROBE STEP` and `PROBE END` lines, which it logs from the probe's sim thread.
   */
  class ProbeLogWatch final : public scfa::LogTarget
  {
  public:
    ProbeLogWatch()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      const scfa::LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>& context,
      const int previousDepth
    ) override
    {
      (void)level;
      (void)context;
      (void)previousDepth;
      const char* const text = std::strstr(message.c_str(), "PROBE ");
      if (text == nullptr) {
        return;
      }
      int step = 0;
      int units = 0;
      int tick = 0;
      const std::lock_guard<std::mutex> lock(mLock);
      if (std::sscanf(text, "PROBE STEP %d units=%d begin=%d", &step, &units, &tick) == 3) {
        mSteps[step].begin = tick;
        mSteps[step].units = units;
        gStep.store(step);
      } else if (std::sscanf(text, "PROBE END %d tick=%d", &step, &tick) == 2) {
        mSteps[step].end = tick;
      }
    }

    /**
     * The beat `step` ended at, or -1.
     */
    [[nodiscard]] int EndOf(
      const int step
    )
    {
      const std::lock_guard<std::mutex> lock(mLock);
      const auto found = mSteps.find(step);
      return found != mSteps.end() ? found->second.end : -1;
    }

    [[nodiscard]] std::map<int, SProbeStepMark> Steps()
    {
      const std::lock_guard<std::mutex> lock(mLock);
      return mSteps;
    }

  private:
    std::mutex mLock;
    std::map<int, SProbeStepMark> mSteps;
  };

  void WriteCurve(
    const std::string& path,
    const std::vector<SProbeStepResult>& steps,
    const std::vector<SProbeCollection>& collections,
    const double c,
    const double k,
    const std::vector<int>& repeated,
    const double seconds,
    const scfa::headless::SProbeWorkers& workers
  )
  {
    std::FILE* const file = std::fopen(path.c_str(), "w");
    if (file == nullptr) {
      scfa::Warnf("simprobe: cannot write %s", path.c_str());
      return;
    }
    std::fprintf(
      file,
      "{\"format\": 1, \"cpu\": null, \"workers\": %d, \"gcWorkers\": %d, \"source\": \"game\", \"seconds\": %.2f,\n",
      workers.sim,
      workers.collections,
      seconds
    );
    std::fprintf(file, " \"steps\": [");
    for (std::size_t i = 0; i < steps.size(); ++i) {
      const SProbeStepResult& s = steps[i];
      std::fprintf(
        file,
        "%s\n  {\"step\": %d, \"units\": %d, \"mean_ms\": %.4f, \"median_ms\": %.4f, \"halves\": %.4f, \"regular_ms\": "
        "[",
        i == 0 ? "" : ",",
        s.step,
        s.units,
        s.meanMs,
        s.medianMs,
        scfa::headless::PROBE_HalvesDifference(s)
      );
      for (std::size_t j = 0; j < s.regular.size(); ++j) {
        std::fprintf(file, "%s%.4f", j == 0 ? "" : ", ", s.regular[j].second);
      }
      std::fprintf(file, "], \"regular_beats\": [");
      for (std::size_t j = 0; j < s.regular.size(); ++j) {
        std::fprintf(file, "%s%u", j == 0 ? "" : ", ", s.regular[j].first);
      }
      std::fprintf(file, "]}");
    }
    std::fprintf(file, "],\n \"collections\": [");
    for (std::size_t i = 0; i < collections.size(); ++i) {
      const SProbeCollection& x = collections[i];
      std::fprintf(
        file,
        "%s{\"beat\": %u, \"heap\": %.0f, \"gc_ms\": %.4f, \"mark_ms\": %.4f, \"dispatch_ms\": %.4f}",
        i == 0 ? "" : ", ",
        x.beat,
        x.heapBytes,
        x.markMs + x.sweepMs,
        x.markMs,
        x.dispatchMs
      );
    }
    std::fprintf(file, "],\n \"gc_fit\": {\"c\": %.6f, \"k\": %.12f}, \"repeat\": [", c, k);
    for (std::size_t i = 0; i < repeated.size(); ++i) {
      std::fprintf(file, "%s%d", i == 0 ? "" : ", ", repeated[i]);
    }
    std::fprintf(file, "]}\n");
    std::fclose(file);
  }

  /**
   * How a run of the probe's replay ended.
   */
  enum class ERunEnd
  {
    Done,    // the whole replay, or as far as it was asked to go
    Limit,   // kSimProbeLimitSeconds were up
    Stopped, // PROBE_StopAndWait: a game starts
    Failed,
  };

  /**
   * Plays the probe's replay once from its start, to the end of its last step or the time limit.
   */
  ERunEnd PlayProbe(
    const std::filesystem::path& replay,
    const std::chrono::steady_clock::time_point started,
    SProbeParts& out
  )
  {
    ProbeLogWatch watch;
    moho::CWldSessionLoaderImpl loader;
    loader.mBackground = true; // the UI and the game's next session run beside it
    std::vector<moho::SSimLoadRecord> records;
    bool limit = false;
    scfa::headless::SReplayOptions options;
    options.replayPath = replay.string();
    options.label = "simprobe";
    options.timeoutMinutes = 10;  // a run that hangs; the probe's own limit is asked after each beat
    options.anyModVersion = true; // the probe's replay is written above and names no mod
    options.tearDown = true;
    options.loader = &loader;
    options.stop = &gStop;
    options.loadTraceOut = &records;
    options.stopAfter = [&watch, &limit, started](const int beat) {
      const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;
      if (elapsed.count() > scfa::headless::kSimProbeLimitSeconds) {
        limit = true;
        return true;
      }
      const int end = watch.EndOf(static_cast<int>(std::size(kSimProbeSteps)));
      return end >= 0 && beat > end;
    };
    // RunReplay sets these process-wide for a replay; the menu reads the pacing every frame and the game's sessions
    // don't set the two driver settings again: put them back.
    const int leadOnSchedule = moho::sim_LeadOnSchedule;
    const bool issueWhilePaused = moho::SIM_IssueWhilePaused();
    const moho::ESimSessionPacing pacing = moho::SIM_GetSessionPacing();
    // The game version and fixes the replay's session sets: the lobby's peer announcement reads them.
    const moho::SScfaSessionState sessionState = moho::SCFA_SaveSessionState();
    // The client's hooks for a sim and a replay reach the UI's Lua and the renderer from the thread that calls them,
    // and the probe's needs neither; no game session runs meanwhile (PROBE_Start, gStopBackgroundSim).
    const moho::ReplayLocalClientNameHook clientName = std::exchange(moho::sReplayLocalClientName, nullptr);
    const moho::SimCreatedRenderHook simCreated = std::exchange(moho::sSimCreatedRenderHook, nullptr);
#if SCFA_ARCH_64BIT
    // The sim's list of numbers is game state: the next game in this process must find it as its peers do, not
    // holding the probe's numbers. The probe's sim starts from an empty list; what it leaves is dropped.
    std::vector<moho::SimBlockLane::Number> freeNumbers = moho::SimBlockLane::TakeFreeNumbers();
#endif
    const scfa::headless::SReplayResult result = scfa::headless::RunReplay(options);
#if SCFA_ARCH_64BIT
    moho::SimBlockLane::SetFreeNumbers(std::move(freeNumbers));
#endif
    moho::sReplayLocalClientName = clientName;
    moho::sSimCreatedRenderHook = simCreated;
    moho::sim_LeadOnSchedule = leadOnSchedule;
    moho::SIM_SetIssueWhilePaused(issueWhilePaused);
    moho::SIM_SetSessionPacing(pacing);
    moho::SCFA_RestoreSessionState(sessionState);
    if (result.stopped || gStop.load()) { // a stop during the map load ends it with an error
      return ERunEnd::Stopped;
    }
    if (!result.error.empty() || result.crashed) {
      scfa::Logf("simprobe: a run failed: %s", result.error.c_str());
      return ERunEnd::Failed;
    }
    out = scfa::headless::PROBE_Measured(watch.Steps(), records);
    return limit ? ERunEnd::Limit : ERunEnd::Done;
  }

  void ProbeMain(
    const std::string curvePath
  )
  {
#if SCFA_PLATFORM_WINDOWS
    (void)::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    const auto start = std::chrono::steady_clock::now();
    const auto secondsSince = [start] {
      return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    std::error_code error;
    // A name of its own, so two games on one PC don't share it.
    const std::filesystem::path replay = std::filesystem::temp_directory_path(error) /
      ("scfa_simprobe_" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + "_" +
       std::to_string(start.time_since_epoch().count()) + ".scfareplay");
    {
      const std::string bytes = scfa::headless::PROBE_Replay(kRoot);
      std::FILE* const file = std::fopen(replay.string().c_str(), "wb");
      if (file == nullptr) {
        scfa::Warnf("simprobe: cannot write %s", replay.string().c_str());
        Finish("failed");
        return;
      }
      (void)std::fwrite(bytes.data(), 1, bytes.size(), file);
      std::fclose(file);
    }
    scfa::Logf("simprobe: started (%d beats)", scfa::headless::PROBE_ReplayBeats());

    SProbeParts parts;
    ERunEnd end = PlayProbe(replay, start, parts);
    // A retry only repairs individual steps and can fail, leaving the first run intact.
    const scfa::headless::SProbeWorkers workers = scfa::headless::PROBE_GameWorkers();
    const double firstRun = secondsSince();
    std::vector<int> disturbed;
    if (end == ERunEnd::Done) {
      disturbed = scfa::headless::PROBE_DisturbedSteps(parts);
      if (!disturbed.empty() && !scfa::headless::PROBE_SecondRunFits(firstRun, firstRun)) {
        scfa::Logf("simprobe: %zu steps were uneven; no time to measure them again", disturbed.size());
        disturbed.clear();
      }
    }
    if (!disturbed.empty()) {
      // The whole workload again: a step's cost depends on the fighting before it, so a run that skipped to the
      // disturbed step would see a different sim (measured up to 40 % faster at 5,000 units).
      scfa::Logf("simprobe: %zu steps were uneven after %.1f s, measuring again", disturbed.size(), firstRun);
      gStep.store(-1);
      SProbeParts second;
      const ERunEnd secondEnd = PlayProbe(replay, start, second);
      if (secondEnd == ERunEnd::Done || secondEnd == ERunEnd::Limit) {
        parts = scfa::headless::PROBE_Repaired(std::move(parts), second);
        if (const std::size_t left = scfa::headless::PROBE_DisturbedSteps(parts).size(); left > 0) {
          // Two runs is all the minute has room for: the curve stands, and reads high if anything.
          scfa::Logf("simprobe: %zu steps are still uneven after both runs", left);
        }
      } else {
        disturbed.clear();
        end = secondEnd == ERunEnd::Stopped ? ERunEnd::Stopped : end; // a second run that failed leaves the first
      }
    }
    std::filesystem::remove(replay, error);
    const double seconds = secondsSince();
    // A stopped probe keeps nothing: the lobby measures again after the game.
    if (end == ERunEnd::Stopped) {
      scfa::Logf("simprobe: stopped after %.1f s", seconds);
      Finish("stopped");
      return;
    }
    const std::vector<SProbeStepResult>& steps = parts.steps;
    const std::vector<SProbeCollection>& collections = parts.collections;
    for (const SProbeStepResult& s : steps) {
      scfa::Logf(
        "simprobe: step %d units %d regular %zu beats mean %.3f ms median %.3f ms halves %.0f %%",
        s.step,
        s.units,
        s.regular.size(),
        s.meanMs,
        s.medianMs,
        100.0 * scfa::headless::PROBE_HalvesDifference(s)
      );
    }
    // The script didn't run, a step logged no end, or the PC is too slow for the limit to leave enough of a curve.
    const std::size_t needed =
      end == ERunEnd::Limit ? scfa::headless::kSimProbeMinSteps : std::size(kSimProbeSteps) + 1;
    if (end == ERunEnd::Failed || steps.size() < needed) {
      scfa::Logf("simprobe: failed after %.1f s: %zu steps measured", seconds, steps.size());
      Finish("failed");
      return;
    }
    const auto [c, k] = scfa::headless::PROBE_CollectionLine(collections);
    scfa::headless::SProbeCurve curve;
    for (const SProbeStepResult& s : steps) {
      curve.steps.push_back({s.units, s.meanMs, s.medianMs, s.p99Ms});
    }
    const int score = scfa::headless::PROBE_FafCpuScore(curve);
    double mark = 0.0;
    double sweep = 0.0;
    for (const SProbeCollection& x : collections) {
      mark += x.markMs;
      sweep += x.sweepMs;
    }
    scfa::Logf(
      "simprobe: done in %.1f s%s, %d workers, %zu collections with %d (mark %.1f ms, sweep %.1f ms), G(H) = %.3f + "
      "%.3e H ms, "
      "%.3f ms at "
      "%d units: CPUBenchmark %d",
      seconds,
      end == ERunEnd::Limit ? " (the time limit)" : "",
      workers.sim,
      collections.size(),
      workers.collections,
      mark,
      sweep,
      c,
      k,
      scfa::headless::PROBE_BeatAt(curve, kLoggedUnits),
      kLoggedUnits,
      score
    );
    if (!curvePath.empty()) {
      WriteCurve(curvePath, steps, collections, c, k, disturbed, seconds, workers);
    }
    curve.build = scfa::headless::PROBE_Build();
    curve.cpu = scfa::headless::PROBE_CpuModel();
    curve.logicalCpus = static_cast<int>(std::thread::hardware_concurrency());
    curve.unixTime = static_cast<std::int64_t>(std::time(nullptr));
    curve.seconds = seconds;
    curve.gcBaseMs = c;
    curve.gcMsPerByte = k;
    if (moho::IUserPrefs* const prefs = moho::USER_GetPreferences(); prefs != nullptr && score > 0) {
      const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
      // CPUBenchmark is FAF's own preference: its lobby shows the number and keeps it, so it is on FAF's scale.
      prefs->SetString("SimProbeCurve", fa::string(scfa::headless::PROBE_FormatCurve(curve).c_str()));
      prefs->SetInteger("CPUBenchmark", score);
      // Beside the curve and not in its text: other players' builds refuse a text with another field.
      prefs->SetInteger("SimProbeWorkers", workers.sim);
      prefs->SetInteger("SimProbeGcWorkers", workers.collections);
      prefs->SetInteger("SimProbeWorkersAsked", workers.askedSim);
      prefs->SetInteger("SimProbeGcWorkersAsked", workers.askedCollections);
      // Played games refined the old curve; the new one starts over (headless/SimProbeLua.cpp).
      prefs->SetString("SimProbePlayed", fa::string());
    }
    Finish("done");
  }

  void StartFromConsole(
    const fa::vector<fa::string>& args
  )
  {
    const std::string path = args.size() > 1 ? std::string(args[1].c_str()) : std::string();
    if (scfa::headless::PROBE_Running()) {
      scfa::Logf("simprobe: already running");
      return;
    }
    (void)scfa::headless::PROBE_Start(path);
  }

  moho::CConFunc gCConFunc_sim_Probe(
    "sim_Probe",
    "Measures this PC's sim speed in the background (issue #779): sim_Probe [curve file]",
    &StartFromConsole
  );

  const bool sHooksRegistered =
    (moho::gStopBackgroundSim = &scfa::headless::PROBE_StopAndWait,
     moho::gHoldBackgroundSim = &scfa::headless::PROBE_Hold,
     true);
} // namespace

bool scfa::headless::PROBE_Start(
  const std::string& curvePath
)
{
  const std::lock_guard<std::mutex> lock(gThreadLock);
  if (gRunning.load()) {
    return false;
  }
  if (gHeld.load()) {
    scfa::Logf("simprobe: not started, the player is on the way back into a match");
    return false;
  }
  if (moho::Sim::sInstance != nullptr || moho::SIM_EmbeddedRuns()) { // a game's sim: one sim at a time in the process
    scfa::Logf("simprobe: not started, a game is running");
    return false;
  }
  // A game's session from WLD_BeginSession on, or a map load of the lobby's: the two loaders share the early sim
  // inputs and the prepared sim Lua state.
  const moho::CWldSessionLoaderImpl* const gameLoader = moho::GetWldSessionLoader();
  if (
    moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive ||
    (gameLoader != nullptr && gameLoader->mActiveLoadScenario != nullptr)
  ) {
    scfa::Logf("simprobe: not started, the game is loading a map");
    return false;
  }
  if (gProbe.thread.joinable()) {
    gProbe.thread.join();
  }
  gStop.store(false);
  gStep.store(-1);
  gStartedAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
  gRunning.store(true);
  try {
    gProbe.thread = std::thread(ProbeMain, curvePath);
  } catch (const std::system_error& error) {
    gRunning.store(false);
    scfa::Warnf("simprobe: not started, the system gave no thread for it: %s", error.what());
    return false;
  }
  return true;
}

void scfa::headless::PROBE_StopAndWait()
{
  const std::lock_guard<std::mutex> lock(gThreadLock);
  if (!gProbe.thread.joinable()) {
    return;
  }
  const bool running = gRunning.load();
  const auto asked = std::chrono::steady_clock::now();
  gStop.store(true);
  gProbe.thread.join();
  if (running) { // how long the caller (a game's start, a prefetch, the shutdown) waited for the probe
    scfa::Logf(
      "simprobe: the stop took %.0f ms",
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked).count()
    );
  }
}

void scfa::headless::PROBE_Hold(
  const bool hold
)
{
  const std::lock_guard<std::mutex> lock(gThreadLock);
  gHeld.store(hold);
  if (hold && gRunning.load()) {
    gStop.store(true);
    scfa::Logf("simprobe: stopping, the player is on the way back into a match");
  }
}

scfa::headless::SProbeWorkers scfa::headless::PROBE_GameWorkers()
{
  if (!moho::CSimWorkerPool::ParallelEnabled()) {
    return {0, 0, 0, 0};
  }
  const auto read = [](const moho::CSimWorkerPool& pool) {
    return SProbePool{pool.AskedWorkerCount(), pool.WantedWorkerCount(), pool.CountIsKnown()};
  };
  return PROBE_WorkersOf(read(moho::CSimWorkerPool::Get()), read(moho::CSimWorkerPool::GetCollector()));
}

bool scfa::headless::PROBE_Running()
{
  return gRunning.load();
}

scfa::headless::SProbeState scfa::headless::PROBE_State()
{
  SProbeState state;
  state.running = gRunning.load();
  state.step = gStep.load();
  state.steps = static_cast<int>(std::size(kSimProbeSteps)) + 1;
  state.finished = gFinished.load();
  if (state.running) {
    const auto started = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(gStartedAt.load()));
    state.elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  }
  const std::lock_guard<std::mutex> lock(gOutcomeLock);
  state.outcome = gOutcome;
  return state;
}
