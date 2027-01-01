// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#decisions
#pragma once

#include <SDL3/SDL_events.h>

namespace platform::window::test::steps
{
  struct InputState;

  /**
   * SDL reports absolute mouse events under the global ID.
   */
  inline constexpr SDL_MouseID kAbsoluteMouseId = 0;

  struct MouseButtonReceipt
  {
    SDL_MouseButtonEvent edge{};
    bool discard = false;
    bool queued = false;
  };

  /**
   * The window owner sets focus and validates client coordinates before sending either kind of edge.
   */
  [[nodiscard]] bool SendMotion(InputState& script, const SDL_MouseMotionEvent& motion);
  void SendButton(InputState& script, MouseButtonReceipt& receipt);
  /**
   * Disable only automatic capture. Refuses while any live window owns capture, whoever holds the mouse focus.
   */
  [[nodiscard]] bool PrepareMousePress(InputState& script);
  void EndMouseSubmission(InputState& script);
} // namespace platform::window::test::steps
