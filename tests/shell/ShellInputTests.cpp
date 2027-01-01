// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The keyboard and the wheel on their way from the window system to a window of the game
// (src/platform/sdl/WindowSdl.cpp, src/platform/shell/Shell.cpp), and the system's changes of full screen on theirs to
// the game, with SDL's dummy driver: no window is shown.
#include "platform/Window.h"
#include "platform/shell/Shell.h"
#include "platform/shell/frame.h"

#include <memory>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

namespace
{
  using platform::window::Event;
  using platform::window::EventType;

  /**
   * Takes each key press when told to, as the game takes a hotkey, and keeps the characters and the wheel's turns.
   */
  class ListeningWindow : public ShellTopLevelWindow
  {
  public:
    ListeningWindow()
      : ShellTopLevelWindow(nullptr, -1, L"input test", ShellPoint(0, 0), ShellSize(64, 64))
    {}

    bool ProcessEvent(
      ShellEvent& event
    ) override
    {
      if (event.GetEventType() == SHELL_EVT_CHAR) {
        typed += static_cast<char32_t>(static_cast<ShellKeyEvent&>(event).GetKeyCode());
      } else if (event.GetEventType() == SHELL_EVT_MOUSEWHEEL) {
        const int turn = static_cast<ShellMouseEvent&>(event).GetWheelRotation();
        turned += turn;
        emptyTurns += turn == 0 ? 1 : 0;
      }
      return event.GetEventType() == SHELL_EVT_KEY_DOWN && takesKeys;
    }

    bool takesKeys = false;
    std::u32string typed;
    int turned = 0;
    int emptyTurns = 0;
  };

  class ShellInput : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      first = std::make_unique<ListeningWindow>();
      second = std::make_unique<ListeningWindow>();
      ASSERT_NE(first->GetPlatformWindow(), nullptr);
      ASSERT_NE(second->GetPlatformWindow(), nullptr);
    }

    void TearDown() override
    {
      first.reset();
      second.reset();
      platform::window::Shutdown();
    }

    static void Send(
      const ListeningWindow& window,
      const EventType type,
      const int virtualKey = 0,
      const char32_t character = 0
    )
    {
      Event event{};
      event.type = type;
      event.window = window.GetPlatformWindow();
      event.virtualKey = virtualKey;
      event.codepoint = character;
      ShellApp::Deliver(event);
    }

    static void Turn(
      const ListeningWindow& window,
      const float notches
    )
    {
      Event event{};
      event.type = EventType::MouseWheel;
      event.window = window.GetPlatformWindow();
      event.wheel = notches;
      ShellApp::Deliver(event);
    }

    /**
     * The keys that the engine reads from SDL's queue.
     */
    static std::vector<Event> Keys()
    {
      std::vector<Event> keys;
      for (Event event{}; platform::window::PollEvent(event); event = {}) {
        if (event.type == EventType::KeyDown || event.type == EventType::KeyUp) {
          keys.push_back(event);
        }
      }
      return keys;
    }

    /**
     * A physical key moves, and the keyboard's layout of that moment has <key> on it.
     */
    static void Move(
      const SDL_Scancode place,
      const SDL_Keycode key,
      const bool down,
      const bool repeat = false
    )
    {
      SDL_Event event{};
      event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      event.key.scancode = place;
      event.key.key = key;
      event.key.down = down;
      event.key.repeat = repeat;
      ASSERT_TRUE(SDL_PushEvent(&event));
    }

    std::unique_ptr<ListeningWindow> first;
    std::unique_ptr<ListeningWindow> second;
  };
} // namespace

// Issue #488: the key that opened the chat must not type into it.
TEST_F(
  ShellInput,
  AKeyThatTheGameTookTypesNothing
)
{
  first->takesKeys = true;
  Send(*first, EventType::KeyDown, 'X');
  Send(*first, EventType::Text, 0, U'x');
  Send(*first, EventType::Text, 0, U'y');
  EXPECT_EQ(first->typed, U"y");
}

/**
 * Issue #1331: a hotkey without a character of its own took the first letter of the next text.
 */
TEST_F(
  ShellInput,
  AKeyThatTheGameTookLeavesTheNextTextWhole
)
{
  first->takesKeys = true;
  Send(*first, EventType::KeyDown, 'X');
  Send(*first, EventType::KeyUp, 'X');
  Send(*first, EventType::Text, 0, U'Ж');
  EXPECT_EQ(first->typed, U"Ж") << "after the key went up";

  Send(*first, EventType::KeyDown, 'X');
  Send(*second, EventType::Text, 0, U'Ж');
  Send(*second, EventType::Text, 0, U'я');
  EXPECT_EQ(second->typed, U"Жя") << "in another window";

  first->typed.clear();
  Send(*first, EventType::KeyDown, 'X');
  Send(*first, EventType::FocusLost);
  Send(*first, EventType::FocusGained);
  Send(*first, EventType::Text, 0, U'я');
  EXPECT_EQ(first->typed, U"я") << "after the window lost the keyboard and got it back";
}

/**
 * Two keys overlap when somebody types fast: the release of the one before does not let the character through.
 */
TEST_F(
  ShellInput,
  TheReleaseOfAnotherKeyChangesNothing
)
{
  Send(*first, EventType::KeyDown, 'Y');
  first->takesKeys = true;
  Send(*first, EventType::KeyDown, 'X');
  Send(*first, EventType::KeyUp, 'Y');
  Send(*first, EventType::Text, 0, U'x');
  EXPECT_EQ(first->typed, U"");
}

