// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher, issue #522; shared with scfa-re-setup since issue #648):
// paths as UTF-8 text. Text in the engine, in Lua, in JSON and in platform::process is UTF-8, while std::filesystem
// reads a char string in the system's code page on Windows, and throws for a name that has none there; so paths
// become text, and text a path, only here.

#include <filesystem>
#include <string>
#include <string_view>

namespace moho
{
  /**
   * A path from UTF-8 text; bytes that aren't UTF-8 don't throw.
   */
  [[nodiscard]] std::filesystem::path PathFromUtf8(std::string_view text);
  /**
   * A path as UTF-8 text; a name no text has doesn't throw.
   */
  [[nodiscard]] std::string PathToUtf8(const std::filesystem::path& path);
  /**
   * A path an environment variable holds; empty when it isn't set.
   */
  [[nodiscard]] std::filesystem::path PathFromEnv(const char* name);
} // namespace moho
