// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#states-and-events
#pragma once

#include <SDL3/SDL_events.h>

namespace platform::window::test::steps
{
  struct InputState;

  /**
   * Window thread only. The poller selects its scripted route at session boundaries.
   */
  using SelectDispatch = void (*)(InputState* active);
  void SetDispatchSelector(SelectDispatch select);
  [[nodiscard]] InputState* Receiving() noexcept;

  /**
   * Called only if neither attempt at releasing a delivered press could reach the queue.
   * A tool owns a window-local copy. The platform's poll state spans all engine windows.
   */
  using CancelModifier = void (*)(SDL_WindowID window, SDL_Keycode key, SDL_Scancode scan, SDL_Keymod remaining);
  using CancelButton = void (*)(Uint8 button);
  /**
   * A tool can receive a chord without receiving its modifier edges. Its last queued
   * key can still carry the mask after the script has stopped.
   */
  struct ToolMaskHooks
  {
    void (*queued)(const SDL_KeyboardEvent& up, SDL_Keymod mask);
    void (*ended)(SDL_Keymod mask);
  };
  void SetToolMaskHooks(ToolMaskHooks hooks);

  void ObservePolledModifier(InputState& script, const SDL_KeyboardEvent& key, CancelModifier cancel);
  [[nodiscard]] SDL_Keymod ObserveToolModifier(InputState& script, const SDL_KeyboardEvent& key, CancelModifier cancel);
  void ObserveButton(InputState& script, const SDL_MouseButtonEvent& button, CancelButton cancel);
  void RestoreModifiers(InputState& script, SDL_Event& event);
} // namespace platform::window::test::steps
