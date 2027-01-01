// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace platform::window::test::steps
{
  /**
   * Main thread. A null return means success, otherwise the result is the step failure.
   */
  [[nodiscard]] const char* ReadClipboard(std::string& text);
  [[nodiscard]] const char* SetPrivateClipboard(std::string text);
  void ClosePrivateClipboard() noexcept;
} // namespace platform::window::test::steps
