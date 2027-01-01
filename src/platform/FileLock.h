// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a file only one program holds at a time. The system lets it go when the program
// ends, a crash included, so it says whether the program that took it still runs.

#include <cstdint>
#include <filesystem>
#include <optional>

namespace platform
{
  class FileLock
  {
  public:
    /**
     * Takes the lock on `file`, made when missing; nothing while another program, or another FileLock, holds it.
     */
    [[nodiscard]] static std::optional<FileLock> Take(const std::filesystem::path& file);

    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

  private:
    static constexpr std::intptr_t kNone = -1;

    explicit FileLock(
      const std::intptr_t handle
    ) noexcept
      : mHandle(handle)
    {}
    void Release() noexcept;

    std::intptr_t mHandle = kNone;
  };

  inline FileLock::FileLock(
    FileLock&& other
  ) noexcept
    : mHandle(other.mHandle)
  {
    other.mHandle = kNone;
  }

  inline FileLock& FileLock::operator=(
    FileLock&& other
  ) noexcept
  {
    if (this != &other) {
      Release();
      mHandle = other.mHandle;
      other.mHandle = kNone;
    }
    return *this;
  }

  inline FileLock::~FileLock()
  {
    Release();
  }
} // namespace platform
