// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/sdl/TestInput.h"

#include <memory>
#include <string>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <gtest/gtest.h>

namespace scripted_input
{
  struct ScriptResult
  {
    unsigned failures = 0;
    unsigned completions = 0;
    unsigned resumeCommands = 0;
    unsigned tracedWaits = 0;
    unsigned privateClipboardNotices = 0;
    bool throwOnWarning = false;
    bool throwOnStep = false;
    bool ranLaterStep = false;
    bool identifiedMissingWindow = false;
    bool identifiedMissingFocus = false;
    bool missingMouseCleanup = false;
    bool rejectedMouseRelease = false;
    bool rejectedMousePress = false;
    std::string failure;
    std::string frames;
    std::string clipboard;
  };

  extern ScriptResult result;
  extern SDL_WindowID primary;
  extern SDL_WindowID viewport;
  using DummyWindow = std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>;

  void ExpireWait();
  [[nodiscard]] bool StartFixture(const char* text, platform::window::test::CommandRunner command = nullptr);
  [[nodiscard]] DummyWindow CreateDummyWindow(const char* title = "Forged Alliance input fixture");

  class TestInputScriptTests : public testing::Test
  {
  protected:
    void SetUp() override
    {
      primary = 0;
      viewport = 0;
      result = {};
      SDL_SetMainReady();
      ASSERT_TRUE(SDL_Init(SDL_INIT_EVENTS)) << SDL_GetError();
    }

    void TearDown() override
    {
      SDL_SetEventFilter(nullptr, nullptr);
      platform::window::test::Stop();
      SDL_SetModState(SDL_KMOD_NONE);
      SDL_Quit();
      SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    }
  };
} // namespace scripted_input
