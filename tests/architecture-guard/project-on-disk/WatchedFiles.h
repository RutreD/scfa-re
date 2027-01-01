// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The only way in which these tests read a file of the project. Their workflow starts for the paths that it lists, so a
// test that read another file would go stale unseen: each reading fails for a file that the list does not name.
// https://github.com/Draiget/scfa-re/blob/master/.github/workflows/architecture-guard-tests.yml
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace architecture_guard
{
  inline const std::string kWorkflowOfTheTests = ".github/workflows/architecture-guard-tests.yml";

  /**
   * Whether the workflow with the text `workflow` starts when the file `path` changes, on master and in a pull request.
   * A pattern that this does not understand counts for nothing.
   */
  inline bool IsWatched(
    const std::string& workflow,
    const std::string_view path
  )
  {
    const std::string_view head = "\n    paths: &paths\n";
    const auto list = workflow.find(head);
    if (list == std::string::npos || !workflow.contains("\n  pull_request:\n    paths: *paths\n")) {
      return false;
    }
    bool isNamed = false;
    std::istringstream lines(workflow.substr(list + head.size()));
    const std::string_view item = "      - \"";
    for (std::string line; std::getline(lines, line) && line.starts_with(item);) {
      const auto pattern = line.substr(item.size(), line.find('"', item.size()) - item.size());
      if (pattern.starts_with('!')) {
        return false; // it takes files out again
      }
      const bool isFolder = pattern.ends_with("/**");
      isNamed = isNamed || pattern == path || (isFolder && path.starts_with(pattern.substr(0, pattern.size() - 2)));
    }
    return isNamed;
  }

  /**
   * The text of the file `path`, from the root of the project, with the line ends of every system made alike.
   */
  inline std::string TextOfWatched(
    const std::string& path
  )
  {
    const auto read = [](const std::string& from) {
      std::ifstream file(std::filesystem::path(ARCHITECTURE_GUARD_PROJECT) / from, std::ios::binary);
      std::string text{std::istreambuf_iterator<char>(file), {}};
      std::erase(text, '\r');
      return text;
    };
    static const auto workflow = read(kWorkflowOfTheTests);
    EXPECT_TRUE(IsWatched(workflow, path)) << "A change of " << path << " would not start " << kWorkflowOfTheTests;
    return read(path);
  }

  /**
   * The paths of the files in and below `folder`, all from the root of the project.
   */
  inline std::vector<std::string> WatchedFilesBelow(
    const std::string_view folder
  )
  {
    const std::filesystem::path root = ARCHITECTURE_GUARD_PROJECT;
    std::vector<std::string> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root / folder)) {
      if (entry.is_regular_file()) {
        files.push_back(entry.path().lexically_relative(root).generic_string());
      }
    }
    return files;
  }
} // namespace architecture_guard
