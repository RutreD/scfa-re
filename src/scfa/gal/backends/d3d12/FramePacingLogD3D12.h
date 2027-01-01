// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the slow frame log of the Direct3D 12 device (`d3d_SlowFrameLog`). Every frame
// notes when it was submitted, presented and waited for, and two timestamps say when the card began and ended it; the
// card's clock is brought onto the processor's. A frame over the limit gets one line that says where its time went.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <d3d12.h>
#include <dxgi.h>
#include <windows.h>
#include <wrl/client.h>

#include "scfa/gal/DisplayedFrames.h"
#include "scfa/gal/backends/common/SlowFrame.h"

namespace scfa::gal::dxgi
{
  class SwapChain;
}

namespace scfa::gal::d3d12
{
  class CommandRecorder;

  class FramePacingLog
  {
  public:
    /**
     * Taken up at the start of a frame: true when the frame is to be noted. Makes the queries the first time.
     */
    bool Enable(ID3D12Device* device, ID3D12CommandQueue* queue, float limitMs);
    [[nodiscard]] bool Enabled() const noexcept
    {
      return mEnabled;
    }
    void Release() noexcept;

    /**
     * The first command of a frame's list, and the last.
     */
    void BeginCard(CommandRecorder& list);
    void EndCard(CommandRecorder& list);
    void NoteSubmitted() noexcept;
    void NotePresentBegin() noexcept;
    /**
     * The log and panel both use the same reading after the present.
     */
    DisplayFrameSample NotePresentEnd(const dxgi::SwapChain* swapChain, bool vsync, bool panelOpen);
    /**
     * Around the wait for the display, which a frame begins with.
     */
    void NoteDisplayWaitBegin() noexcept;
    void NoteDisplayWaitEnd() noexcept;
    /**
     * A wait for the card right before the one for the display.
     */
    void NoteEarlyCardWait(std::chrono::steady_clock::duration waited) noexcept;
    /**
     * The frame's picture is drawn; the mouse's messages that it shows were taken at `inputTaken`.
     */
    void NoteDrawn(std::chrono::steady_clock::time_point inputTaken) noexcept;
    /**
     * Around the wait for the next frame slot; `serial` is the frame's own, `waitedFor` the one its slot waits for.
     */
    void NoteWaitBegin(std::uint64_t serial, std::uint64_t waitedFor, std::uint64_t completed) noexcept;
    void NoteWaitEnd(std::uint64_t completed);

  private:
    static constexpr std::uint32_t kFrames = 16U;

    struct Record
    {
      FrameMoments moments;
      std::uint64_t serial = 0U;
      std::uint64_t waitedFor = 0U;
      std::uint64_t completedAtWait = 0U; ///< the fence when the wait began
      HRESULT statisticsResult = E_FAIL;
      DXGI_FRAME_STATISTICS statistics{};
      UINT lastPresent = 0U;
      bool begun = false;
      bool stamped = false;    ///< the card's timestamps are asked for
      bool read = false;       ///< and read back
      bool slow = false;       ///< its line is still to be written
      bool shown = false;      ///< the display has taken its picture
      double inputTaken = 0.0; ///< when the messages its picture shows were taken; 0: not drawn yet
    };

    [[nodiscard]] double Now() const noexcept;
    [[nodiscard]] Record* BySerial(std::uint64_t serial) noexcept;
    void Calibrate();
    void ReadBack(std::uint64_t completed);
    void LogSlow(const Record& slow);
    /**
     * Notes how long after the mouse's messages the display took a picture, and writes the median and the longest of
     * 240.
     */
    void NoteShown(const DXGI_FRAME_STATISTICS& statistics);
    void LogSwapChainFacts(const dxgi::SwapChain& swapChain, bool vsync);

    static constexpr std::size_t kShownTimes = 240U;
    std::vector<double> mShownAfter;
    std::size_t mPresentsAsked = 0U; ///< since the last line about them
    double mDisplayWaitBegin = 0.0;

    bool mEnabled = false;
    float mLimitMs = 0.0f;
    std::uint64_t mNumber = 0U;
    Record mRecords[kFrames];
    Record* mCurrent = nullptr;
    double mLastWaitEnd = 0.0;

    Microsoft::WRL::ComPtr<ID3D12CommandQueue> mQueue;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> mQueries;
    Microsoft::WRL::ComPtr<ID3D12Resource> mReadback;
    double mTicksToMs = 0.0;     ///< the processor's counter
    double mCardTicksToMs = 0.0; ///< the card's
    UINT64 mCardAtCalibration = 0U;
    double mNowAtCalibration = 0.0;
    std::uint64_t mCalibratedFrame = 0U;

    IDXGISwapChain* mDescribed = nullptr; ///< the chain and window the facts were last written for
    RECT mDescribedWindow{};
    UINT mDescribedImages = 0U;
  };
} // namespace scfa::gal::d3d12
