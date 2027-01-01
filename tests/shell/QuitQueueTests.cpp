// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The way of a player's quit from the window system to the game's event (issue #881), with the whole window library but
// without a screen: SDL's dummy driver makes no window and no Dock icon. What the game then does is in
// ShellQuitTests.cpp and QuitRequestTests.cpp, and who quits, the player or the system, in MacQuitTests.cpp.

#include "moho/app/AppRuntimeTypes.h"
#include "platform/Window.h"
#include "platform/sdl/WindowSdlPlatform.h"

#include <SDL3/SDL.h>
#include <type_traits>
#include <gtest/gtest.h>

#if SCFA_PLATFORM_MACOS // Cocoa's terminate:
#include "MacQuitApplication.h"
#endif

namespace
{
  class QuitQueue : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      (void)Quits(); // what starting has queued
    }

    void TearDown() override
    {
      platform::window::Shutdown();
    }

    /**
     * Empties the queue as the game's loop does. Returns how many of the events were a player's quit.
     */
    static int Quits()
    {
      int quits = 0;
      for (platform::window::Event event{}; platform::window::PollEvent(event); event = {}) {
        quits += event.type == platform::window::EventType::QuitRequested ? 1 : 0;
      }
      return quits;
    }
  };
} // namespace

TEST_F(
  QuitQueue,
  ARequestArrivesOnce
)
{
  platform::window::sdl::QueueQuitRequest();
  EXPECT_TRUE(platform::window::HasEvents());
  EXPECT_EQ(Quits(), 1);
  EXPECT_EQ(Quits(), 0);
}

/**
 * ShellApp's own answer ends the program at once, so the game has to give its own (WSupComFrame.cpp).
 */
static_assert(std::is_same_v<decltype(&moho::MohoApp::OnQuitRequested), void (moho::MohoApp::*)()>);

/**
 * The game may be busy for so long that SDL takes no more events.
 */
TEST_F(
  QuitQueue,
  AFullQueueDoesNotLoseIt
)
{
  SDL_Event other{};
  other.type = SDL_RegisterEvents(1);
  constexpr int kMoreThanSdlTakes = 1 << 20;
  int taken = 0;
  while (taken < kMoreThanSdlTakes && SDL_PushEvent(&other)) {
    ++taken;
  }
  ASSERT_LT(taken, kMoreThanSdlTakes) << "the queue never fills, so this test shows nothing";
  platform::window::sdl::QueueQuitRequest();
  EXPECT_EQ(Quits(), 1);
}

#if SCFA_PLATFORM_MACOS // Cocoa's terminate:
/**
 * Dummy SDL creates no application. Let the real startup hook install itself on the stand-in.
 * Without that hook terminate: increments the stand-in counter and the queue stays empty.
 */
TEST_F(
  QuitQueue,
  TheApplicationsQuitArrives
)
{
  auto& application = mac_quit_test::Application();
  ASSERT_NE(application.receiver, nullptr);
  application.systemQuits = 0;
  ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
  ASSERT_TRUE(mac_quit_test::InstallOnStandIn(&platform::window::sdl::OnInit));
  mac_quit_test::RequestQuit();
  EXPECT_EQ(application.systemQuits, 0U);
  EXPECT_EQ(Quits(), 1);
  EXPECT_EQ(Quits(), 0);
}
#endif
