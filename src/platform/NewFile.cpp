// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the part of platform::NewFile that every system shares (src/platform/NewFile.h).

#include "platform/NewFile.h"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <string>

namespace
{
  /**
   * Short, so that the path of a file in the making is no longer than the name it gets.
   */
  constexpr std::string_view kPrefix = "scfa-";
  constexpr std::string_view kSuffix = ".part";

  /**
   * Removes the files that programs which were ended left in `folder`, once for each folder while this program runs.
   */
  void RemoveLeftOnes(
    const std::filesystem::path& folder
  )
  {
    static std::mutex lock;
    static std::set<std::filesystem::path> seen;
    if (const std::scoped_lock guard(lock); !seen.insert(folder).second) {
      return;
    }
    const auto before = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
    std::error_code error;
    for (std::filesystem::directory_iterator at(folder, error), end; !error && at != end; at.increment(error)) {
      const std::u8string name = at->path().filename().u8string();
      const std::string_view text(reinterpret_cast<const char*>(name.data()), name.size()); // UTF-8 as plain text
      if (text.starts_with(kPrefix) && text.ends_with(kSuffix)) {
        std::error_code gone; // by another program, which looks at the same moment
        const auto written = at->last_write_time(gone);
        if (!gone && written < before) {
          std::filesystem::remove(at->path(), gone);
        }
      }
    }
  }
} // namespace

std::expected<platform::NewFile, std::error_code> platform::NewFile::In(
  const std::filesystem::path& folder
)
{
  RemoveLeftOnes(folder);
  std::random_device random;
  while (true) {
    std::filesystem::path part = folder / std::format("{}{:08x}{}", kPrefix, std::uint32_t{random()}, kSuffix);
    errno = 0;
    if (std::ofstream(part, std::ios::binary | std::ios::noreplace)) {
      return NewFile(std::move(part));
    }
    const std::error_code why(errno != 0 ? errno : EIO, std::generic_category());
    if (why != std::errc::file_exists) {
      return std::unexpected(why);
    }
  }
}

platform::NewFile::~NewFile()
{
  if (!mPart.empty()) {
    std::error_code ignored;
    std::filesystem::remove(mPart, ignored);
  }
}

std::expected<bool, std::error_code> platform::NewFile::Publish(
  const std::filesystem::path& name
)
{
  const auto named = RenameToFree(mPart, name);
  if (named && *named) {
    mPart.clear();
  }
  return named;
}

std::error_code platform::NewFile::Replace(
  const std::filesystem::path& name
)
{
  std::error_code error;
  std::filesystem::rename(mPart, name, error);
  if (!error) {
    mPart.clear();
  }
  return error;
}
