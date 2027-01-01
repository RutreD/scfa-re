// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "LicenseLine.h"

#include <algorithm>
#include <format>
#include <optional>
#include <vector>

namespace scfa::gates::license
{
  namespace
  {
    constexpr std::size_t kHeadLines = 5;
    constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
  } // namespace

  bool Covers(
    std::string_view path
  )
  {
    return !path.starts_with("dependencies/") &&
      source::EndsWithOneOf(
        path, {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".inc", ".m", ".mm"}
      );
  }

  bool HasLine(
    std::string_view text
  )
  {
    if (text.starts_with(kByteOrderMark)) {
      text.remove_prefix(kByteOrderMark.size());
    }
    for (std::size_t line = 0; line < kHeadLines && !text.empty(); ++line) {
      const std::size_t end = text.find('\n');
      std::string_view own = text.substr(0, end);
      if (own.ends_with('\r')) {
        own.remove_suffix(1);
      }
      if (own == kLine) {
        return true;
      }
      text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return false;
  }

  source::Finds Check(
    System& system,
    const std::string& root,
    const std::string& file
  )
  {
    Words paths = file.empty() ? source::TrackedFiles(system, root, {}) : Words{file};
    std::erase_if(paths, [](const std::string& path) {
      return !Covers(path);
    });
    if (paths.empty() && file.empty()) {
      throw Failure("git tracks no C or C++ file");
    }
    std::vector<char> lacks(paths.size());
    system.ForEach(paths.size(), [&](const std::size_t at) {
      const std::optional<std::string> text = system.Load(root + '/' + paths[at]);
      if (!text) {
        throw Failure(std::format("{} cannot be read", paths[at]));
      }
      lacks[at] = HasLine(*text) ? 0 : 1;
    });
    source::Finds finds;
    for (std::size_t at = 0; at < paths.size(); ++at) {
      if (lacks[at] != 0) {
        finds.push_back({paths[at], 1, std::format("the license line is missing: {}", kLine)});
      }
    }
    return finds;
  }
} // namespace scfa::gates::license
