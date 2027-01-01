// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform::FileLock on a file opened without sharing (src/platform/FileLock.h).

#include "platform/FileLock.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace platform
{
  std::optional<FileLock> FileLock::Take(
    const std::filesystem::path& file
  )
  {
    const HANDLE handle = ::CreateFileW(
      file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (handle == INVALID_HANDLE_VALUE) {
      return std::nullopt;
    }
    return FileLock(reinterpret_cast<std::intptr_t>(handle));
  }

  void FileLock::Release() noexcept
  {
    if (mHandle != kNone) {
      ::CloseHandle(reinterpret_cast<HANDLE>(mHandle));
      mHandle = kNone;
    }
  }
} // namespace platform
