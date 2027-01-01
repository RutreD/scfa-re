// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Per-pass render timings. With SCFA_GPU_PROFILE=<frames> in the environment,
// every `RenderProfileScope` measures the CPU time of its pass on the render
// thread and asks the active backend to measure its GPU time
// (`Device::BeginProfileRegion` / `EndProfileRegion`; a backend without
// `kGpuFeatureTimestamps` reports none). Every <frames> frames one block of
// log lines gives, per pass, the calls, CPU ms and GPU ms per frame. Without
// the variable a scope costs one well-predicted branch.
//
// Work outside the render passes (UI script, input, garbage collection) uses
// `CpuProfileScope`: CPU time only, reported with its time per call and its
// slowest call, so a one-off hitch such as a selection change shows beside the
// per-frame average. `SCFA_PROFILE_COUNT` adds to a named counter reported per
// frame. Both run on the main thread, where the render passes run too.

#include <cstdint>
#include <vector>

#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/FrameCounters.h"
#include "scfa/gal/PassTimes.h"

namespace scfa::gal
{
  class RenderProfiler
  {
  public:
    /**
     * Room for every pass and scope a game opens (more than 128 region and 64 counter names by 2026-12-24) with
     * headroom; a name past the limit is added to the last slot, which makes that slot's numbers wrong.
     */
    static constexpr std::uint32_t kMaxRegions = 256U;
    static constexpr std::uint32_t kMaxCounters = 128U;
    static constexpr std::uint32_t kMaxReportHooks = 4U;

    /**
     * True when SCFA_GPU_PROFILE is set (read once).
     */
    [[nodiscard]] static bool Enabled() noexcept
    {
      static const bool sEnabled = ReadInterval() > 0;
      return sEnabled;
    }

    [[nodiscard]] static RenderProfiler& Get() noexcept;

    /**
     * The profiler's clock, for callers that keep their own totals (see `AddReportHook`).
     */
    [[nodiscard]] static std::int64_t NowTicks() noexcept;
    [[nodiscard]] static double TicksToMilliseconds(std::int64_t ticks) noexcept;

    /**
     * The region index for `name` (a string literal), registered on first use.
     */
    [[nodiscard]] std::uint32_t Region(const char* name) noexcept;

    /**
     * `measureGpu` false: CPU time only, for work outside the render passes. Such a
     * region is logged as `cpu` with its time per call and its slowest call.
     */
    void BeginRegion(std::uint32_t region, bool measureGpu = true) noexcept;
    void EndRegion(std::uint32_t region, bool measureGpu = true) noexcept;

    /**
     * The counter index for `name` (a string literal), registered on first use.
     */
    [[nodiscard]] std::uint32_t Counter(const char* name) noexcept;
    /**
     * Adds to a counter; the log gives each counter's total per frame.
     */
    void AddCount(
      const std::uint32_t counter,
      const std::uint64_t amount
    ) noexcept
    {
      mCounters[counter].total += amount;
    }

    /**
     * Called at the end of every profile block with the block's frame count, to log
     * totals kept elsewhere and reset them.
     */
    using ReportHook = void (*)(double frames);
    void AddReportHook(ReportHook hook) noexcept;

    /**
     * Backends report resolved GPU times here, possibly frames later.
     */
    void AddGpuTime(std::uint32_t region, double milliseconds) noexcept;
    /**
     * Pixel-shader invocations and rasterised primitives of one region call
     * (SCFA_GPU_PROFILE_PIXELS=1 and a backend that measures them).
     */
    void
    AddGpuPipelineStatistics(std::uint32_t region, std::uint64_t pixelInvocations, std::uint64_t primitives) noexcept;
    /**
     * SCFA_GPU_PROFILE_PIXELS=1: backends also count pixels and primitives per region (read once).
     */
    [[nodiscard]] static bool PixelStatisticsEnabled() noexcept;
    /**
     * GPU time of one whole frame (first command to Present), possibly frames later.
     */
    void AddGpuFrameTime(double milliseconds) noexcept;

    /**
     * Added in our engine implementation: the frame being made applies one more sim beat (CWldSession::DoBeat).
     */
    void NoteBeat() noexcept
    {
      ++mFrameBeats;
    }

    /**
     * One frame ended: `frame` is its draw statistics. Logs every interval.
     */
    void EndFrame(const DrawStatistics& frame) noexcept;

    /**
     * What `ren_Info` shows. The last frame's draw statistics and wall time are
     * kept with or without SCFA_GPU_PROFILE; the render CPU and GPU times exist
     * only with it, as averages over the last completed interval.
     */
    struct Summary
    {
      std::uint64_t frames = 0U; // frames ended so far
      DrawStatistics lastFrame{};
      double lastFrameWallMilliseconds = 0.0;
      std::uint32_t intervalFrames = 0U;    // 0: no profiled interval yet
      double intervalCpuMilliseconds = 0.0; // the outermost pass ("Frame"), per frame
      double intervalGpuMilliseconds = 0.0; // whole frame, per frame
    };
    [[nodiscard]] const Summary& GetSummary() const noexcept
    {
      return mSummary;
    }

  private:
    [[nodiscard]] static int ReadInterval() noexcept;

    struct RegionTotals
    {
      const char* name = nullptr;
      std::int64_t startTicks = 0;
      std::int64_t cpuTicks = 0;
      std::uint32_t calls = 0U;
      std::uint32_t depth = 0U;
      double gpuMilliseconds = 0.0;
      double maxGpuMilliseconds = 0.0; // the slowest single sample of the interval
      std::uint32_t gpuSamples = 0U;
      PassTimes gpuFrameTimes; // the interval's frames, for the middle one
      // Draw calls and upload bytes submitted inside the region (outermost call only).
      std::uint32_t drawsAtStart = 0U;
      std::uint64_t uploadAtStart = 0U;
      std::uint64_t draws = 0U;
      std::uint64_t uploadBytes = 0U;
      std::uint64_t pixels = 0U;
      std::uint64_t primitives = 0U;
      std::uint32_t statisticsSamples = 0U;
      /**
       * CPU-only regions (CpuProfileScope): the slowest call of the interval.
       */
      bool cpuOnly = false;
      std::int64_t maxCallTicks = 0;
    };

