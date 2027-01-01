// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string_view>

namespace platform
{
  /**
   * @brief The folder where the program at `path` may write files beside itself on Linux, macOS and Android.
   *
   * On macOS the build puts the client into an app bundle of the program's name
   * (https://github.com/Draiget/scfa-re/blob/master/docs/playing/DISPLAY.md#game-mode-on-macos). Nobody looks for a
   * file in there, and a file more breaks an app's signature. So the folder is the one that holds the bundle.
   * @param path The program's full path, with links resolved.
   * @return The folder with the '/' at the end. Empty for a program inside any other app, such as the packaged one,
   *   whose folder is Applications, and when `path` names no folder.
   */
  [[nodiscard]] constexpr std::string_view ProgramFolder(
    const std::string_view path
  ) noexcept
  {
    constexpr std::string_view kInsideApp = ".app/Contents/MacOS/";
    const std::size_t slash = path.rfind('/');
    if (slash == std::string_view::npos) {
      return {};
    }
    std::string_view folder = path.substr(0, slash + 1);
    if (!folder.ends_with(kInsideApp)) {
      return folder;
    }
    folder.remove_suffix(kInsideApp.size()); // <folder>/<app's name>
    const std::string_view program = path.substr(slash + 1);
    if (!folder.ends_with(program)) {
      return {};
    }
    folder.remove_suffix(program.size());
    return folder.ends_with('/') ? folder : std::string_view{};
  }
} // namespace platform
