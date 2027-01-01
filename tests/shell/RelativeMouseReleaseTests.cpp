// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A mouse that drags the camera is let go also when the window system refuses at first (issue #1344).
#include "platform/Window.h"
#include "scripted-input/DummyMouseCapture.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

namespace
{
  using scripted_input::DummyRelativeMouse;

  class RelativeMouseRelease : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      mWindow = Create();
      ASSERT_NE(mWindow, nullptr) << SDL_GetError();
    }

    void TearDown() override
    {
      platform::window::Shutdown();
    }

    /**
     * A window that has the mouse and the keyboard, without Vulkan: the dummy driver has none.
     */
    static platform::window::Handle Create()
    {
      SDL_Window* const window = SDL_CreateWindow("mouse", 320, 240, 0);
      if (window != nullptr) {
        (void)SDL_RaiseWindow(window);
        SDL_WarpMouseInWindow(window, 40.0f, 30.0f);
      }
      return window;
    }

    /**
     * What the game does once a frame.
     */
    static void TakeEvents()
    {
      platform::window::Event event;
      while (platform::window::PollEvent(event)) {}
    }

    platform::window::Handle mWindow = nullptr;
  };
} // namespace

TEST_F(
  RelativeMouseRelease,
  ARefusalEndsTheDragAndEachFrameAsksAgain
)
{
  const DummyRelativeMouse driver(2U);
  ASSERT_TRUE(driver.installed);
  ASSERT_TRUE(platform::window::SetRelativeMouseMode(true));
  ASSERT_TRUE(DummyRelativeMouse::on);
  TakeEvents();
  EXPECT_TRUE(DummyRelativeMouse::on) << "a frame ended a drag that goes on";
  int x = 0;
  int y = 0;
  EXPECT_TRUE(platform::window::GetRelativeMouseDelta(x, y));

  EXPECT_TRUE(platform::window::SetRelativeMouseMode(false)) << "the game would believe that its drag goes on";
  EXPECT_FALSE(platform::window::GetRelativeMouseDelta(x, y)) << "the camera would go on with the mouse";
  EXPECT_TRUE(DummyRelativeMouse::on);
  TakeEvents();
  EXPECT_TRUE(DummyRelativeMouse::on);
  TakeEvents();
  EXPECT_FALSE(DummyRelativeMouse::on);
  EXPECT_EQ(DummyRelativeMouse::releases, 3U);
  TakeEvents();
  EXPECT_EQ(DummyRelativeMouse::releases, 3U) << "nothing is held any more";
}

TEST_F(
  RelativeMouseRelease,
  ANewDragMayBeginBeforeTheMouseWasLetGo
)
{
  const DummyRelativeMouse driver(1U);
  ASSERT_TRUE(platform::window::SetRelativeMouseMode(true));
  EXPECT_TRUE(platform::window::SetRelativeMouseMode(false));
  EXPECT_TRUE(platform::window::SetRelativeMouseMode(true));
  TakeEvents();
  EXPECT_TRUE(DummyRelativeMouse::on) << "the frame ended the new drag";
  int x = 0;
  int y = 0;
  EXPECT_TRUE(platform::window::GetRelativeMouseDelta(x, y));
  EXPECT_TRUE(platform::window::SetRelativeMouseMode(false));
  EXPECT_FALSE(DummyRelativeMouse::on);
}

TEST_F(
  RelativeMouseRelease,
  AWindowThatGoesIsForgottenAlsoAfterARefusal
)
{
  const DummyRelativeMouse driver(1U);
  ASSERT_TRUE(platform::window::SetRelativeMouseMode(true));
  platform::window::Destroy(mWindow);
  EXPECT_FALSE(DummyRelativeMouse::on) << "SDL asks again when the window loses the keyboard";
  const unsigned asked = DummyRelativeMouse::releases;
  TakeEvents();
  EXPECT_EQ(DummyRelativeMouse::releases, asked) << "a window that is gone was asked";
  mWindow = Create();
  EXPECT_TRUE(platform::window::SetRelativeMouseMode(true));
  EXPECT_TRUE(platform::window::SetRelativeMouseMode(false));
  EXPECT_FALSE(DummyRelativeMouse::on);
}
