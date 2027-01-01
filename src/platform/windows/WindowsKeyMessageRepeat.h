// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <SDL3/SDL_events.h>

namespace platform::window::sdl::windows_key_message_repeat
{
  /**
   * @brief Pending raw scan code on the Windows message producer. Zero means no repeat to match.
   */
  inline constinit thread_local Uint16 pendingRepeatScancode = 0;

  /**
   * @brief Encode the raw scan code SDL reports for a Windows key message.
   * @see WindowsScanCodeToSDLScanCode in SDL_windowsevents.c, from the
   *      [pinned SDL3 release](https://github.com/Draiget/scfa-re/blob/master/cmake/settings/tools.cmake).
   */
  [[nodiscard]] constexpr Uint16 RawScancodeFromMessage(
    const Uint16 messageScancode,
    const bool extended,
    const Uint16 mappedVirtualKeyScancode = 0
  ) noexcept
  {
    constexpr Uint16 pauseRawScancode = 0xe046;
    const Uint16 makeCode = messageScancode & 0x7fu;
    if (makeCode == 0) {
      return mappedVirtualKeyScancode == 0xe11d ? pauseRawScancode : mappedVirtualKeyScancode;
    }
    if (extended) {
      return static_cast<Uint16>(0xe000u | makeCode);
    }
    return makeCode == 0x45 ? pauseRawScancode : makeCode;
  }

  /**
   * @brief Replace the pending repeat for this thread at the next Windows message.
   */
  inline void RememberRepeatScancode(
    const Uint16 rawScancode
  ) noexcept
  {
    pendingRepeatScancode = rawScancode;
  }

  /**
   * @brief Preserve Windows' held-key status when SDL has reset its key state after focus loss.
   */
  inline bool SDLCALL MarkRepeat(
    void*,
    SDL_Event* const event
  ) noexcept
  {
    // SDL calls the filter on each producer. Its Win32 key-message path uses keyboard ID zero.
    if (
      event->type == SDL_EVENT_KEY_DOWN && pendingRepeatScancode != 0 && event->key.which == 0 &&
      event->key.raw == pendingRepeatScancode
    ) {
      pendingRepeatScancode = 0;
      event->key.repeat = true;
    }
    return true;
  }
} // namespace platform::window::sdl::windows_key_message_repeat
