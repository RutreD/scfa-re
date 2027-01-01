// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/model/paths/Paths.h"

#include <algorithm>

namespace architecture_guard
{
  namespace
  {
    char SmallLetter(
      const char c
    )
    {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
  } // namespace

  std::string_view FolderOf(
    const std::string_view path
  )
  {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
  }

  std::string_view LastNameOf(
    const std::string_view path
  )
  {
    return path.substr(path.rfind('/') + 1);
  }

  bool LiesBelow(
    const std::string_view path,
    const std::string_view folder
  )
  {
    return folder.empty() || (path.size() > folder.size() && path.starts_with(folder) && path[folder.size()] == '/');
  }

  bool IsSameButForCase(
    const std::string_view one,
    const std::string_view other
  )
  {
    return std::ranges::equal(one, other, {}, SmallLetter, SmallLetter);
  }

  std::string InSmallLetters(
    const std::string_view name
  )
  {
    std::string small(name);
    std::ranges::transform(small, small.begin(), SmallLetter);
    return small;
  }

  std::string_view PathWithin(
    const std::string_view path,
    const std::string_view folder
  )
  {
    return folder.empty() ? path : path.substr(folder.size() + 1);
  }

  std::optional<std::string> JoinedPath(
    const std::string_view folder,
    const std::string_view path
  )
  {
    // Compilers for Windows take `\` for `/`.
    if (path.starts_with('/') || path.starts_with('\\') || path.contains(':')) {
      return std::nullopt;
    }
    std::string joined(folder);
    for (std::size_t at = 0; at <= path.size();) {
      const auto end = std::min(path.find_first_of("/\\", at), path.size());
      const auto step = path.substr(at, end - at);
      at = end + 1;
      if (step == "..") {
        if (joined.empty()) {
          return std::nullopt;
        }
        joined = FolderOf(joined);
      } else if (!step.empty() && step != ".") {
        joined += joined.empty() ? "" : "/";
        joined += step;
      }
    }
    return joined;
  }
} // namespace architecture_guard
