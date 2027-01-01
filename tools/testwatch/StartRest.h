// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * Starts the program that stands on the own command line, for scfa_test_watch and scfa_test_end on Windows.
 */
#pragma once

#include <cstdio>
#include <string>

#include <windows.h>

namespace scfa::testwatch
{
  /**
   * Starts what follows the first `skipped` words, with the own input and output.
   */
  inline bool StartRest(
    const int skipped,
    const char* const own,
    PROCESS_INFORMATION& child
  )
  {
    // The rest of the own command line as it came: quoting it again would change it.
    const wchar_t* rest = GetCommandLineW();
    for (int word = 0; word < skipped; ++word) {
      for (bool quoted = false; *rest != 0 && (quoted || (*rest != L' ' && *rest != L'\t')); ++rest) {
        quoted ^= *rest == L'"';
      }
      while (*rest == L' ' || *rest == L'\t') {
        ++rest;
      }
    }
    std::wstring command = rest;
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &child)) {
      std::fprintf(stderr, "%s: the program does not start (error %lu)\n", own, GetLastError());
      return false;
    }
    CloseHandle(child.hThread);
    (void)SetConsoleCtrlHandler(nullptr, TRUE); // Ctrl+C is for ctest, which ends its tests
    return true;
  }
} // namespace scfa::testwatch
