// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform::FileLock on flock (src/platform/FileLock.h).

#include "platform/FileLock.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace platform
{
  std::optional<FileLock> FileLock::Take(
    const std::filesystem::path& file
  )
  {
    // Not inherited: a program this one starts must not keep the lock after it.
    const int handle = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (handle < 0) {
      return std::nullopt;
    }
    if (::flock(handle, LOCK_EX | LOCK_NB) != 0) {
      ::close(handle);
      return std::nullopt;
    }
    return FileLock(handle);
  }

  void FileLock::Release() noexcept
  {
    if (mHandle != kNone) {
      ::close(static_cast<int>(mHandle));
      mHandle = kNone;
    }
  }
} // namespace platform
