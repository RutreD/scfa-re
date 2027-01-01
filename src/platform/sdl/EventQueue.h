// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1413): what SDL's own event queue holds.

#include <SDL3/SDL_events.h>

namespace platform::window::sdl
{
  /**
   * @brief Whether an event waits that SDL_PollEvent would hand out.
   *
   * SDL_HasEvents also counts the mark that SDL_PollEvent puts behind the events of one round, so it says yes to a
   * queue that has nothing for the game.
   */
  [[nodiscard]] inline bool QueueHoldsEvents()
  {
    return SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0;
  }
} // namespace platform::window::sdl
