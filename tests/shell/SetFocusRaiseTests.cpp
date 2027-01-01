// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Whether the POSIX SetFocus raises a window (src/platform/sdl/SetFocusRaise.h) and records it for
// GetForegroundWindow (src/platform/posix/Win32WindowPosix.cpp), issue #594.

#include "platform/posix/Win32WindowPosix.h"
#include "platform/sdl/SetFocusRaise.h"

#include <Windows.h>
#include <gtest/gtest.h>

using platform::window::sdl::FocusWindow;
using platform::window::sdl::SetFocusRaises;

namespace
{
  int gGameWindow = 0;
  int gLogWindow = 0;
} // namespace

// The cursor enters the viewport while the player works in another application: none of the game's windows holds the
// keyboard focus, so the game stays behind, as Windows' SetFocus leaves it.
TEST(
  SetFocusRaise,
  AGameWithoutTheKeyboardFocusStaysBehind
)
{
  EXPECT_FALSE(SetFocusRaises(&gGameWindow, nullptr));
}

/**
 * The game is the active application: the focus moves to the window, as on Windows.
 */
TEST(
  SetFocusRaise,
  AGameWithTheKeyboardFocusRaisesTheWindow
)
{
  EXPECT_TRUE(SetFocusRaises(&gGameWindow, &gGameWindow));
  EXPECT_TRUE(SetFocusRaises(&gGameWindow, &gLogWindow));
}

/**
 * The focus hook asks the window system to raise the game window only while one of the game's windows holds the
 * keyboard focus, and says whether it did.
 */
TEST(
  SetFocusRaise,
  TheFocusHookRaisesOnlyAGameWithTheKeyboardFocus
)
{
  int raises = 0;
  void* raised = nullptr;
  const auto raise = [&raises, &raised](void* const window) {
    ++raises;
    raised = window;
  };
  EXPECT_FALSE(FocusWindow(&gGameWindow, nullptr, raise));
  EXPECT_EQ(raises, 0);

  EXPECT_TRUE(FocusWindow(&gGameWindow, &gLogWindow, raise));
  EXPECT_EQ(raises, 1);
  EXPECT_EQ(raised, &gGameWindow);
}

/**
 * The cursor enters the viewport of the game in the background: the window system doesn't focus it, so
 * GetForegroundWindow still names none of the game's windows, as on Windows; a focus it gives is recorded.
 */
TEST(
  SetFocusRaise,
  AFocusTheWindowSystemDidNotGiveIsNotRecorded
)
{
  const HWND game = &gGameWindow;
  // The shell hasn't yet seen the keyboard focus leave the game.
  platform::posix::SetFocusedWindow(game);
  platform::posix::gFocusHook = [](void*) {
    return false;
  };
  (void)::SetFocus(game);
  EXPECT_EQ(::GetForegroundWindow(), nullptr);

  platform::posix::gFocusHook = [](void*) {
    return true;
  };
  (void)::SetFocus(game);
  EXPECT_EQ(::GetForegroundWindow(), game);

  platform::posix::gFocusHook = nullptr;
  platform::posix::SetFocusedWindow(nullptr);
}

/**
 * SetFocus(nullptr) raises nothing.
 */
TEST(
  SetFocusRaise,
  NoWindowRaisesNothing
)
{
  EXPECT_FALSE(SetFocusRaises(nullptr, &gGameWindow));
}

/**
 * SetFocus(nullptr) clears the focus though the window system raises nothing, as Win32's SetFocus(NULL) does.
 */
TEST(
  SetFocusRaise,
  ClearingTheFocusIsRecorded
)
{
  platform::posix::SetFocusedWindow(&gGameWindow);
  platform::posix::gFocusHook = [](void*) {
    return false;
  };
  (void)::SetFocus(nullptr);
  EXPECT_EQ(::GetFocus(), nullptr);

  platform::posix::gFocusHook = nullptr;
}
