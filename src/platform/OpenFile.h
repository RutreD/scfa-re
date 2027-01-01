// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#if SCFA_PLATFORM_WINDOWS
#include <cstring>
#include <cwchar>
#include <io.h>
#include <share.h>
#else
#include <sys/stat.h>
#endif

/**
 * Added in our engine implementation: a file is opened by its path, whatever letters the path has.
 * GUARDED(platform): fopen takes the name as text, and Windows reads that text in the code page of the system.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/files-and-paths.md#open-a-file
 * - **Differs:** a code page has the letters of a few languages; Linux, macOS and Android take the name as it is.
 * - **Right:** every path that the system has can be opened.
 * - **Use:** platform::OpenFile, OpenSharedFile and OpenScratchFile, with a std::filesystem::path.
 * - **Never:** fopen or fopen_s with path.string(), which throws for a letter that the code page lacks.
 * - **Test:** PlatformOpenFile.OpensANameWithLettersOfSeveralLanguages
 */
namespace platform
{
  /**
   * A path as UTF-8 text, for a message; path.string() would use the code page.
   */
  [[nodiscard]] inline std::string PathText(
    const std::filesystem::path& path
  )
  {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
  }

  /**
   * fopen of a path; nullptr when it can't be opened. On Windows nobody else writes the file meanwhile, and a
   * `shortLived` one stays off the disk while memory lasts.
   */
  [[nodiscard]] inline std::FILE* OpenFile(
    const std::filesystem::path& path,
    const char* const mode,
    const bool shortLived = false
  )
  {
#if SCFA_PLATFORM_WINDOWS
    std::wstring wide(mode, mode + std::strlen(mode));
    if (shortLived) {
      wide += L'T';
    }
    std::FILE* file = nullptr;
    return ::_wfopen_s(&file, path.c_str(), wide.c_str()) == 0 ? file : nullptr;
#else
    (void)shortLived;
    return std::fopen(path.c_str(), mode);
#endif
  }

  /**
   * The same for a file that one process reads while another still writes it: both open it with this.
   */
  [[nodiscard]] inline std::FILE* OpenSharedFile(
    const std::filesystem::path& path,
    const char* const mode
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return ::_wfsopen(path.c_str(), std::wstring(mode, mode + std::strlen(mode)).c_str(), _SH_DENYNO);
#else
    return std::fopen(path.c_str(), mode);
#endif
  }

  /**
   * A new file to write and read back that is gone when it is closed.
   */
  [[nodiscard]] inline std::FILE* OpenScratchFile(
    const std::filesystem::path& path,
    const bool shortLived = false
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return OpenFile(path, "w+bD", shortLived);
#else
    std::FILE* const file = OpenFile(path, "w+b", shortLived);
    if (file != nullptr) {
      std::error_code ignored;
      std::filesystem::remove(path, ignored); // the open file stays until its close
    }
    return file;
#endif
  }

  /**
   * The bytes from here to the end of an open file; nothing for a pipe or a console.
   */
  [[nodiscard]] inline std::optional<std::uint64_t> BytesLeft(
    std::FILE* const file
  )
  {
#if SCFA_PLATFORM_WINDOWS
    const std::int64_t at = ::_ftelli64(file);
    const std::int64_t size = ::_filelengthi64(::_fileno(file));
#else
    struct stat status{};
    const std::int64_t at = ::ftello(file);
    const std::int64_t size =
      ::fstat(::fileno(file), &status) == 0 && S_ISREG(status.st_mode) ? static_cast<std::int64_t>(status.st_size) : -1;
#endif
    if (at < 0 || size < 0) {
      return std::nullopt;
    }
    return size > at ? static_cast<std::uint64_t>(size - at) : 0u;
  }
} // namespace platform
