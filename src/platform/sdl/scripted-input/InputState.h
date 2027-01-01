// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/sdl/TestInputQueue.h"
#include "platform/sdl/scripted-input/Dispatch.h"

#include <array>
#include <optional>
#include <string>
#include <SDL3/SDL_hints.h>

namespace platform::window::test::steps
{
  /**
   * Only the window thread can acquire or restore this process-wide SDL setting.
   */
  struct MouseCaptureHint
  {
    std::optional<std::string> previous;
    SDL_HintPriority priority = SDL_HINT_DEFAULT;
  };

  struct HeldMouseButton
  {
    /**
     * @brief The owner and original down edge. A zero timestamp means SDL refused the press.
     */
    SDL_MouseButtonEvent press{};
    float releaseX = 0.0f;
    float releaseY = 0.0f;
    CancelButton cancel = nullptr;
    Uint8 sentReleaseClicks = 0;
  };

  struct KeyPress
  {
    Uint64 timestamp;
    SDL_WindowID window;
    SDL_Keymod modifiers;
    Uint8 modifierIndex = 0;
    CancelModifier cancel = nullptr;
    SDL_Keymod delivered = SDL_KMOD_NONE;
  };

  /**
   * Main thread only. These are facts about admitted input. The frame loop, log callback,
   * commands, clipboard and dialogs have no place in a keyboard or pointer operation.
   */
  struct InputState
  {
    SDL_WindowID mainWindow = 0;
    SDL_WindowID viewWindow = 0;
    std::size_t next = 0;
    platform::window::sdl::TestInputQueue queue;
    std::optional<std::string> missingWindow;
    const char* stepFailure = nullptr;
    /**
     * Diagnostics are emitted only after every owned input and prepared answer has been retired.
     */
    SDL_Keycode firstRejectedKeyRelease = SDLK_UNKNOWN;
    SDL_MouseButtonFlags rejectedMouseReleases = 0;
    std::array<HeldMouseButton, 3> heldMouseButtons{};
    std::optional<MouseCaptureHint> captureHint;
    std::array<KeyPress, 3> heldModifiers{};
    SDL_Keymod emulatedModifiers = SDL_KMOD_NONE;
    Uint64 lastKeyTimestamp = 0;
    Uint8 heldCount = 0;
  };
} // namespace platform::window::test::steps
