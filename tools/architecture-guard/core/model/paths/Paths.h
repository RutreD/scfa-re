// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Arithmetic on paths as they are written: with `/`, from the root of the project. Nothing here looks at a disk.
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace architecture_guard
{
  /**
   * The folder of `path`, without the last `/`; empty for a file in the root.
   */
  std::string_view FolderOf(std::string_view path);

  /**
   * The part of `path` behind its last `/`.
   */
  std::string_view LastNameOf(std::string_view path);

  /**
   * Whether `path` lies below `folder`, at any depth. The empty folder is the root, and holds everything.
   */
  bool LiesBelow(std::string_view path, std::string_view folder);

  /**
   * Whether two names differ in nothing but large and small letters. Some systems take them for one file.
   */
  bool IsSameButForCase(std::string_view one, std::string_view other);

  /**
   * `name` with small letters for the large ones, the same for all names that IsSameButForCase takes for one.
   */
  std::string InSmallLetters(std::string_view name);

  /**
   * `path` without `folder` in front, for a path that lies below it.
   */
  std::string_view PathWithin(std::string_view path, std::string_view folder);

  /**
   * `folder` and `path` in one, without `.` and `..`. Nothing when it leaves the root or `path` begins at a disk.
   */
  std::optional<std::string> JoinedPath(std::string_view folder, std::string_view path);
} // namespace architecture_guard
