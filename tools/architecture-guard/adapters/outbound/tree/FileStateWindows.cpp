// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/tree/FileState.h"

#include <cstdint>
#include <cstring>
#include <format>
#include <windows.h>

namespace architecture_guard
{
  std::optional<FileMarks> MarksOf(
    const std::filesystem::path& file
  )
  {
    const HANDLE handle = CreateFileW(
      file.c_str(),
      FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr
    );
    if (handle == INVALID_HANDLE_VALUE) {
      return std::nullopt;
    }
    FILE_ID_INFO id{};
    FILE_BASIC_INFO times{};
    FILE_STANDARD_INFO size{};
    const bool known = GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) != 0 &&
      GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof(times)) != 0 &&
      GetFileInformationByHandleEx(handle, FileStandardInfo, &size, sizeof(size)) != 0;
    CloseHandle(handle);
    // Some network drives keep no time of change: then a content of the same length could be put in unseen.
    if (
      !known || size.Directory || (times.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
      times.ChangeTime.QuadPart == 0
    ) {
      return std::nullopt;
    }
    std::uint64_t place[2]{};
    static_assert(sizeof(place) == sizeof(id.FileId.Identifier));
    std::memcpy(place, id.FileId.Identifier, sizeof(place));
    // Windows counts from the year 1601, the clock from 1970.
    constexpr std::chrono::seconds kFrom1601To1970{11'644'473'600};
    return FileMarks{
      std::format("{}.{}.{}", id.VolumeSerialNumber, place[0], place[1]),
      size.EndOfFile.QuadPart,
      static_cast<std::uint64_t>(times.LastWriteTime.QuadPart),
      FileTime(FileTime::duration(times.ChangeTime.QuadPart) - kFrom1601To1970)
    };
  }
} // namespace architecture_guard
