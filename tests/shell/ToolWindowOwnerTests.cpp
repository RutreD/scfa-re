// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A developer window's owner (src/platform/sdl/ToolWindowOwner.h, issue #593): a hidden window takes
// its owner only when it is shown, since on macOS SDL attaches an owned window as an AppKit child
// window and AppKit puts a child window on screen as it is attached. The rule's tests need no
// window; the ToolWindowOwner tests make real ones and skip without a window system.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <cstring>

#include "platform/Window.h"
#include "platform/sdl/ToolWindow.h"
#include "platform/sdl/ToolWindowOwner.h"

namespace
{
  constexpr const char* kToolTitle = "Owner test tool";

  /**
   * A tool window that draws nothing.
   */
  class EmptyToolWindow final : public platform::tools::ToolWindow
  {
  public:
    EmptyToolWindow()
      : ToolWindow(kToolTitle, 64, 64)
    {}

  private:
    void Draw() override {}
  };

  SDL_Window* FindWindow(
    const char* const title
  )
  {
    SDL_Window* found = nullptr;
    int count = 0;
    if (SDL_Window** const windows = SDL_GetWindows(&count); windows != nullptr) {
      for (int index = 0; index < count && found == nullptr; ++index) {
        if (std::strcmp(SDL_GetWindowTitle(windows[index]), title) == 0) {
          found = windows[index];
        }
      }
      SDL_free(windows);
    }
    return found;
  }

  class ToolWindowOwner : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      if (!platform::window::Init()) {
        GTEST_SKIP() << "no window system";
      }
      // A plain hidden window: an owner needs no renderer, and a hidden one puts nothing on screen.
      mOwner = SDL_CreateWindow("Owner test frame", 64, 64, SDL_WINDOW_HIDDEN);
      if (mOwner == nullptr) {
        GTEST_SKIP() << "no window: " << SDL_GetError();
      }
    }

    void TearDown() override
    {
      if (mOwner != nullptr) {
        SDL_DestroyWindow(mOwner);
      }
      if (platform::window::IsInitialized()) {
        platform::window::Shutdown();
      }
    }

    /**
     * Whether this window system gives a window an owner at all (SDL's offscreen and dummy
     * drivers don't).
     */
    [[nodiscard]] bool OwnersWork() const
    {
      SDL_Window* const probe = SDL_CreateWindow("Owner test probe", 16, 16, SDL_WINDOW_HIDDEN);
      if (probe == nullptr) {
        return false;
      }
      const bool works = SDL_SetWindowParent(probe, mOwner);
      SDL_DestroyWindow(probe);
      return works;
    }

    SDL_Window* mOwner = nullptr;
  };
} // namespace

namespace
{
  int gFrame = 0;
  int gNextFrame = 0;
} // namespace

TEST(
  ToolWindowOwnerRule,
  AHiddenWindowTakesNoNewOwner
)
{
  EXPECT_EQ(platform::tools::OwnerNow<int>(false, &gFrame, nullptr), nullptr);
}

TEST(
  ToolWindowOwnerRule,
  AShownWindowHasTheOwnerGiven
)
{
  EXPECT_EQ(platform::tools::OwnerNow<int>(true, &gFrame, nullptr), &gFrame);
  EXPECT_EQ(platform::tools::OwnerNow<int>(true, nullptr, &gFrame), nullptr);
}

TEST(
  ToolWindowOwnerRule,
  AHiddenWindowKeepsTheOwnerGivenAndLetsGoOfAnother
)
{
  EXPECT_EQ(platform::tools::OwnerNow<int>(false, &gFrame, &gFrame), &gFrame);
  EXPECT_EQ(platform::tools::OwnerNow<int>(false, &gNextFrame, &gFrame), nullptr);
  EXPECT_EQ(platform::tools::OwnerNow<int>(false, nullptr, &gFrame), nullptr);
}

TEST(
  ToolWindowOwnerRule,
  AWindowStandsAloneWhileItsOwnerIsMinimizedForIt
)
{
  // Full screen in a display mode of its own: the owner goes as the log window opens, and would take it along.
  EXPECT_EQ(platform::tools::OwnerNow<int>(true, &gFrame, nullptr, true), nullptr);
  EXPECT_EQ(platform::tools::OwnerNow<int>(true, &gFrame, &gFrame, true), nullptr);
  EXPECT_EQ(platform::tools::OwnerNow<int>(true, &gFrame, nullptr, false), &gFrame) << "back with a window that stays";
}

