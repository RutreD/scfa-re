// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>

namespace scfa::editor
{
  /**
   * A path from UTF-8 text (std::filesystem::u8path, deprecated in C++20).
   */
  [[nodiscard]] inline std::filesystem::path PathFromUtf8(
    const std::string& text
  )
  {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
  }
} // namespace scfa::editor
