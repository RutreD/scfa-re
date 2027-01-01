// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The swap chain of the Direct3D 11 and 12 backends (backends/dxgi/DxgiSwapChain.h) made for real, by Windows' software
// renderer: what a head in full screen gets on the engine's child window, and the wait for the display (issue #1413).

#include <gtest/gtest.h>

#include <windows.h>

#include <d3d11.h>
#include <wrl/client.h>

#include "scfa/gal/Head.hpp"
#include "scfa/gal/backends/dxgi/DxgiFactory.h"
#include "scfa/gal/backends/dxgi/DxgiSwapChain.h"

namespace
{
  namespace dxgi = scfa::gal::dxgi;
  using Microsoft::WRL::ComPtr;

  constexpr std::uint32_t kWidth = 320U;
  constexpr std::uint32_t kHeight = 200U;

  /**
   * A frame with a child window that covers it, as the engine's viewport is one.
   */
  class ChainOfTheViewport : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mFrame = ::CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"STATIC",
        L"swap chain test",
        WS_POPUP,
        0,
        0,
        kWidth,
        kHeight,
        nullptr,
        nullptr,
        nullptr,
        nullptr
      );
      ASSERT_NE(mFrame, nullptr);
      ASSERT_NO_FATAL_FAILURE(NewViewport());
      ASSERT_EQ(mFactory.Create(), S_OK);
      ASSERT_EQ(
        ::D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &mDevice, nullptr, nullptr
        ),
        S_OK
      );
    }
    void TearDown() override
    {
      if (mFrame != nullptr) {
        ::DestroyWindow(mFrame);
      }
    }

    /**
     * A window that had a chain of the flip model gets no second one while Windows still holds the first.
     */
    void NewViewport()
    {
      if (mViewport != nullptr) {
        ::DestroyWindow(mViewport);
      }
      mViewport = ::CreateWindowExW(
        0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, kWidth, kHeight, mFrame, nullptr, nullptr, nullptr
      );
      ASSERT_NE(mViewport, nullptr);
    }

    [[nodiscard]] dxgi::SwapChainDesc Chain(
      const bool fullscreen
    ) const
    {
      scfa::gal::Head head;
      head.mWindow = mViewport;
      head.mWidth = kWidth;
      head.mHeight = kHeight;
      head.mWindowed = fullscreen; // a full-screen flag, in spite of its name
      head.framesPerSecond = 60U;
      dxgi::SwapChainDesc desc = dxgi::DescribeHeadChain(head, 2U, true);
      desc.followsDisplay = true;
      return desc;
    }

    HWND mFrame = nullptr;
    HWND mViewport = nullptr;
    dxgi::Factory mFactory;
    ComPtr<ID3D11Device> mDevice;
  };
} // namespace

TEST_F(
  ChainOfTheViewport,
  InFullScreenIsAWindowsChain
)
{
  dxgi::SwapChain window;
  ASSERT_EQ(window.Create(mFactory, mDevice.Get(), Chain(false)), S_OK);
  EXPECT_EQ(window.HasDisplaySignal(), window.IsFlipModel()) << "the display's pace is followed";
  EXPECT_EQ(window.AllowsTearing(), window.IsFlipModel() && mFactory.SupportsTearing());

  ASSERT_NO_FATAL_FAILURE(NewViewport());
  dxgi::SwapChain screen;
  ASSERT_EQ(screen.Create(mFactory, mDevice.Get(), Chain(true)), S_OK);
  EXPECT_STREQ(screen.ModeName(), "windowed");
  EXPECT_EQ(screen.IsFlipModel(), window.IsFlipModel());
  EXPECT_EQ(screen.HasDisplaySignal(), window.HasDisplaySignal());
  EXPECT_EQ(screen.AllowsTearing(), window.AllowsTearing());
}

TEST_F(
  ChainOfTheViewport,
  WaitsUntilNoMoreThanTheAllowedImagesAreOut
)
{
  ::ShowWindow(mFrame, SW_SHOWNOACTIVATE);
  dxgi::SwapChain chain;
  ASSERT_EQ(chain.Create(mFactory, mDevice.Get(), Chain(false)), S_OK);
  if (!chain.HasDisplaySignal()) {
    GTEST_SKIP() << "this system has no chain that follows the display";
  }
  EXPECT_FALSE(chain.WaitsForDisplay(1)) << "nothing was shown yet";
  for (int image = 0; image < 8; ++image) {
    if (chain.Present(true).status != dxgi::PresentStatus::Presented || !chain.WaitForDisplay(1)) {
      GTEST_SKIP() << "no display takes images here";
    }
    EXPECT_FALSE(chain.WaitsForDisplay(1)) << "image " << image << " is still out";
  }
  // Two in a row, with one allowed: the second waits until the first was taken.
  static_cast<void>(chain.Present(true));
  static_cast<void>(chain.Present(true));
  EXPECT_TRUE(chain.WaitForDisplay(1));
  EXPECT_FALSE(chain.WaitsForDisplay(1));

  // A chain whose images went with a new size counts from the start.
  static_cast<void>(chain.Present(true));
  ASSERT_EQ(chain.Resize(kWidth / 2U, kHeight / 2U), S_OK);
  static_cast<void>(chain.Present(true));
  EXPECT_TRUE(chain.WaitForDisplay(1)) << "waited for an image that is gone";
}
