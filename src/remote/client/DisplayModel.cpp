// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/DisplayModel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <numeric>
#include <vector>

#include "remote/client/BeatClock.h"
#include "remote/client/DisplayClock.h"

// Added in our engine implementation, server mode: see DisplayModel.h.

namespace scfa::remote::client
{
  namespace
  {
    /**
     * `wld_SkewRateAdjustBase` and `wld_SkewRateAdjustMax`'s defaults (RuntimeTuningGlobals.cpp).
     */
    constexpr double kSkewBase = 1.03;
    constexpr double kSkewMax = 1.15;
    constexpr double kBeatSeconds = 0.1; // speed 0
    constexpr std::size_t kClockFrames = 10;
  } // namespace

  SDisplayRun RunDisplayModel(
    const std::span<const SViewArrival> arrivals,
    const EDisplayPolicy policy,
    const SInterpConfig& config,
    const double frameSeconds,
    const bool followPace,
    const std::span<const SLongFrame> longFrames,
    const bool linkThread
  )
  {
    SDisplayRun run;
    if (arrivals.empty() || !(frameSeconds > 0.0)) {
      return run;
    }
    CInterpBuffer buffer;
    if (policy == EDisplayPolicy::Master) {
      SInterpConfig master;
      master.enabled = true;
      master.adaptive = false;
      master.floorBeats = 1;
      master.synthBeats = 0;
      master.catchUpBeats = 0;
      buffer.Configure(master);
    } else {
      buffer.Configure(config);
    }
    buffer.SetBeatSeconds(kBeatSeconds);
    CBeatClock clock{1}; // the driver before the buffer: `kTargetBacklog` 1

    double quickestTransit = std::numeric_limits<double>::infinity();
    for (const SViewArrival& arrival : arrivals) {
      quickestTransit = std::min(quickestTransit, arrival.localSeconds - arrival.serverSeconds);
    }

    CDisplayClock display{buffer};
    std::vector<double> delays;
    std::size_t next = 0;
    double now = arrivals.front().localSeconds;
    const double end = arrivals.back().localSeconds; // after it the views simply ended: no stall to count
    bool started = false;
    bool stalling = false;
    double stallStart = 0.0;
    double targetSum = 0.0;
    std::uint64_t advanced = 0;  // this frame's beats with display time
    std::uint64_t real = 0;      // and its views' beats
    double frame = frameSeconds; // how long the frame before this one took
    std::size_t nextLong = 0;
    std::deque<double> frames{frameSeconds};
    const auto endFrame = [&] {
      frame = frameSeconds;
      if (nextLong < longFrames.size() && longFrames[nextLong].atSeconds <= now) {
        frame = longFrames[nextLong++].seconds;
      }
      now += frame;
      frames.push_back(frame);
      if (frames.size() > kClockFrames) {
        frames.pop_front();
      }
    };
    // `CScApp`'s clock in a server game: the mean of the last frames, so a long one is made up for over the next few.
    const auto clockStep = [&] {
      return std::accumulate(frames.begin(), frames.end(), 0.0) / static_cast<double>(frames.size());
    };

    const auto take = [&](const CDisplayClock::SItem& item) {
      clock.OnShown(static_cast<std::uint32_t>(item.stamp.beat));
      switch (item.stamp.kind) {
      case EBeatKind::Real:
        if (item.game.advanced) {
          delays.push_back(now - (item.serverSeconds + quickestTransit));
        }
        run.shown.push_back(SBeatShown{item.stamp.beat, now});
        break;
      case EBeatKind::CatchUp:
        ++run.catchUps;
        break;
      case EBeatKind::Synthesized:
        ++run.synthesized;
        break;
      }
      run.ticksShown += item.game.advanced ? 1u : 0u;
      advanced += item.game.advanced ? 1u : 0u;
      real += item.stamp.kind != EBeatKind::Synthesized ? 1u : 0u;
    };

    while (now <= end) {
      while (next < arrivals.size() && arrivals[next].localSeconds <= now) {
        const SViewArrival& arrival = arrivals[next++];
        display.OnView(
          arrival.beat,
          arrival.serverSeconds,
          linkThread ? arrival.localSeconds : now,
          arrival.ticked,
          linkThread ? 0.0 : frame
        );
        clock.OnFrame(
          static_cast<std::uint32_t>(arrival.beat),
          0,
          static_cast<std::uint32_t>(std::llround(arrival.serverSeconds * 1000.0)),
          arrival.localSeconds
        );
      }
      ++run.frames;
      if (!started) {
        // `WLD_DoInitializing`: the first beat, as soon as there is one.
        started = display.Start(now, policy != EDisplayPolicy::Master, take);
        endFrame();
        continue;
      }

      // `WLD_GetSimRate`.
      const double speed =
        policy == EDisplayPolicy::Master ? (clock.HasFrames() ? clock.Skew() : 0.0) : buffer.Skew(now);
      const double pace = policy == EDisplayPolicy::Master || !followPace ? 1.0 : buffer.ServerPace();
      const double rate = std::clamp(std::pow(kSkewBase, -speed), 1.0 / kSkewMax, kSkewMax) * pace;
      advanced = 0;
      real = 0;
      const bool wanted = display.Frame(now, rate * clockStep() / kBeatSeconds, take);
      if (display.CaughtUp()) {
        frames.clear();
      }

      if (wanted) {
        ++run.stallFrames;
        if (!stalling) {
          stalling = true;
          stallStart = now;
          ++run.stallEvents;
        }
      } else if (stalling && (advanced != 0u || display.Standing())) {
        stalling = false;
        run.stallSeconds += now - stallStart;
        run.longestStall = std::max(run.longestStall, now - stallStart);
      }
      if (advanced >= 2u) {
        ++run.jumpFrames;
        run.jumpBeats += advanced - 1u;
      }
      run.mergedFrames += real >= 2u ? 1u : 0u;
      const std::int32_t target = policy == EDisplayPolicy::Master ? 1 : buffer.TargetDepth();
      targetSum += static_cast<double>(target);
      run.mostTarget = std::max(run.mostTarget, target);
      endFrame();
    }
    if (stalling) {
      run.stallSeconds += now - stallStart;
      run.longestStall = std::max(run.longestStall, now - stallStart);
    }
    run.meanTarget = run.frames != 0u ? targetSum / static_cast<double>(run.frames) : 0.0;
    if (!delays.empty()) {
      double sum = 0.0;
      for (const double delay : delays) {
        sum += delay;
      }
      run.meanDelayMs = sum / static_cast<double>(delays.size()) * 1000.0;
      std::sort(delays.begin(), delays.end());
      run.p95DelayMs =
        delays[std::min(delays.size() - 1u, static_cast<std::size_t>(0.95 * static_cast<double>(delays.size())))] *
        1000.0;
    }
    run.buffer = buffer.Stats();
    return run;
  }

