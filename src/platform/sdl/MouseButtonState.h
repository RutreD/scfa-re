// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>

#include <span>

namespace platform::window::sdl
{
  /**
   * Added in our engine implementation: the mouse buttons held after a button event, as a Win32 mouse message carries
   * them.
   */
  [[nodiscard]] inline SDL_MouseButtonFlags ButtonsHeldAt(
    const SDL_MouseButtonFlags endOfPump,
    const SDL_MouseButtonFlags own,
    const bool down
  ) noexcept
  {
    return down ? (endOfPump | own) : (endOfPump & ~own);
  }

  /**
   * Added in our engine implementation: the mouse buttons held before the button events that still wait in SDL's queue,
   * oldest first. SDL's own state has all of them in it, so the first change of each button that waits is taken back.
   */
  [[nodiscard]] inline SDL_MouseButtonFlags ButtonsBefore(
    SDL_MouseButtonFlags endOfPump,
    const std::span<const SDL_Event> waiting
  ) noexcept
  {
    SDL_MouseButtonFlags seen = 0;
    for (const SDL_Event& event : waiting) {
      const SDL_MouseButtonFlags button = SDL_BUTTON_MASK(event.button.button);
      if ((seen & button) != 0) {
        continue;
      }
      seen |= button;
      endOfPump = ButtonsHeldAt(endOfPump, button, event.type == SDL_EVENT_MOUSE_BUTTON_UP);
    }
    return endOfPump;
  }
} // namespace platform::window::sdl
