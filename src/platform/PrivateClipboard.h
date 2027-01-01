// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace platform::window
{
  // Main-thread window adapters. A test session can give all in-game windows a private
  // clipboard. An empty string is private too. Only nullptr and false mean use the desktop.

  /**
   * Borrow until the next write or end of the test session.
   */
  [[nodiscard]] const char* PrivateClipboardText() noexcept;
  [[nodiscard]] bool TryWritePrivateClipboard(const char* utf8Text);

  /**
   * The desktop adapter may have side effects. Only invoke it for an ordinary window copy.
   */
  [[nodiscard]] bool WriteWindowClipboard(
    const char* const utf8Text,
    const auto& writeDesktop
  )
  {
    return utf8Text && (TryWritePrivateClipboard(utf8Text) || writeDesktop());
  }
} // namespace platform::window
