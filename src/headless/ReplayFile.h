// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/908): headless plays the file that
// FAF's vault hands out, without a program that unpacks it first.

#include <expected>
#include <string>
#include <string_view>

namespace scfa::headless
{
  /**
   * Whether <path> names a .fafreplay, in any case of its letters.
   */
  [[nodiscard]] bool IsFafReplay(std::string_view path);

  /**
   * The game's own stream in the .fafreplay <path>, or why there is none.
   */
  [[nodiscard]] std::expected<std::string, std::string> UnpackFafReplay(const std::string& path);
} // namespace scfa::headless
