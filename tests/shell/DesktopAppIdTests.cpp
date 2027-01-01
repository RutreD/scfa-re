// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A Linux desktop finds the menu entry of a window, and with it the window's icon, by the application id. SDL gives it
// the program's file name unless the game names one before the windows are made; setup's side is in
// tests/setup/SetupDesktopEntryTests.cpp.

#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_LINUX // _LINUX: desktop entries

#include "platform/Window.h"
#include "platform/posix/Freedesktop.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

TEST(
  DesktopAppId,
  TheGamesWindowsCarryTheNameOfSetupsEntry
)
{
  ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
  ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
  // What SDL's Wayland and X11 windows take their id from (SDL_GetAppID, src/core/unix/SDL_appid.c).
  EXPECT_STREQ(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING), platform::posix::kDesktopAppId);
  platform::window::Shutdown();
}
#endif
