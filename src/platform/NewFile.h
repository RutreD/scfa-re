// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a file that gets its name only once it is whole, and only a free one. Two that
// want the same name at once, also from two programs, both stay whole: the system decides who has it.

#include <expected>
#include <filesystem>
#include <system_error>
#include <utility>

#include "platform/PlatformDefines.h"

namespace platform
{
  /**
   * Gives `from` the name `to` on the same drive, unless something has that name.
   *
   * @return False when the name is taken. Then, and after an error, both are as they were.
   */
  [[nodiscard]] std::expected<bool, std::error_code>
  RenameToFree(const std::filesystem::path& from, const std::filesystem::path& to);

#if SCFA_PLATFORM_POSIX
  /**
   * RenameToFree on a file system without a step of its own for it: by a second name for the file.
   */
  [[nodiscard]] std::expected<bool, std::error_code>
  LinkToFree(const std::filesystem::path& from, const std::filesystem::path& to);

  /**
   * RenameToFree on a file system without links either: a look and a rename, with the folder locked for our
   * other programs. A file that something else makes between the two steps is replaced.
   */
  [[nodiscard]] std::expected<bool, std::error_code>
  LockToFree(const std::filesystem::path& from, const std::filesystem::path& to);
#endif

  /**
   * A file in the making, under a name of its own. It goes with this object unless Publish or Replace named it.
   */
  class NewFile
  {
  public:
    /**
     * An empty one in `folder`, which is there. One that a program left when it was ended goes after a day.
     */
    [[nodiscard]] static std::expected<NewFile, std::error_code> In(const std::filesystem::path& folder);

    NewFile(
      NewFile&& other
    ) noexcept
      : mPart(std::exchange(other.mPart, {}))
    {}
    NewFile(const NewFile&) = delete;
    NewFile& operator=(const NewFile&) = delete;
    NewFile& operator=(NewFile&&) = delete;
    ~NewFile();

    /**
     * Where its content goes. Close it before Publish or Replace.
     */
    [[nodiscard]] const std::filesystem::path& Part() const noexcept
    {
      return mPart;
    }

    /**
     * RenameToFree. After a taken name the same file can try the next one.
     */
    [[nodiscard]] std::expected<bool, std::error_code> Publish(const std::filesystem::path& name);

    /**
     * Gives it the name, in place of a file that has it.
     */
    [[nodiscard]] std::error_code Replace(const std::filesystem::path& name);

  private:
    explicit NewFile(
      std::filesystem::path part
    ) noexcept
      : mPart(std::move(part))
    {}

    std::filesystem::path mPart;
  };
} // namespace platform
