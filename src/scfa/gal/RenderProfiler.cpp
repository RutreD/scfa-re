// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "RenderProfiler.h"
#include "platform/EnvNames.h"
#include "scfa/core/profiling/Profiler.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <Windows.h>

#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_WINDOWS
#include <intrin.h>
#endif

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/LongFrameLog.h"
#include "scfa/gal/Device.hpp"

namespace scfa::gal
{
  std::int64_t RenderProfiler::NowTicks() noexcept
  {
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    return now.QuadPart;
  }

  double RenderProfiler::TicksToMilliseconds(
    const std::int64_t ticks
  ) noexcept
  {
    static const double sFrequency = [] {
      LARGE_INTEGER frequency{};
      ::QueryPerformanceFrequency(&frequency);
      return static_cast<double>(frequency.QuadPart);
    }();
    return 1000.0 * static_cast<double>(ticks) / sFrequency;
  }

  namespace
  {
    /**
     * Added in our engine implementation: the calling thread's processor time so far, exact per frame: cycles of the
     * time-stamp counter on Windows (its own times move only once per scheduler tick), nanoseconds elsewhere
     */
    std::uint64_t ThreadWorkUnits() noexcept
    {
#if SCFA_PLATFORM_WINDOWS
      ULONG64 cycles = 0U;
      return ::QueryThreadCycleTime(::GetCurrentThread(), &cycles) ? static_cast<std::uint64_t>(cycles) : 0U;
#else
      timespec spent{};
      if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &spent) != 0) {
        return 0U;
      }
      return static_cast<std::uint64_t>(spent.tv_sec) * 1'000'000'000U + static_cast<std::uint64_t>(spent.tv_nsec);
#endif
    }

    /**
     * what ThreadWorkUnits counts in, read now: the time-stamp counter on Windows, nanoseconds elsewhere
     */
    std::uint64_t WorkStamp() noexcept
    {
#if SCFA_PLATFORM_WINDOWS
      return static_cast<std::uint64_t>(__rdtsc());
#else
      timespec now{};
      clock_gettime(CLOCK_MONOTONIC, &now);
      return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000U + static_cast<std::uint64_t>(now.tv_nsec);
#endif
    }
  } // namespace

  RenderProfiler& RenderProfiler::Get() noexcept
  {
    static RenderProfiler sProfiler;
    return sProfiler;
  }

  int RenderProfiler::ReadInterval() noexcept
  {
    char text[16] = {};
    std::size_t length = 0;
    if (::getenv_s(&length, text, sizeof(text), SCFA_ENV("GPU_PROFILE")) != 0 || length == 0U) {
      return 0;
    }
    return std::max(0, std::atoi(text));
  }

  std::uint32_t RenderProfiler::Region(
    const char* const name
  ) noexcept
  {
    // The same literal nearly always, so texts are compared only for a name met at another address: a frame asks
    // hundreds of times.
    for (std::uint32_t index = 0U; index < mRegionCount; ++index) {
      if (mRegions[index].name == name) {
        return index;
      }
    }
    for (std::uint32_t index = 0U; index < mRegionCount; ++index) {
      if (std::strcmp(mRegions[index].name, name) == 0) {
        return index;
      }
    }
    if (mRegionCount == kMaxRegions) {
      // A name past the limit shares the last slot, so its numbers mix with that region's: said once.
      static bool sWarned = false;
      if (!sWarned) {
        sWarned = true;
        scfa::Warnf(
          "SCFA_GPU_PROFILE: more than %u regions; '%s' is added to '%s'",
          kMaxRegions,
          name,
          mRegions[kMaxRegions - 1U].name
        );
      }
      return kMaxRegions - 1U;
    }
    mRegions[mRegionCount].name = name;
    return mRegionCount++;
  }

  std::uint32_t RenderProfiler::Counter(
    const char* const name
  ) noexcept
  {
    for (std::uint32_t index = 0U; index < mCounterCount; ++index) {
      if (mCounters[index].name == name) {
        return index;
      }
    }
    for (std::uint32_t index = 0U; index < mCounterCount; ++index) {
      if (std::strcmp(mCounters[index].name, name) == 0) {
        return index;
      }
    }
    if (mCounterCount == kMaxCounters) {
      // As for regions: a name past the limit adds to the last counter, said once.
      static bool sWarned = false;
      if (!sWarned) {
        sWarned = true;
        scfa::Warnf(
          "SCFA_GPU_PROFILE: more than %u counters; '%s' is added to '%s'",
          kMaxCounters,
          name,
          mCounters[kMaxCounters - 1U].name
        );
      }
      return kMaxCounters - 1U;
    }
    mCounters[mCounterCount].name = name;
    return mCounterCount++;
  }

  void RenderProfiler::AddReportHook(
    const ReportHook hook
  ) noexcept
  {
    for (std::uint32_t index = 0U; index < mReportHookCount; ++index) {
      if (mReportHooks[index] == hook) {
        return;
      }
    }
    if (mReportHookCount < kMaxReportHooks) {
      mReportHooks[mReportHookCount++] = hook;
    }
  }

  void RenderProfiler::BeginRegion(
    const std::uint32_t region,
    const bool measureGpu
  ) noexcept
  {
    RegionTotals& totals = mRegions[region];
    // A region re-entered from inside itself is timed once, outermost.
    if (totals.depth++ != 0U) {
      return;
    }
    ++totals.calls;
    totals.cpuOnly = !measureGpu;
    totals.startTicks = NowTicks();
    totals.drawsAtStart = PendingDrawStatistics().drawCalls;
    totals.uploadAtStart = PendingDrawStatistics().uploadBytes;
    if (Device* const device = Device::GetInstance(); measureGpu && device != nullptr) {
      device->BeginProfileRegion(region);
    }
  }

  void RenderProfiler::EndRegion(
    const std::uint32_t region,
    const bool measureGpu
  ) noexcept
  {
    RegionTotals& totals = mRegions[region];
    if (totals.depth == 0U || --totals.depth != 0U) {
      return;
    }
    if (Device* const device = Device::GetInstance(); measureGpu && device != nullptr) {
      device->EndProfileRegion(region);
    }
    const std::int64_t callTicks = NowTicks() - totals.startTicks;
    totals.cpuTicks += callTicks;
    totals.maxCallTicks = std::max(totals.maxCallTicks, callTicks);
    // The tally restarts when a frame's statistics are taken; a region open
    // across that counts from zero.
    const DrawStatistics& pending = PendingDrawStatistics();
    totals.draws +=
      pending.drawCalls >= totals.drawsAtStart ? pending.drawCalls - totals.drawsAtStart : pending.drawCalls;
    totals.uploadBytes +=
      pending.uploadBytes >= totals.uploadAtStart ? pending.uploadBytes - totals.uploadAtStart : pending.uploadBytes;
  }

  void RenderProfiler::AddGpuTime(
    const std::uint32_t region,
    const double milliseconds
  ) noexcept
  {
    if (region < mRegionCount) {
      mRegions[region].gpuMilliseconds += milliseconds;
      mRegions[region].maxGpuMilliseconds = std::max(mRegions[region].maxGpuMilliseconds, milliseconds);
      mRegions[region].gpuFrameTimes.Add(mGpuFramesSeen, milliseconds);
      ++mRegions[region].gpuSamples;
    }
  }

  void RenderProfiler::AddGpuPipelineStatistics(
    const std::uint32_t region,
    const std::uint64_t pixelInvocations,
    const std::uint64_t primitives
  ) noexcept
  {
    if (region < mRegionCount) {
      mRegions[region].pixels += pixelInvocations;
      mRegions[region].primitives += primitives;
      ++mRegions[region].statisticsSamples;
    }
  }

  bool RenderProfiler::PixelStatisticsEnabled() noexcept
  {
    static const bool sEnabled = [] {
      char text[8] = {};
      std::size_t length = 0;
      return ::getenv_s(&length, text, sizeof(text), SCFA_ENV("GPU_PROFILE_PIXELS")) == 0 && length != 0U &&
        text[0] == '1';
    }();
    return sEnabled;
  }

  void RenderProfiler::AddGpuFrameTime(
    const double milliseconds
  ) noexcept
  {
    mGpuFrameMilliseconds += milliseconds;
    ++mGpuFrames;
    ++mGpuFramesSeen;
    if (gFrameCounters.on) {
      gFrameCounters.gpuMs += milliseconds;
      ++gFrameCounters.gpuFrames;
    }
  }

  void RenderProfiler::EndFrame(
    const DrawStatistics& frame
  ) noexcept
  {
    SCFA_PROFILE_FRAME_DEFAULT();
    EndLongFrame(); // Added in our engine implementation (ren_LongFrameLog)
    const std::int64_t now = NowTicks();
    ++mSummary.frames;
    mSummary.lastFrame = frame;
    mSummary.lastFrameWallMilliseconds = mLastFrameEndTicks != 0 ? TicksToMilliseconds(now - mLastFrameEndTicks) : 0.0;
    mLastFrameEndTicks = now;
    if (!Enabled()) {
      return;
    }
    const std::uint64_t threadWork = ThreadWorkUnits();
    if (mFrames == 0U) {
      mIntervalStartTicks = NowTicks();
      mIntervalStartStamp = WorkStamp();
    }
    if (mFrames != 0U) {
      // The first frame of an interval also holds the time the last one's log took.
      mFrameWalls.push_back(static_cast<float>(mSummary.lastFrameWallMilliseconds));
      mFrameWork.push_back(
        {static_cast<float>(mSummary.lastFrameWallMilliseconds), threadWork - mLastThreadWork, mFrameBeats}
      );
    }
    mFrameBeats = 0U;
    mLastThreadWork = threadWork;
    mUploadBytes += frame.uploadBytes;
    mStateChanges += frame.stateChanges;
    mDrawCalls += frame.drawCalls;
    static const int sInterval = ReadInterval();
    if (++mFrames < static_cast<std::uint32_t>(sInterval)) {
      return;
    }

    const double frames = static_cast<double>(mFrames);
    const double wallMilliseconds = TicksToMilliseconds(NowTicks() - mIntervalStartTicks);
    scfa::Logf(
      "Render profile over %u frames: %.2f ms/frame wall, GPU %.2f ms/frame, %.1f draws, %.1f state changes, %.1f KB "
      "uploaded per frame",
      mFrames,
      wallMilliseconds / frames,
      mGpuFrames != 0U ? mGpuFrameMilliseconds / static_cast<double>(mGpuFrames) : 0.0,
      static_cast<double>(mDrawCalls) / frames,
      static_cast<double>(mStateChanges) / frames,
      static_cast<double>(mUploadBytes) / frames / 1024.0
    );
    // Lag spikes: the slowest frames of the interval, which the mean hides.
    if (!mFrameWalls.empty()) {
      std::sort(mFrameWalls.begin(), mFrameWalls.end());
      const std::size_t count = mFrameWalls.size();
      const auto at = [&](const double share) {
        return static_cast<double>(
          mFrameWalls[std::min(count - 1U, static_cast<std::size_t>(share * static_cast<double>(count)))]
        );
      };
      const auto over =
        static_cast<std::size_t>(mFrameWalls.end() - std::upper_bound(mFrameWalls.begin(), mFrameWalls.end(), 33.4f));
      scfa::Logf(
        "  frame wall p50 %.2f ms, p99 %.2f ms, max %.2f ms, %zu of %zu frames over 33.4 ms",
        at(0.5),
        at(0.99),
        static_cast<double>(mFrameWalls.back()),
        over,
        count
      );
      mFrameWalls.clear();
    }
    // The slowest 1 % of frames (at least one): how long the frame's thread worked in them, against their wall time
    const double intervalMilliseconds = TicksToMilliseconds(NowTicks() - mIntervalStartTicks);
    if (!mFrameWork.empty() && intervalMilliseconds > 0.0) {
      const double unitsPerMillisecond = static_cast<double>(WorkStamp() - mIntervalStartStamp) / intervalMilliseconds;
      std::sort(mFrameWork.begin(), mFrameWork.end(), [](const FrameWork& a, const FrameWork& b) {
        return a.wallMilliseconds > b.wallMilliseconds;
      });
      const std::size_t slow = std::max<std::size_t>(1U, mFrameWork.size() / 100U);
      double wall = 0.0;
      double work = 0.0;
      for (std::size_t index = 0U; index < slow; ++index) {
        wall += static_cast<double>(mFrameWork[index].wallMilliseconds);
        work += static_cast<double>(mFrameWork[index].work) / unitsPerMillisecond;
      }
      // Frames the thread itself made slow: its own work passed a 60 FPS frame, whatever it waited for besides.
      constexpr double kOwnWorkLimit = 16.7;
      double allWork = 0.0;
      double mostWork = 0.0;
      std::size_t overLimit = 0U;
      double beatWork = 0.0;
      std::size_t beatFrames = 0U;
      std::size_t beatOverLimit = 0U;
      for (const FrameWork& frameWork : mFrameWork) {
        const double own = static_cast<double>(frameWork.work) / unitsPerMillisecond;
        allWork += own;
        mostWork = std::max(mostWork, own);
        overLimit += own > kOwnWorkLimit ? 1U : 0U;
        if (frameWork.beats != 0U) {
          beatWork += own;
          ++beatFrames;
          beatOverLimit += own > kOwnWorkLimit ? 1U : 0U;
        }
      }
      scfa::Logf(
        "  frame thread worked %.2f ms a frame; in the slowest %zu frames %.2f of %.2f ms",
        allWork / static_cast<double>(mFrameWork.size()),
        slow,
        work / static_cast<double>(slow),
        wall / static_cast<double>(slow)
      );
      scfa::Logf(
        "  frame thread worked over %.1f ms in %zu of %zu frames, most %.2f ms",
        kOwnWorkLimit,
        overLimit,
        mFrameWork.size(),
        mostWork
      );
      if (beatFrames != 0U && beatFrames != mFrameWork.size()) {
        const std::size_t otherFrames = mFrameWork.size() - beatFrames;
        scfa::Logf(
          "  frames with a sim beat: %zu worked %.2f ms, %zu over %.1f ms; without: %zu worked %.2f ms, %zu over",
          beatFrames,
          beatWork / static_cast<double>(beatFrames),
          beatOverLimit,
          kOwnWorkLimit,
          otherFrames,
          (allWork - beatWork) / static_cast<double>(otherFrames),
          overLimit - beatOverLimit
        );
      }
      mFrameWork.clear();
    }
    mSummary.intervalFrames = mFrames;
    mSummary.intervalGpuMilliseconds = mGpuFrames != 0U ? mGpuFrameMilliseconds / static_cast<double>(mGpuFrames) : 0.0;
    mSummary.intervalCpuMilliseconds = 0.0;
    for (std::uint32_t index = 0U; index < mRegionCount; ++index) {
      RegionTotals& totals = mRegions[index];
      if (std::strcmp(totals.name, "Frame") == 0) {
        mSummary.intervalCpuMilliseconds = TicksToMilliseconds(totals.cpuTicks) / frames;
      }
      if (totals.cpuOnly && totals.calls != 0U) {
        scfa::Logf(
          "  cpu  %-22s %6.2f calls  CPU %7.3f ms per frame, %7.3f ms per call, slowest %7.3f ms",
          totals.name,
          static_cast<double>(totals.calls) / frames,
          TicksToMilliseconds(totals.cpuTicks) / frames,
          TicksToMilliseconds(totals.cpuTicks) / static_cast<double>(totals.calls),
          TicksToMilliseconds(totals.maxCallTicks)
        );
      } else if (totals.calls != 0U || totals.gpuSamples != 0U) {
        // GPU samples resolve a few frames late, so they are averaged over the
        // frames they cover: one sample set per call.
        const double gpuPerCall = totals.gpuSamples != 0U ? totals.gpuMilliseconds / totals.gpuSamples : 0.0;
        scfa::Logf(
          "  pass %-22s %6.2f calls  CPU %7.3f ms  GPU %7.3f ms per frame, %7.1f draws, %8.1f KB, slowest GPU %7.3f "
          "ms, "
          "CPU %7.3f ms, middle GPU %7.3f ms",
          totals.name,
          static_cast<double>(totals.calls) / frames,
          TicksToMilliseconds(totals.cpuTicks) / frames,
          gpuPerCall * static_cast<double>(totals.calls) / frames,
          static_cast<double>(totals.draws) / frames,
          static_cast<double>(totals.uploadBytes) / frames / 1024.0,
          totals.maxGpuMilliseconds,
          TicksToMilliseconds(totals.maxCallTicks),
          totals.gpuFrameTimes.Middle()
        );
        if (totals.statisticsSamples != 0U) {
          // Averaged over the calls measured, then per frame like the GPU time.
          const double perCall =
            static_cast<double>(totals.calls) / frames / static_cast<double>(totals.statisticsSamples);
          scfa::Logf(
            "    pixels %-20s %10.3f Mpix  %10.1f kprims per frame",
            totals.name,
            static_cast<double>(totals.pixels) * perCall / 1.0e6,
            static_cast<double>(totals.primitives) * perCall / 1.0e3
          );
        }
      }
      totals.cpuTicks = 0;
      totals.calls = 0U;
      totals.gpuMilliseconds = 0.0;
      totals.maxGpuMilliseconds = 0.0;
      totals.gpuSamples = 0U;
      totals.gpuFrameTimes.Clear();
      totals.draws = 0U;
      totals.uploadBytes = 0U;
      totals.pixels = 0U;
      totals.primitives = 0U;
      totals.statisticsSamples = 0U;
      totals.maxCallTicks = 0;
    }
    for (std::uint32_t index = 0U; index < mCounterCount; ++index) {
      CounterTotals& counter = mCounters[index];
      scfa::Logf("  count %-26s %12.1f per frame", counter.name, static_cast<double>(counter.total) / frames);
      counter.total = 0U;
    }
    for (std::uint32_t index = 0U; index < mReportHookCount; ++index) {
      mReportHooks[index](frames);
    }
    mFrames = 0U;
    mGpuFrameMilliseconds = 0.0;
    mGpuFrames = 0U;
    mUploadBytes = 0U;
    mStateChanges = 0U;
    mDrawCalls = 0U;
  }
} // namespace scfa::gal
