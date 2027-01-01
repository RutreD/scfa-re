// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: one argument written into a command line the way CommandLineToArgvW reads it
// back. Windows uses it to start programs (platform/windows/ProcessWindows.cpp), and Linux and macOS to give
// GetCommandLine the process's arguments as one line (platform/posix/Win32Shim.cpp), so a path with a space stays
// one word there too.
#ifndef SCFA_PLATFORM_COMMANDLINEQUOTE_H
#define SCFA_PLATFORM_COMMANDLINEQUOTE_H

#include <cstddef>
#include <string_view>

namespace platform
{
  /**
   * Whether `argument` needs quotes to come back as one word: empty, or with a space, tab, line break or quote.
   */
  template <class Char>
  [[nodiscard]] constexpr bool ArgumentNeedsQuotes(
    const std::basic_string_view<Char> argument
  ) noexcept
  {
    if (argument.empty()) {
      return true;
    }
    for (const Char c : argument) {
      if (
        c == Char(' ') || c == Char('\t') || c == Char('\n') || c == Char('\r') || c == Char('\v') || c == Char('"')
      ) {
        return true;
      }
    }
    return false;
  }

  /**
   * Hands `argument` to `put` one character at a time, quoted when needed, with the backslashes before a quote doubled.
   * Uses no heap, so the command line can be made before the allocator is set up.
   */
  template <class Char, class Put>
  constexpr void AppendQuotedArgument(
    const std::basic_string_view<Char> argument,
    Put&& put
  )
  {
    if (!ArgumentNeedsQuotes(argument)) {
      for (const Char c : argument) {
        put(c);
      }
      return;
    }
    put(Char('"'));
    for (std::size_t i = 0;; ++i) {
      std::size_t backslashes = 0;
      while (i < argument.size() && argument[i] == Char('\\')) {
        ++i;
        ++backslashes;
      }
      if (i == argument.size()) {
        // Before the closing quote every backslash is doubled, so none of them escapes it.
        for (std::size_t n = 0; n < backslashes * 2; ++n) {
          put(Char('\\'));
        }
        break;
      }
      const std::size_t count = argument[i] == Char('"') ? backslashes * 2 + 1 : backslashes;
      for (std::size_t n = 0; n < count; ++n) {
        put(Char('\\'));
      }
      put(argument[i]);
    }
    put(Char('"'));
  }
} // namespace platform

#endif // SCFA_PLATFORM_COMMANDLINEQUOTE_H
