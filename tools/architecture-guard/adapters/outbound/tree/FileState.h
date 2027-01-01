// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The state of a file without its content: which file it is, how long, and when it was written and changed.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace architecture_guard
{
  /**
   * The steps in which Windows counts. Other systems count finer ones, which are rounded down.
   */
  using FileTime = std::chrono::sys_time<std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>>;

  /**
   * The coarsest clock that a file system in use has, that of FAT, goes in steps of two seconds.
   */
  constexpr std::chrono::seconds kRest{2};

  /**
   * What the system tells of a plain file.
   */
  struct FileMarks
  {
    std::string place; ///< The disk and the number of the file on it.
    std::int64_t size;
    std::uint64_t written; ///< In steps of the system's clock. Anybody can put an old time back.
    FileTime changed;      ///< Of any change. POSIX has no call that sets it; Windows has one, and FAT keeps none.
  };

  /**
   * Nothing for what is no plain file, and where the system does not tell all of it.
   */
  std::optional<FileMarks> MarksOf(const std::filesystem::path& file);

  /**
   * Another text for each other content of a file. It is empty for a file that was changed less than `kRest` before
   * `now`: a second change within one step of the clock would not show.
   */
  std::string StateFrom(const FileMarks& marks, FileTime now);

  /**
   * The state of `file` as it is now, and empty when it has no marks.
   */
  std::string StateOfFile(const std::filesystem::path& file);
} // namespace architecture_guard
