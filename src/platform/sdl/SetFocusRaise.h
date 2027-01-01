// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace platform::window::sdl
{
  /**
   * Added in our engine implementation (issue #594): whether the Win32 shim's SetFocus raises `window`.
   */
  [[nodiscard]] constexpr bool SetFocusRaises(
    const void* const window,
    const void* const keyboardFocus
  ) noexcept
  {
    return window != nullptr && keyboardFocus != nullptr;
  }

  /**
   * Added in our engine implementation (issue #594): the Win32 shim's focus hook. It asks the window system to raise
   * `window` (`raise`, SDL_RaiseWindow) only when SetFocusRaises allows it, and returns whether it did.
   */
  template <class Raise>
  bool FocusWindow(
    void* const window,
    const void* const keyboardFocus,
    Raise&& raise
  )
  {
    const bool raises = SetFocusRaises(window, keyboardFocus);
    if (raises) {
      raise(window);
    }
    return raises;
  }
} // namespace platform::window::sdl
