// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// One argument in a command line as CommandLineToArgvW reads it back (src/platform/CommandLineQuote.h). Windows checks
// every row against CommandLineToArgvW itself; Linux and macOS check that GetCommandLine keeps an argument with a space
// or a quote one word, as ctest starts the test with such arguments (cmake/ScfaPosix.cmake).

#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "platform/CommandLineQuote.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shellapi.h>
#else
#include "platform/posix/win32/Windows.h"
#endif

namespace
{
  struct Row
  {
    std::string_view argument;
    std::string_view quoted;
  };

  /**
   * Raw strings: each backslash and quote is as it stands in the command line.
   */
  constexpr Row kRows[] = {
    {"plain", "plain"},
    {"", R"("")"},
    {"two words", R"("two words")"},
    {"tab\there", "\"tab\there\""},
    {R"(a"b)", R"("a\"b")"},
    {R"(a\"b)", R"("a\\\"b")"},
    {R"(C:\dir\)", R"(C:\dir\)"},
    {R"(C:\my dir\)", R"("C:\my dir\\")"},
    {R"(\\server\share)", R"(\\server\share)"},
    {"/Users/me/Library/Application Support/scfa-re/init/bin/init_faf.lua",
     R"("/Users/me/Library/Application Support/scfa-re/init/bin/init_faf.lua")"},
  };

  std::string Quoted(
    const std::string_view argument
  )
  {
    std::string line;
    platform::AppendQuotedArgument(argument, [&line](const char c) {
      line += c;
    });
    return line;
  }
} // namespace

TEST(
  CommandLineQuote,
  QuotesOnlyWhatWouldNotComeBackAsOneWord
)
{
  for (const Row& row : kRows) {
    EXPECT_EQ(Quoted(row.argument), row.quoted) << "argument: [" << row.argument << "]";
  }
}

#if SCFA_PLATFORM_WINDOWS
TEST(
  CommandLineQuote,
  CommandLineToArgvReadsEveryArgumentBack
)
{
  for (const Row& row : kRows) {
    // The program comes first, as CommandLineToArgvW reads the first word by other rules.
    std::wstring line = L"game.exe ";
    platform::AppendQuotedArgument(std::string_view(row.argument), [&line](const char c) {
      line += static_cast<wchar_t>(static_cast<unsigned char>(c));
    });
    int count = 0;
    LPWSTR* const words = ::CommandLineToArgvW(line.c_str(), &count);
    ASSERT_NE(words, nullptr);
    ASSERT_EQ(count, 2) << "argument: [" << row.argument << "]";
    const std::wstring back = words[1];
    ::LocalFree(words);
    EXPECT_EQ(back, std::wstring(row.argument.begin(), row.argument.end())) << "argument: [" << row.argument << "]";
  }
}
#else
/**
 * ctest passes `two words` and `a"b` after the program (cmake/ScfaPosix.cmake); run alone, the test has nothing to
 * read.
 */
TEST(
  CommandLineQuote,
  GetCommandLineKeepsAnArgumentWithASpaceOneWord
)
{
  const std::string line = ::GetCommandLineA();
  if (line.find("two words") == std::string::npos) {
    GTEST_SKIP() << "started without the arguments ctest gives: " << line;
  }
  EXPECT_NE(line.find(R"( "two words" "a\"b")"), std::string::npos) << line;
  const std::wstring wide = ::GetCommandLineW();
  EXPECT_NE(wide.find(LR"( "two words" "a\"b")"), std::wstring::npos);
}
#endif
