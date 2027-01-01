// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/sdl/scripted-input/Arguments.h"
#include <SDL3/SDL_video.h>

namespace platform::window::test::steps
{
  struct InputState;

  /**
   * Resolve once per step. A missing or ambiguous explicit target must not fall through to focus.
   */
  [[nodiscard]] SDL_Window* RequireWindow(InputState& script, std::string_view name, bool mustBeVisible = true);
  [[nodiscard]] SDL_Window* KeyWindow(InputState& script);
  [[nodiscard]] SDL_Window* TargetWindow(InputState& script, Arguments words);
} // namespace platform::window::test::steps
