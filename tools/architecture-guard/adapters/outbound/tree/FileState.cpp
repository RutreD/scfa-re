// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/tree/FileState.h"

#include <format>

namespace architecture_guard
{
  std::string StateFrom(
    const FileMarks& marks,
    const FileTime now
  )
  {
    if (marks.changed + kRest >= now) {
      return {};
    }
    return std::format("{}.{}.{}.{}", marks.place, marks.size, marks.written, marks.changed.time_since_epoch().count());
  }

  std::string StateOfFile(
    const std::filesystem::path& file
  )
  {
    const auto marks = MarksOf(file);
    const auto now = std::chrono::floor<FileTime::duration>(std::chrono::system_clock::now());
    return marks ? StateFrom(*marks, now) : std::string();
  }
} // namespace architecture_guard
