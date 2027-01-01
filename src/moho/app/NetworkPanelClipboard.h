// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

#include "platform/PrivateClipboard.h"

namespace moho
{
  namespace network_diagnostics
  {
    /**
     * @brief The desktop writer provided by the Windows tray.
     */
    [[nodiscard]] bool WriteDesktopClipboard(void* owner, const std::string& text);
  } // namespace network_diagnostics

  /**
   * @brief Copy from the in-game network panel on the window thread. The tray has its own thread.
   */
  [[nodiscard]] inline bool NETDIAG_CopyText(
    void* const owner,
    const std::string& text
  )
  {
    return platform::window::WriteWindowClipboard(text.c_str(), [&] {
      return network_diagnostics::WriteDesktopClipboard(owner, text);
    });
  }
} // namespace moho
