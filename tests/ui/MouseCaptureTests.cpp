// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The window's mouse capture and the Maui event mapper (moho/ui/CMauiEventMapper.cpp): a capture a press took (every
// Maui Button posts a dragger on its press) goes with the mapper. The in-game launcher's switch to a game's lobby
// destroys the frames while the mouse may still be captured, so the window kept every mouse event, its title bar and
// close button included.
#include <cstdint>

#include <gtest/gtest.h>

#include "moho/ui/UiPrivate.h"
#include "platform/PlatformDefines.h"

namespace
{
  /**
   * A window of this thread to take the capture with; the POSIX stand-in keeps any handle.
   */
  class CaptureWindow
  {
  public:
    CaptureWindow()
    {
#if SCFA_PLATFORM_WINDOWS
      mWindow =
        ::CreateWindowExW(0, L"STATIC", L"capture test", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
#else
      mWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x5ca));
#endif
    }

    ~CaptureWindow()
    {
#if SCFA_PLATFORM_WINDOWS
      if (mWindow != nullptr) {
        ::DestroyWindow(mWindow);
      }
#endif
    }

    CaptureWindow(const CaptureWindow&) = delete;
    CaptureWindow& operator=(const CaptureWindow&) = delete;

    [[nodiscard]] HWND Handle() const noexcept
    {
      return mWindow;
    }

  private:
    HWND mWindow = nullptr;
  };
} // namespace

TEST(
  MauiMouseCapture,
  AMapperThatHeldTheCaptureLetsItGo
)
{
  CaptureWindow window;
  ASSERT_NE(window.Handle(), nullptr);
  (void)::SetCapture(window.Handle());
  ASSERT_EQ(::GetCapture(), window.Handle());
  const auto* const mapper = new moho::CMauiEventMapper(nullptr);
  sMouseIsCaptured = 1; // as func_SetMouseCapture leaves it after a press
  sMouseCaptureOwner = mapper;

  delete mapper;

  EXPECT_EQ(sMouseIsCaptured, 0);
  EXPECT_EQ(sMouseCaptureOwner, nullptr);
  EXPECT_EQ(::GetCapture(), nullptr);
}

/**
 * Each window has a frame and a mapper of its own: the end of the second leaves a drag in the first alone
 * (https://github.com/Draiget/scfa-re/issues/1269).
 */
TEST(
  MauiMouseCapture,
  AMapperLeavesTheCaptureOfAnotherOne
)
{
  CaptureWindow window;
  ASSERT_NE(window.Handle(), nullptr);
  (void)::SetCapture(window.Handle());
  const auto* const owner = new moho::CMauiEventMapper(nullptr);
  const auto* const other = new moho::CMauiEventMapper(nullptr);
  sMouseIsCaptured = 1;
  sMouseCaptureOwner = owner;

  delete other;

  EXPECT_EQ(sMouseIsCaptured, 1);
  EXPECT_EQ(::GetCapture(), window.Handle());

  delete owner;

  EXPECT_EQ(sMouseIsCaptured, 0);
  EXPECT_EQ(::GetCapture(), nullptr);
}

TEST(
  MauiMouseCapture,
  AMapperThatHeldNoCaptureLeavesAnothersAlone
)
{
  CaptureWindow window;
  ASSERT_NE(window.Handle(), nullptr);
  (void)::SetCapture(window.Handle());
  sMouseIsCaptured = 0; // the capture isn't the UI's (a drag in another part of the program)

  delete new moho::CMauiEventMapper(nullptr);

  EXPECT_EQ(::GetCapture(), window.Handle());
  (void)::ReleaseCapture();
}
