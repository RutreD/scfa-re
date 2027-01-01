// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see FramePacingLogD3D12.h).

#include "FramePacingLogD3D12.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

#include "CommandRecorderD3D12.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/backends/dxgi/DxgiSwapChain.h"
#include "scfa/gal/DisplayPace.h"
#include "scfa/gal/FramePacing.h"

namespace scfa::gal
{
  int gD3D12SlowFrameLog = 0;
  int gD3D12SwapImages = 5;
} // namespace scfa::gal

namespace scfa::gal::d3d12
{
  namespace
  {
    struct MonitorSearch
    {
      RECT client{};
      std::string text;
    };

    /**
     * Adds a monitor the picture reaches into: its rectangle, refresh rate and whether the picture covers it.
     */
    BOOL CALLBACK DescribeMonitor(
      const HMONITOR monitor,
      HDC,
      LPRECT,
      const LPARAM parameter
    )
    {
      auto& search = *reinterpret_cast<MonitorSearch*>(parameter);
      MONITORINFOEXA info{};
      info.cbSize = sizeof(info);
      RECT shared{};
      if (
        ::GetMonitorInfoA(monitor, &info) == FALSE || ::IntersectRect(&shared, &search.client, &info.rcMonitor) == FALSE
      ) {
        return TRUE;
      }
      DEVMODEA mode{};
      mode.dmSize = sizeof(mode);
      static_cast<void>(::EnumDisplaySettingsA(info.szDevice, ENUM_CURRENT_SETTINGS, &mode));
      char text[200]{};
      std::snprintf(
        text,
        sizeof(text),
        "; monitor %s %ldx%ld at %ld,%ld, %lu Hz, shows %ldx%ld of it%s",
        info.szDevice,
        info.rcMonitor.right - info.rcMonitor.left,
        info.rcMonitor.bottom - info.rcMonitor.top,
        info.rcMonitor.left,
        info.rcMonitor.top,
        mode.dmDisplayFrequency,
        shared.right - shared.left,
        shared.bottom - shared.top,
        ::EqualRect(&shared, &info.rcMonitor) != FALSE ? " and is covered" : ""
      );
      search.text += text;
      return TRUE;
    }
  } // namespace

  double FramePacingLog::Now() const noexcept
  {
    LARGE_INTEGER counter{};
    ::QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * mTicksToMs;
  }

