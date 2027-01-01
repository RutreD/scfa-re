// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/tree/FileState.h"

#include <format>
#include <sys/stat.h>

namespace architecture_guard
{
  namespace
  {
    // macOS has a name of its own for the two times. A template, because only there the missing one is no mistake.
    template <class Status>
    auto Written(
      const Status& status
    )
    {
      if constexpr (requires { status.st_mtimespec; }) {
        return status.st_mtimespec;
      } else {
        return status.st_mtim;
      }
    }

    template <class Status>
    auto Changed(
      const Status& status
    )
    {
      if constexpr (requires { status.st_ctimespec; }) {
        return status.st_ctimespec;
      } else {
        return status.st_ctim;
      }
    }
  } // namespace

  std::optional<FileMarks> MarksOf(
    const std::filesystem::path& file
  )
  {
    struct stat status{};
    if (lstat(file.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) {
      return std::nullopt;
    }
    const auto written = Written(status);
    const auto changed = Changed(status);
    constexpr std::uint64_t kNanosecondsOfASecond = 1'000'000'000;
    return FileMarks{
      std::format("{}.{}", status.st_dev, status.st_ino),
      status.st_size,
      static_cast<std::uint64_t>(written.tv_sec) * kNanosecondsOfASecond + static_cast<std::uint64_t>(written.tv_nsec),
      FileTime(std::chrono::seconds(changed.tv_sec)) +
        std::chrono::floor<FileTime::duration>(std::chrono::nanoseconds(changed.tv_nsec))
    };
  }
} // namespace architecture_guard