TEST_F(
  ToolWindowOwner,
  AHiddenWindowTakesItsOwnerWhenShown
)
{
  EmptyToolWindow tool;
  if (!tool.IsValid()) {
    GTEST_SKIP() << "no tool window";
  }
  SDL_Window* const window = FindWindow(kToolTitle);
  ASSERT_NE(window, nullptr);

  tool.SetOwner(mOwner);
  EXPECT_EQ(SDL_GetWindowParent(window), nullptr);

  tool.Show(true);
  if (OwnersWork()) {
    EXPECT_EQ(SDL_GetWindowParent(window), mOwner);
  }
  tool.Show(false);
}

TEST_F(
  ToolWindowOwner,
  AShownWindowTakesANewOwnerAtOnce
)
{
  EmptyToolWindow tool;
  if (!tool.IsValid() || !OwnersWork()) {
    GTEST_SKIP() << "no tool window or no owners";
  }
  SDL_Window* const window = FindWindow(kToolTitle);
  ASSERT_NE(window, nullptr);

  tool.Show(true);
  tool.SetOwner(mOwner);
  EXPECT_EQ(SDL_GetWindowParent(window), mOwner);

  tool.SetOwner(nullptr);
  EXPECT_EQ(SDL_GetWindowParent(window), nullptr);
  tool.Show(false);
}

TEST_F(
  ToolWindowOwner,
  AnOwnerGoneWhileHiddenLeavesTheWindowWithoutOne
)
{
  EmptyToolWindow tool;
  if (!tool.IsValid()) {
    GTEST_SKIP() << "no tool window";
  }
  SDL_Window* const window = FindWindow(kToolTitle);
  ASSERT_NE(window, nullptr);

  const SDL_WindowID toolId = SDL_GetWindowID(window);
  tool.SetOwner(mOwner);
  SDL_DestroyWindow(mOwner);
  mOwner = nullptr;
  // SDL destroys a window with its parent: the tool must have had none.
  ASSERT_EQ(SDL_GetWindowFromID(toolId), window);

  tool.Show(true);
  EXPECT_EQ(SDL_GetWindowParent(window), nullptr);
  tool.Show(false);
}

TEST_F(
  ToolWindowOwner,
  AHiddenWindowGivenANewOwnerLetsGoOfTheOldOne
)
{
  EmptyToolWindow tool;
  if (!tool.IsValid() || !OwnersWork()) {
    GTEST_SKIP() << "no tool window or no owners";
  }
  SDL_Window* const window = FindWindow(kToolTitle);
  ASSERT_NE(window, nullptr);
  SDL_Window* const next = SDL_CreateWindow("Owner test next frame", 64, 64, SDL_WINDOW_HIDDEN);
  ASSERT_NE(next, nullptr);

  tool.SetOwner(mOwner);
  tool.Show(true);
  tool.Show(false);
  tool.SetOwner(next);
  EXPECT_EQ(SDL_GetWindowParent(window), nullptr);

  tool.Show(true);
  EXPECT_EQ(SDL_GetWindowParent(window), next);
  tool.Show(false);
  tool.SetOwner(nullptr);
  SDL_DestroyWindow(next);
}

TEST_F(
  ToolWindowOwner,
  AWindowUnderAShownOwnerStaysHiddenUntilShown
)
{
  EmptyToolWindow tool;
  if (!tool.IsValid() || !OwnersWork()) {
    GTEST_SKIP() << "no tool window or no owners";
  }
  SDL_Window* const window = FindWindow(kToolTitle);
  ASSERT_NE(window, nullptr);
  SDL_Window* const shownOwner = SDL_CreateWindow("Owner test shown frame", 64, 64, 0);
  ASSERT_NE(shownOwner, nullptr);

  tool.SetOwner(shownOwner);
  EXPECT_NE(SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN, 0u);
  EXPECT_EQ(SDL_GetWindowParent(window), nullptr);

  tool.Show(true);
  EXPECT_EQ(SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN, 0u);
  EXPECT_EQ(SDL_GetWindowParent(window), shownOwner);
  tool.Show(false);
  tool.SetOwner(nullptr);
  SDL_DestroyWindow(shownOwner);
}