  bool FramePacingLog::Enable(
    ID3D12Device* const device,
    ID3D12CommandQueue* const queue,
    const float limitMs
  )
  {
    mLimitMs = limitMs;
    if (!(limitMs > 0.0f)) {
      mEnabled = false;
      mCurrent = nullptr;
      mLastWaitEnd = 0.0;
      return false;
    }
    if (mQueries == nullptr) {
      D3D12_QUERY_HEAP_DESC queries{};
      queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
      queries.Count = 2U * kFrames;
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_READBACK;
      D3D12_RESOURCE_DESC buffer{};
      buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      buffer.Width = static_cast<UINT64>(queries.Count) * sizeof(UINT64);
      buffer.Height = 1U;
      buffer.DepthOrArraySize = 1U;
      buffer.MipLevels = 1U;
      buffer.SampleDesc.Count = 1U;
      buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      UINT64 cardFrequency = 0U;
      LARGE_INTEGER frequency{};
      ::QueryPerformanceFrequency(&frequency);
      if (
        FAILED(queue->GetTimestampFrequency(&cardFrequency)) || cardFrequency == 0U ||
        FAILED(device->CreateCommittedResource(
          &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&mReadback)
        )) ||
        FAILED(device->CreateQueryHeap(&queries, IID_PPV_ARGS(&mQueries)))
      ) {
        Release();
        return false;
      }
      mQueue = queue;
      mTicksToMs = 1000.0 / static_cast<double>(frequency.QuadPart);
      mCardTicksToMs = 1000.0 / static_cast<double>(cardFrequency);
    }
    if (!mEnabled) {
      for (Record& record : mRecords) {
        record = Record{};
      }
      mCurrent = nullptr;
      mLastWaitEnd = 0.0;
      mShownAfter.clear();
      mCalibratedFrame = 0U;
      mDescribed = nullptr;
      mEnabled = true;
    }
    return true;
  }

  void FramePacingLog::Release() noexcept
  {
    mEnabled = false;
    mCurrent = nullptr;
    mDescribed = nullptr;
    mQueries.Reset();
    mReadback.Reset();
    mQueue.Reset();
  }

  void FramePacingLog::Calibrate()
  {
    if (mCalibratedFrame != 0U && mNumber < mCalibratedFrame + 60U) {
      return;
    }
    UINT64 card = 0U;
    UINT64 processor = 0U;
    if (SUCCEEDED(mQueue->GetClockCalibration(&card, &processor))) {
      mCardAtCalibration = card;
      mNowAtCalibration = static_cast<double>(processor) * mTicksToMs;
      mCalibratedFrame = mNumber;
    }
  }

  void FramePacingLog::BeginCard(
    CommandRecorder& list
  )
  {
    ++mNumber;
    Record& record = mRecords[mNumber % kFrames];
    record = Record{};
    record.moments.number = mNumber;
    record.moments.begin = mLastWaitEnd != 0.0 ? mLastWaitEnd : Now();
    record.begun = true;
    mCurrent = &record;
    Calibrate();
    list.EndQuery(mQueries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(2U * (mNumber % kFrames)));
  }

  void FramePacingLog::EndCard(
    CommandRecorder& list
  )
  {
    if (mCurrent == nullptr) {
      return;
    }
    const UINT base = static_cast<UINT>(2U * (mNumber % kFrames));
    list.EndQuery(mQueries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + 1U);
    list.ResolveQueryData(
      mQueries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base, 2U, mReadback.Get(), static_cast<UINT64>(base) * sizeof(UINT64)
    );
    mCurrent->stamped = true;
  }

  void FramePacingLog::NoteSubmitted() noexcept
  {
    if (mCurrent != nullptr) {
      mCurrent->moments.submitted = Now();
    }
  }

  void FramePacingLog::NotePresentBegin() noexcept
  {
    if (mCurrent != nullptr) {
      mCurrent->moments.presentBegin = Now();
    }
  }

  DisplayFrameSample FramePacingLog::NotePresentEnd(
    const dxgi::SwapChain* const swapChain,
    const bool vsync,
    const bool panelOpen
  )
  {
    if (mCurrent != nullptr) {
      mCurrent->moments.presentEnd = Now();
    }
    if ((!panelOpen && mCurrent == nullptr) || swapChain == nullptr || swapChain->Get() == nullptr) {
      return {};
    }
    DXGI_FRAME_STATISTICS statistics{};
    const HRESULT result = swapChain->Get()->GetFrameStatistics(&statistics);
    if (mCurrent != nullptr) {
      mCurrent->statisticsResult = result;
      mCurrent->statistics = statistics;
      static_cast<void>(swapChain->Get()->GetLastPresentCount(&mCurrent->lastPresent));
      if (SUCCEEDED(result)) {
        NoteShown(statistics);
      }
      LogSwapChainFacts(*swapChain, vsync);
    }
    if (panelOpen && result == S_OK) {
      return {statistics.PresentCount, statistics.PresentRefreshCount};
    }
    return {};
  }

  void FramePacingLog::NoteDisplayWaitBegin() noexcept
  {
    mDisplayWaitBegin = Now();
  }

  void FramePacingLog::NoteDisplayWaitEnd() noexcept
  {
    if (mCurrent != nullptr) {
      mCurrent->moments.displayWait += Now() - mDisplayWaitBegin;
    }
  }

  void FramePacingLog::NoteEarlyCardWait(
    const std::chrono::steady_clock::duration waited
  ) noexcept
  {
    if (mCurrent != nullptr) {
      mCurrent->moments.earlyCardWait += std::chrono::duration<double, std::milli>(waited).count();
    }
  }

  void FramePacingLog::NoteDrawn(
    const std::chrono::steady_clock::time_point inputTaken
  ) noexcept
  {
    if (mCurrent != nullptr) {
      const std::chrono::duration<double, std::milli> since = std::chrono::steady_clock::now() - inputTaken;
      mCurrent->inputTaken = Now() - since.count();
    }
  }

  void FramePacingLog::NoteShown(
    const DXGI_FRAME_STATISTICS& statistics
  )
  {
    for (Record& record : mRecords) {
      if (
        record.inputTaken == 0.0 || record.shown || record.lastPresent == 0U ||
        record.lastPresent != statistics.PresentCount
      ) {
        continue;
      }
      record.shown = true;
      // The time belongs to the newest refresh, which can come after the one that took the picture.
      const double since = static_cast<double>(statistics.SyncRefreshCount - statistics.PresentRefreshCount);
      mShownAfter.push_back(
        static_cast<double>(statistics.SyncQPCTime.QuadPart) * mTicksToMs - since * gShownScene.refreshMs -
        record.inputTaken
      );
    }
    // Windows tells of every picture, or, for a window that it shows without composing it, of about one a second.
    if (++mPresentsAsked >= kShownTimes && !mShownAfter.empty()) {
      mPresentsAsked = 0U;
      std::sort(mShownAfter.begin(), mShownAfter.end());
      scfa::Logf(
        "D3D12: a picture reached the display %.1f ms after the mouse messages it shows (middle of %zu; 99 %% within "
        "%.1f, longest %.1f)",
        mShownAfter[mShownAfter.size() / 2U],
        mShownAfter.size(),
        mShownAfter[mShownAfter.size() * 99U / 100U],
        mShownAfter.back()
      );
      mShownAfter.clear();
    }
  }

  void FramePacingLog::NoteWaitBegin(
    const std::uint64_t serial,
    const std::uint64_t waitedFor,
    const std::uint64_t completed
  ) noexcept
  {
    if (mCurrent != nullptr) {
      mCurrent->serial = serial;
      mCurrent->waitedFor = waitedFor;
      mCurrent->completedAtWait = completed;
      mCurrent->moments.waitBegin = Now();
    }
  }

  void FramePacingLog::NoteWaitEnd(
    const std::uint64_t completed
  )
  {
    if (mCurrent == nullptr) {
      return;
    }
    const double now = Now();
    mCurrent->moments.waitEnd = now;
    mCurrent->slow = mLastWaitEnd != 0.0 && now - mCurrent->moments.begin > mLimitMs;
    mLastWaitEnd = now;
    mCurrent = nullptr;
    ReadBack(completed);
  }

  FramePacingLog::Record* FramePacingLog::BySerial(
    const std::uint64_t serial
  ) noexcept
  {
    for (Record& record : mRecords) {
      if (record.begun && serial != 0U && record.serial == serial) {
        return &record;
      }
    }
    return nullptr;
  }

  void FramePacingLog::ReadBack(
    const std::uint64_t completed
  )
  {
    // Oldest first, so that a slow frame's line has the frames before it.
    for (std::uint32_t step = 0U; step < kFrames; ++step) {
      const std::uint64_t back = kFrames - 1U - step;
      if (mNumber <= back) {
        continue;
      }
      Record& record = mRecords[(mNumber - back) % kFrames];
      if (!record.begun || record.moments.number != mNumber - back || !record.stamped || record.serial > completed) {
        continue;
      }
      if (!record.read) {
        const SIZE_T base = static_cast<SIZE_T>(2U * (record.moments.number % kFrames)) * sizeof(UINT64);
        const D3D12_RANGE range{base, base + 2U * sizeof(UINT64)};
        void* mapped = nullptr;
        if (FAILED(mReadback->Map(0U, &range, &mapped))) {
          continue;
        }
        UINT64 stamps[2]{};
        std::memcpy(stamps, static_cast<const std::byte*>(mapped) + base, sizeof(stamps));
        const D3D12_RANGE noWrite{0U, 0U};
        mReadback->Unmap(0U, &noWrite);
        const auto onProcessorClock = [this](const UINT64 stamp) {
          return mNowAtCalibration +
            static_cast<double>(static_cast<INT64>(stamp - mCardAtCalibration)) * mCardTicksToMs;
        };
        record.moments.cardBegin = onProcessorClock(stamps[0]);
        record.moments.cardEnd = onProcessorClock(stamps[1]);
        record.read = true;
      }
      if (record.slow) {
        record.slow = false;
        LogSlow(record);
      }
    }
  }

  void FramePacingLog::LogSlow(
    const Record& slow
  )
  {
    const Record* const waited = BySerial(slow.waitedFor);
    const Record& before = mRecords[(waited != nullptr ? waited->moments.number + kFrames - 1U : 0U) % kFrames];
    if (waited == nullptr || !waited->read || !before.read || before.moments.number + 1U != waited->moments.number) {
      scfa::Logf(
        "D3D12 slow frame %llu: %.1f ms, the frames before it are not noted",
        static_cast<unsigned long long>(slow.moments.number),
        slow.moments.waitEnd - slow.moments.begin
      );
      return;
    }
    const SlowFrameParts parts = ExplainSlowFrame(slow.moments, waited->moments, before.moments);

    // The card's run of each frame from the one before the frame waited for to this one, from the frame's start on.
    std::string card;
    for (std::uint64_t number = before.moments.number; number <= slow.moments.number; ++number) {
      const Record& record = mRecords[number % kFrames];
      if (!record.read || record.moments.number != number) {
        continue;
      }
      char text[96]{};
      std::snprintf(
        text,
        sizeof(text),
        "%s%lld: queued %.1f ran %.1f to %.1f",
        card.empty() ? "" : ", ",
        static_cast<long long>(number) - static_cast<long long>(slow.moments.number),
        record.moments.submitted - slow.moments.begin,
        record.moments.cardBegin - slow.moments.begin,
        record.moments.cardEnd - slow.moments.begin
      );
      card += text;
    }

    char display[160] = "no statistics";
    const Record& previous = mRecords[(slow.moments.number + kFrames - 1U) % kFrames];
    if (SUCCEEDED(slow.statisticsResult) && SUCCEEDED(previous.statisticsResult)) {
      std::snprintf(
        display,
        sizeof(display),
        "presents %u (shown %u, before %u), refreshes %u (before %u), sync refreshes %u (before %u)",
        slow.lastPresent,
        slow.statistics.PresentCount,
        previous.statistics.PresentCount,
        slow.statistics.PresentRefreshCount,
        previous.statistics.PresentRefreshCount,
        slow.statistics.SyncRefreshCount,
        previous.statistics.SyncRefreshCount
      );
    } else {
      std::snprintf(
        display, sizeof(display), "no statistics (0x%08lX)", static_cast<unsigned long>(slow.statisticsResult)
      );
    }
    scfa::Logf(
      "D3D12 slow frame %llu: %.1f ms: %s | own work %.1f, Present %.1f, wait %.1f for frame %lld (fence %llu, at %llu "
      "when the wait began) | before that frame the card stood still %.1f ms with it queued and %.1f without, its end "
      "was seen %.1f ms late | card, ms from the frame's start: %s | display: %s",
      static_cast<unsigned long long>(slow.moments.number),
      parts.wall,
      SlowFrameCauseName(parts.cause),
      parts.ownWork,
      parts.present,
      parts.wait,
      static_cast<long long>(waited->moments.number) - static_cast<long long>(slow.moments.number),
      static_cast<unsigned long long>(slow.waitedFor),
      static_cast<unsigned long long>(slow.completedAtWait),
      parts.cardHeld,
      parts.cardStarved,
      parts.fenceLate,
      card.c_str(),
      display
    );
  }

  void FramePacingLog::LogSwapChainFacts(
    const dxgi::SwapChain& swapChain,
    const bool vsync
  )
  {
    DXGI_SWAP_CHAIN_DESC desc{};
    if ((mDescribed == swapChain.Get() && (mNumber % 60U) != 0U) || FAILED(swapChain.Get()->GetDesc(&desc))) {
      return;
    }
    MonitorSearch search;
    ::GetClientRect(desc.OutputWindow, &search.client);
    ::MapWindowPoints(desc.OutputWindow, nullptr, reinterpret_cast<POINT*>(&search.client), 2U);
    if (
      mDescribed == swapChain.Get() && ::EqualRect(&search.client, &mDescribedWindow) != FALSE &&
      desc.BufferCount == mDescribedImages
    ) {
      return;
    }
    mDescribed = swapChain.Get();
    mDescribedWindow = search.client;
    mDescribedImages = desc.BufferCount;
    ::EnumDisplayMonitors(nullptr, nullptr, &DescribeMonitor, reinterpret_cast<LPARAM>(&search));

    scfa::Logf(
      "D3D12 slow frame log over %.0f ms: %ux%u %s, %u buffers, frame latency %s, tearing %s, sync interval %u, %s; "
      "picture %ldx%ld at %ld,%ld%s",
      static_cast<double>(mLimitMs),
      desc.BufferDesc.Width,
      desc.BufferDesc.Height,
      dxgi::SwapModelName(swapChain.Model()),
      desc.BufferCount,
      swapChain.HasDisplaySignal() ? "waited for" : "not set (3)",
      swapChain.AllowsTearing() && !swapChain.TearingDisabled() ? "allowed" : "off",
      vsync ? 1U : 0U,
      swapChain.ModeName(),
      search.client.right - search.client.left,
      search.client.bottom - search.client.top,
      search.client.left,
      search.client.top,
      search.text.c_str()
    );
  }
} // namespace scfa::gal::d3d12