    struct CounterTotals
    {
      const char* name = nullptr;
      std::uint64_t total = 0U;
    };

    RegionTotals mRegions[kMaxRegions]{};
    std::uint32_t mRegionCount = 0U;
    CounterTotals mCounters[kMaxCounters]{};
    std::uint32_t mCounterCount = 0U;
    ReportHook mReportHooks[kMaxReportHooks]{};
    std::uint32_t mReportHookCount = 0U;
    std::uint32_t mFrames = 0U;
    double mGpuFrameMilliseconds = 0.0;
    std::uint32_t mGpuFrames = 0U;
    std::uint32_t mGpuFramesSeen = 0U; // never starts over: tells the frame a pass was timed in
    std::uint64_t mUploadBytes = 0U;
    std::uint64_t mStateChanges = 0U;
    std::uint64_t mDrawCalls = 0U;
    std::int64_t mIntervalStartTicks = 0;
    std::int64_t mLastFrameEndTicks = 0;
    std::vector<float> mFrameWalls; // this interval's frame times (wall, ms), for the spike line
    // Added in our engine implementation: each frame's wall time with the time the frame's thread spent working in
    // it (in ThreadWorkUnits), to tell a slow frame that worked from one that waited or got no processor
    struct FrameWork
    {
      float wallMilliseconds = 0.0f;
      std::uint64_t work = 0U;
      std::uint32_t beats = 0U; // sim beats it applied (NoteBeat)
    };
    std::vector<FrameWork> mFrameWork;
    std::uint64_t mLastThreadWork = 0U;
    std::uint32_t mFrameBeats = 0U;
    std::uint64_t mIntervalStartStamp = 0U;

    Summary mSummary{};
  };

  /**
   * Times a whole frame on the card for the performance panel (moho/render/PerformanceHooks.h), with the two time
   * stamps that SCFA_GPU_PROFILE writes: from the frame's first command to its present. Nothing while the panel is
   * closed, or while SCFA_GPU_PROFILE times the frame already.
   */
  class WholeFrameScope
  {
  public:
    WholeFrameScope() noexcept
    {
      if (gFrameCounters.on && !RenderProfiler::Enabled()) {
        mRegion = RenderProfiler::Get().Region("Whole frame");
        RenderProfiler::Get().BeginRegion(mRegion);
      }
    }
    WholeFrameScope(const WholeFrameScope&) = delete;
    WholeFrameScope& operator=(const WholeFrameScope&) = delete;
    ~WholeFrameScope()
    {
      if (mRegion != kNoRegion) {
        RenderProfiler::Get().EndRegion(mRegion);
      }
    }

  private:
    static constexpr std::uint32_t kNoRegion = 0xFFFFFFFFU;
    std::uint32_t mRegion = kNoRegion;
  };

  /**
   * Brackets one render pass (see `RenderProfiler`). `name` must be a string literal.
   */
  class RenderProfileScope
  {
  public:
    explicit RenderProfileScope(
      const char* const name
    ) noexcept
    {
      if (RenderProfiler::Enabled()) {
        mRegion = RenderProfiler::Get().Region(name);
        RenderProfiler::Get().BeginRegion(mRegion);
      }
    }

    ~RenderProfileScope()
    {
      if (mRegion != kNoRegion) {
        RenderProfiler::Get().EndRegion(mRegion);
      }
    }

    RenderProfileScope(const RenderProfileScope&) = delete;
    RenderProfileScope& operator=(const RenderProfileScope&) = delete;

  private:
    static constexpr std::uint32_t kNoRegion = 0xFFFFFFFFU;
    std::uint32_t mRegion = kNoRegion;
  };

  /**
   * Brackets CPU work outside the render passes (UI script, input, garbage
   * collection): CPU time only, logged with its time per call and its slowest
   * call. `name` must be a string literal. Main thread only.
   */
  class CpuProfileScope
  {
  public:
    explicit CpuProfileScope(
      const char* const name
    ) noexcept
    {
      if (RenderProfiler::Enabled()) {
        mRegion = RenderProfiler::Get().Region(name);
        RenderProfiler::Get().BeginRegion(mRegion, false);
      }
    }

    ~CpuProfileScope()
    {
      if (mRegion != kNoRegion) {
        RenderProfiler::Get().EndRegion(mRegion, false);
      }
    }

    CpuProfileScope(const CpuProfileScope&) = delete;
    CpuProfileScope& operator=(const CpuProfileScope&) = delete;

  private:
    static constexpr std::uint32_t kNoRegion = 0xFFFFFFFFU;
    std::uint32_t mRegion = kNoRegion;
  };
} // namespace scfa::gal

/**
 * Adds `amount` to the profiler counter `name` (a string literal) when
 * SCFA_GPU_PROFILE is set; one well-predicted branch otherwise. Main thread only.
 */
#define SCFA_PROFILE_COUNT(name, amount)                                                                               \
  do {                                                                                                                 \
    if (::scfa::gal::RenderProfiler::Enabled()) {                                                                      \
      static const std::uint32_t sScfaProfileCounter = ::scfa::gal::RenderProfiler::Get().Counter(name);               \
      ::scfa::gal::RenderProfiler::Get().AddCount(sScfaProfileCounter, static_cast<std::uint64_t>(amount));            \
    }                                                                                                                  \
  } while (false)