  std::string DescribeDisplayRun(
    const char* const label,
    const SDisplayRun& run
  )
  {
    char text[640];
    std::snprintf(
      text,
      sizeof(text),
      "%s: %llu frames, %llu ticks shown; stalls %llu frames in %llu runs (%.2f s, longest %.2f s); jumps %llu frames "
      "(%llu ticks unshown), %llu frames with two real beats; made up %llu, catch-up %llu, views late %llu; display "
      "behind the quickest view %.0f ms mean, %.0f ms p95; depth target %.2f mean, %d most",
      label,
      static_cast<unsigned long long>(run.frames),
      static_cast<unsigned long long>(run.ticksShown),
      static_cast<unsigned long long>(run.stallFrames),
      static_cast<unsigned long long>(run.stallEvents),
      run.stallSeconds,
      run.longestStall,
      static_cast<unsigned long long>(run.jumpFrames),
      static_cast<unsigned long long>(run.jumpBeats),
      static_cast<unsigned long long>(run.mergedFrames),
      static_cast<unsigned long long>(run.synthesized),
      static_cast<unsigned long long>(run.catchUps),
      static_cast<unsigned long long>(run.buffer.lateViews),
      run.meanDelayMs,
      run.p95DelayMs,
      run.meanTarget,
      static_cast<int>(run.mostTarget)
    );
    return text;
  }
} // namespace scfa::remote::client
