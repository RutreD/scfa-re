// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a mod of a LAN game says of itself (src/online/ModInfo.h, src/moho/app/LanModInfo.h): the reader that takes only
// plain assignments has to find in a mod_info.lua what the game's own Lua finds there.

#include <cstdint>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "moho/app/LanModInfo.h"

namespace
{
  using scfa::online::ReadModInfo;

  TEST(
    LuaLanMod,
    BothReadersFindTheSame
  )
  {
    const auto info = moho::ReadLanModInfo(
      "\xEF\xBB\xBF# a comment\nname = [[\nLong [[one]] ]] uid = 'x'\r\nversion = 1.5e+3 ui_only = 0 --[[ ui_only = "
      "nil ]]"
    );
    ASSERT_TRUE(info) << info.error();
    EXPECT_EQ(info->name, "Long [[one]] ");
    EXPECT_EQ(info->uid, "x");
    EXPECT_TRUE(info->uiOnly);
    EXPECT_FALSE(moho::ReadLanModInfo("uid = 'x' name = 'A' f()"));
  }

  /**
   * A second reader of a language is right only as far as it was compared with the first: scripts of plain assignments
   * with pieces put in anywhere. What it takes, the game's Lua has to read alike; what it refuses doesn't matter.
   */
  TEST(
    LuaLanMod,
    WhatIsTakenTheGameReadsAlike
  )
  {
    using namespace std::string_view_literals;
    constexpr std::string_view kNames[] = {"uid", "name", "ui_only", "x", "_", "x0"};
    constexpr std::string_view kValues[] = {
      "'a'",
      "\"b\"",
      "[[c]]",
      "[[\nd]]",
      "true",
      "false",
      "nil",
      "0",
      "1.5",
      ".5",
      "5.",
      "1e3",
      "-1",
      "{}",
      "{ 1 }",
      "{ uid = 'a' }",
      "{ ['uid'] = 'a'; }",
      "[[ [[ ]] ]]"
    };
    constexpr std::string_view kSpaces[] = {" ", "\n", "", "\t", "\r\n", ";", " ; ", "--\n", "#\n", "--[[ ]]", "\f"};
    constexpr std::string_view kPieces[] = {"0",         "0x",   "0x0",
                                            "x",         "e",    "E+",
                                            ".",         "..",   "-",
                                            "--",        "--[[", "[[",
                                            "]]",        "[",    "]",
                                            "{",         "}",    "'",
                                            "\"",        "\\",   "\\'",
                                            "\n",        "\r",   "=",
                                            "==",        ",",    ";",
                                            "#",         "!",    "~=",
                                            "<<",        "\0"sv, "\v",
                                            "\xB2",      "\xE9", "\xEF\xBB\xBF",
                                            "\xEF",      "uid",  "ui_only = true",
                                            "uid = 'z'", "and",  "end",
                                            "(",         ")",    "+"};
    std::mt19937 random(20261226);
    const auto one = [&random](const auto& of) {
      return of[random() % std::size(of)];
    };
    int taken = 0;
    int unlike = 0;
    std::string different; // the first few
    for (int i = 0; i < 20000; ++i) {
      std::string text = "uid = 'u' name = 'n' ";
      for (std::uint32_t lines = random() % 4; lines > 0; --lines) {
        for (const std::string_view part :
             {one(kNames), one(kSpaces), "="sv, one(kSpaces), one(kValues), one(kSpaces)}) {
          text += part;
        }
      }
      for (std::uint32_t pieces = random() % 3; pieces > 0; --pieces) {
        text.insert(random() % (text.size() + 1), one(kPieces));
      }
      if (ReadModInfo(text)) {
        ++taken;
        if (!moho::ReadLanModInfo(text) && ++unlike <= 10) {
          different += testing::PrintToString(text) + "\n";
        }
      }
    }
    EXPECT_EQ(different, "") << unlike << " scripts";
    EXPECT_GT(taken, 2000) << "most pieces make a script that is refused, but not nearly all";
  }
} // namespace
