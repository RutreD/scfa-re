// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The reader of C++ texts that the tests use (tests/CppText.h).

#include <format>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "CppText.h"

namespace
{
  using Lines = std::vector<std::string>;

  /**
   * One line for each piece: its line, its kind, what it is, and a # for a line of the preprocessor.
   */
  Lines Read(
    const std::string_view code
  )
  {
    static constexpr std::string_view kinds = "NSTLCO";
    Lines pieces;
    cpp_text::Reader reader(code);
    while (const auto piece = reader.Next()) {
      const bool quoted = piece->kind == cpp_text::Kind::Text || piece->kind == cpp_text::Kind::Letter;
      pieces.push_back(
        std::format(
          "{}{}{} {}",
          piece->line,
          kinds.at(static_cast<std::size_t>(piece->kind)),
          piece->directive ? "#" : "",
          quoted ? piece->inside : piece->whole
        )
      );
    }
    return pieces;
  }

  TEST(
    CppText,
    CommentsAndTextsSideBySide
  )
  {
    EXPECT_EQ(Read(R"(/*"a"*/"b"/*c*/"d"//"e")"), (Lines{R"(1C /*"a"*/)", "1T b", "1C /*c*/", "1T d", R"(1C //"e")"}));
    EXPECT_EQ(
      Read(R"("// no" "/* no */" '"' '\'' "\"\\" x)"),
      (Lines{"1T // no", "1T /* no */", "1L \"", R"(1L \')", R"(1T \"\\)", "1N x"})
    );
  }

  TEST(
    CppText,
    RawTextsAndPrefixes
  )
  {
    EXPECT_EQ(
      Read("R\"(a\")\" u8R\"--(\n)\" )--\" L\"w\" u8\"x\" U'y' LR z"),
      (Lines{"1T a\"", "1T \n)\" ", "2T w", "2T x", "2L y", "2N LR", "2N z"})
    );
  }

  TEST(
    CppText,
    ALineGoesOnBehindABackslash
  )
  {
    for (const std::string_view end : {"\n", "\r\n"}) {
      std::string code = "// \"a\" \\@ \"b\"@\"c\\@d\"@#define X \"e\" \\@ f@g";
      for (std::size_t at = 0; (at = code.find('@', at)) != std::string::npos; at += end.size()) {
        code.replace(at, 1, end);
      }
      EXPECT_EQ(
        Read(code),
        (Lines{
          "1C // \"a\" \\" + std::string(end) + " \"b\"",
          "3T c\\" + std::string(end) + "d",
          "5S# #",
          "5N# define",
          "5N# X",
          "5T# e",
          "6N# f",
          "7N g"
        })
      );
    }
  }

  TEST(
    CppText,
    ANumberKeepsItsMarks
  )
  {
    EXPECT_EQ(Read("1'000'000 0xFF'u8 '1'"), (Lines{"1N 1'000'000", "1N 0xFF'u8", "1L 1"}));
    EXPECT_EQ(Read("#error don't\na"), (Lines{"1S# #", "1N# error", "1N# don", "1S# '", "1N# t", "2N a"}));
  }

  /**
   * What never ends is told with its first line. A text ends with its line, so the code behind it is read.
   */
  TEST(
    CppText,
    WhatNeverEndsIsTold
  )
  {
    EXPECT_EQ(Read("a\n\"b\nc"), (Lines{"1N a", "2O \"b", "3N c"}));
    EXPECT_EQ(Read("a\n/* b\nc"), (Lines{"1N a", "2O /* b\nc"}));
    EXPECT_EQ(Read("\n\nR\"x(a)\" b"), (Lines{"3O R\"x(a)\" b"}));
    EXPECT_EQ(Read("\"a\\"), (Lines{"1O \"a\\"}));
    EXPECT_EQ(Read(" \n"), Lines{});
  }
} // namespace
