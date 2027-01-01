// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform::RenameToFree on a move that replaces nothing (src/platform/NewFile.h).

#include "platform/NewFile.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

std::expected<bool, std::error_code> platform::RenameToFree(
  const std::filesystem::path& from,
  const std::filesystem::path& to
)
{
  if (::MoveFileExW(from.c_str(), to.c_str(), 0) != FALSE) {
    return true;
  }
  const DWORD why = ::GetLastError();
  if (why == ERROR_ALREADY_EXISTS || why == ERROR_FILE_EXISTS) {
    return false;
  }
  return std::unexpected(std::error_code(static_cast<int>(why), std::system_category()));
}
