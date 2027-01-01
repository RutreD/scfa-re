// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// platform/posix/NtfsUpcaseTable.inc, with which Linux, macOS and Android find a file whatever the case of its name,
// against the system that it is taken from.

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS

#include <cstddef>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <utility>

#include <Windows.h>

#include <gtest/gtest.h>

namespace
{
  /**
   * The capital letter by the letter.
   */
  using Capitals = std::map<unsigned, unsigned>;

  constexpr std::pair<unsigned, unsigned> kTable[] = {
#include "platform/posix/NtfsUpcaseTable.inc"
  };

  /**
   * What Windows says of each letter from U+0080 on: NTFS compares the names of files by it.
   */
  Capitals OfWindows()
  {
    using Upcase = WCHAR(NTAPI*)(WCHAR);
    const auto upcase =
      reinterpret_cast<Upcase>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "RtlUpcaseUnicodeChar"));
    Capitals capitals;
    for (unsigned letter = 0x80; upcase != nullptr && letter < 0x10000; ++letter) {
      if (const unsigned capital = upcase(static_cast<WCHAR>(letter)); capital != letter) {
        capitals.emplace(letter, capital);
      }
    }
    return capitals;
  }

  /**
   * A new Windows may know more letters. Then this writes the table that belongs into the file.
   */
  TEST(
    NtfsUpcase,
    TheTableIsThatOfWindows
  )
  {
    const Capitals windows = OfWindows();
    ASSERT_FALSE(windows.empty());
    if (windows == Capitals(std::begin(kTable), std::end(kTable))) {
      return;
    }
    const std::string path = testing::TempDir() + "NtfsUpcaseTable.inc";
    std::ofstream file(path);
    std::size_t written = 0;
    for (const auto& [letter, capital] : windows) {
      file << std::format("{{0x{:04X}u, 0x{:04X}u}},{}", letter, capital, ++written % 6 == 0 ? '\n' : ' ');
    }
    ADD_FAILURE() << "This Windows has " << windows.size() << " pairs, and the table " << std::size(kTable)
                  << ". Put the lines of " << path
                  << " in the place of those in src/platform/posix/NtfsUpcaseTable.inc";
  }
} // namespace

#endif
