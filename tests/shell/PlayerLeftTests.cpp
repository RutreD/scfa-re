// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The way of "the player left the app" from the window system to the touch layer's handler
// (src/platform/sdl/TouchSdl.h, PlayerLeft), with SDL's dummy driver: no window is shown.

#include "platform/Window.h"
#include "platform/sdl/TouchSdl.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>
#include <string>

namespace
{
  std::string gSeen; ///< what the handler got: f for a finger that came down, L for the player who left

  bool Handler(
    const void* const sdlEvent
  )
  {
    const Uint32 type = static_cast<const SDL_Event*>(sdlEvent)->type;
    if (type == SDL_EVENT_FINGER_DOWN) {
      gSeen += 'f';
    } else if (type == SDL_EVENT_DID_ENTER_BACKGROUND) {
      gSeen += 'L';
    }
    return false;
  }

  class PlayerLeft : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0")); // the host has the fingers, as on a phone
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      platform::window::touch::SetFingerHandler(&Handler);
      Run(); // what starting has queued
    }

    void TearDown() override
    {
      platform::window::touch::SetFingerHandler(nullptr);
      platform::window::Shutdown();
      (void)SDL_ResetHint(SDL_HINT_TOUCH_MOUSE_EVENTS);
    }

    static bool Push(
      const Uint32 type
    )
    {
      SDL_Event event{};
      event.type = type;
      return SDL_PushEvent(&event);
    }

    /**
     * Empties the queue as the game's loop does. Returns what the handler got.
     */
    static std::string Run()
    {
      gSeen.clear();
      for (platform::window::Event event{}; platform::window::PollEvent(event); event = {}) {}
      return gSeen;
    }
  };
} // namespace

TEST_F(
  PlayerLeft,
  ComesBehindTheTouchesThatWait
)
{
  ASSERT_TRUE(Push(SDL_EVENT_FINGER_DOWN));
  platform::window::touch::PlayerLeft();
  EXPECT_EQ(Run(), "fL");
  EXPECT_EQ(Run(), "");
}

/**
 * The game may be busy for so long that SDL takes no more events.
 */
TEST_F(
  PlayerLeft,
  AFullQueueDoesNotLoseIt
)
{
  const Uint32 other = SDL_RegisterEvents(1);
  constexpr int kMoreThanSdlTakes = 1 << 20;
  ASSERT_TRUE(Push(SDL_EVENT_FINGER_DOWN));
  int taken = 0;
  while (taken < kMoreThanSdlTakes && Push(other)) {
    ++taken;
  }
  ASSERT_LT(taken, kMoreThanSdlTakes) << "the queue never fills, so this test shows nothing";
  platform::window::touch::PlayerLeft();
  EXPECT_EQ(Run(), "fL");
  EXPECT_EQ(Run(), "");
}
