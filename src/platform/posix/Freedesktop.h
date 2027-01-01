// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// What a Linux desktop asks of a program (freedesktop.org), for the game and for scfa-re-setup alike. Only the standard
// library, as setup has no window system and none of the engine.

#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <string>

namespace platform::posix
{
  /**
   * The game's application id: setup's menu entry is `<id>.desktop`, and the game's windows carry the id, by which a
   * desktop finds the entry of a window, and with it the window's icon and name.
   */
  inline constexpr char kDesktopAppId[] = "scfa-re";

  /**
   * The game's picture beside the program, as tools/release/linux/package.sh puts it there.
   */
  inline constexpr char kDesktopIcon[] = "scfa-re.png";

  /**
   * An XDG base directory: what `variable` holds, or `fallback` in the home folder; a relative path doesn't count.
   */
  [[nodiscard]] inline std::string XdgBaseDirectory(
    const std::string& home,
    const char* const variable,
    const char* const fallback
  )
  {
    const char* const value = std::getenv(variable);
    return value != nullptr && value[0] == '/' ? std::string(value) : home + fallback;
  }

  /**
   * The folder xdg-user-dirs names for `key` (XDG_DOCUMENTS_DIR, XDG_DESKTOP_DIR), read as `xdg-user-dir` reads it:
   * `user-dirs.dirs` holds shell lines KEY="$HOME/<path>" or KEY="/<path>", and the last one wins. `fallback` in the
   * home folder where nothing names one.
   */
  [[nodiscard]] inline std::string XdgUserDirectory(
    const std::string& home,
    const char* const key,
    const char* const fallback
  )
  {
    std::string found;
    const std::string prefix = std::string(key) + "=";
    std::ifstream file(XdgBaseDirectory(home, "XDG_CONFIG_HOME", "/.config") + "/user-dirs.dirs");
    for (std::string line; std::getline(file, line);) {
      const std::size_t start = line.find_first_not_of(" \t");
      if (start == std::string::npos || line.compare(start, prefix.size(), prefix) != 0) {
        continue;
      }
      std::string value = line.substr(start + prefix.size());
      while (!value.empty() && (value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) {
        value.pop_back();
      }
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
      }
      if (value.starts_with("$HOME") && (value.size() == 5 || value[5] == '/')) {
        found = home + value.substr(5);
      } else if (!value.empty() && value[0] == '/') {
        found = value;
      }
    }
    if (found.empty()) {
      found = XdgBaseDirectory(home, key, fallback);
    }
    while (found.size() > 1 && found.back() == '/') {
      found.pop_back();
    }
    return found;
  }
} // namespace platform::posix