/**
 * Issue #1273: a touchpad turns the wheel by less than one of Windows' units at a time.
 */
TEST_F(
  ShellInput,
  SmallTurnsOfTheWheelAddUp
)
{
  for (const float direction : {1.0f, -1.0f}) {
    first->turned = 0;
    for (int step = 0; step < 32; ++step) {
      Turn(*first, direction / 256.0f);
    }
    EXPECT_EQ(first->turned, direction > 0.0f ? 15 : -15);
  }
  EXPECT_EQ(first->emptyTurns, 0) << "the scripts scroll down for a turn of 0";
  first->turned = 0;
  Turn(*first, 1.0f);
  Turn(*first, -2.0f);
  EXPECT_EQ(first->turned, -120);
}

TEST_F(
  ShellInput,
  ARestOfTheWheelStaysWithItsWindow
)
{
  Turn(*first, 1.0f / 256.0f);
  Turn(*second, 1.0f / 256.0f);
  EXPECT_EQ(first->turned, 0);
  EXPECT_EQ(second->turned, 0);
}

/**
 * Issue #1439: SDL gives a turn sideways as a wheel event whose vertical part is 0. It must not spend half a unit.
 */
TEST_F(
  ShellInput,
  ZeroVerticalWheelPreservesRemainder
)
{
  Turn(*second, 1.0f); // nothing left over from another test
  for (const float direction : {1.0f, -1.0f}) {
    const int whole = direction > 0.0f ? 8 : -8;
    first->turned = second->turned = 0;
    Turn(*first, direction / 16.0f); // 7.5 units
    EXPECT_EQ(first->turned, whole);
    for (int step = 0; step < 3; ++step) {
      Turn(*first, 0.0f);
      Turn(*second, 0.0f);
    }
    EXPECT_EQ(first->turned, whole);
    Turn(*first, direction / 16.0f); // the other half
    EXPECT_EQ(first->turned, direction > 0.0f ? 15 : -15);
    EXPECT_EQ(second->turned, 0);
  }
  EXPECT_EQ(first->emptyTurns + second->emptyTurns, 0);
}

/**
 * Issue #1329: the layout changes while a key is held, and its release names another letter.
 */
TEST_F(
  ShellInput,
  AReleaseEndsThePressThatWasMade
)
{
  (void)Keys(); // what starting has queued
  Move(SDL_SCANCODE_Y, SDLK_Y, true);
  Move(SDL_SCANCODE_Z, SDLK_Z, true);
  Move(SDL_SCANCODE_Y, SDLK_Z, true, true);
  Move(SDL_SCANCODE_Y, SDLK_Z, false);
  Move(SDL_SCANCODE_Z, SDLK_Y, false);
  Move(SDL_SCANCODE_Y, SDLK_Z, true); // a new press has the letter of the new layout
  Move(SDL_SCANCODE_Y, SDLK_Z, false);
  const std::vector<Event> keys = Keys();
  std::string moves;
  for (const Event& key : keys) {
    moves += key.type == EventType::KeyDown ? '+' : '-';
    moves += static_cast<char>(key.virtualKey);
  }
  EXPECT_EQ(moves, "+Y+Z+Y-Y-Z+Z-Z");
}

namespace
{
  /**
   * A window manager that takes the game out of full screen, or puts it there, tells the game even when the window
   * keeps its size (WSupComFrame::ApplyPendingResize compares the two).
   */
  class FullscreenEvents : public ::testing::TestWithParam<SDL_EventType>
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      mWindow = SDL_CreateWindow("game", 1280, 960, SDL_WINDOW_RESIZABLE);
      ASSERT_NE(mWindow, nullptr) << SDL_GetError();
      (void)Resizes(); // what the new window has queued
    }

    void TearDown() override
    {
      SDL_DestroyWindow(mWindow);
      platform::window::Shutdown();
    }

    /**
     * Empties the queue as the game's loop does. Returns the resizes of the window.
     */
    std::vector<platform::window::Event> Resizes() const
    {
      std::vector<platform::window::Event> resizes;
      for (platform::window::Event event{}; platform::window::PollEvent(event); event = {}) {
        if (event.type == platform::window::EventType::Resized && event.window == mWindow) {
          resizes.push_back(event);
        }
      }
      return resizes;
    }

    SDL_Window* mWindow = nullptr;
  };
} // namespace

TEST_P(
  FullscreenEvents,
  ReachTheGameAsAResizeWhereTheSystemDecides
)
{
  SDL_Event change{};
  change.type = GetParam();
  change.window.windowID = SDL_GetWindowID(mWindow);
  ASSERT_TRUE(SDL_PushEvent(&change)) << SDL_GetError();

  const std::vector<platform::window::Event> resizes = Resizes();
  if (!platform::window::kFollowsSystemFullscreen) {
    EXPECT_TRUE(resizes.empty());
    return;
  }
  ASSERT_EQ(resizes.size(), 1U);
  EXPECT_EQ(resizes.front().width, 1280);
  EXPECT_EQ(resizes.front().height, 960);
}

INSTANTIATE_TEST_SUITE_P(
  BothWays,
  FullscreenEvents,
  ::testing::Values(SDL_EVENT_WINDOW_ENTER_FULLSCREEN, SDL_EVENT_WINDOW_LEAVE_FULLSCREEN)
);
