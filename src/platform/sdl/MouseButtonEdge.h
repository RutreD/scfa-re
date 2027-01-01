// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#decisions
#pragma once

#include <bit>
#include <SDL3/SDL_events.h>

namespace platform::window::sdl
{
  /**
   * Match the accepted SDL button payload, including signed zero and excluding padding.
   */
  [[nodiscard]] inline bool SameMouseButtonEdge(
    const SDL_MouseButtonEvent& left,
    const SDL_MouseButtonEvent& right
  ) noexcept
  {
    return left.type == right.type && left.timestamp == right.timestamp && left.windowID == right.windowID &&
      left.which == right.which && left.button == right.button && left.down == right.down &&
      left.clicks == right.clicks && std::bit_cast<Uint32>(left.x) == std::bit_cast<Uint32>(right.x) &&
      std::bit_cast<Uint32>(left.y) == std::bit_cast<Uint32>(right.y);
  }
} // namespace platform::window::sdl
