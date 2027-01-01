// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: which words of the command line are options, and a map folder's name without its
// version.

#include <gtest/gtest.h>

#include "moho/misc/CommandLineWords.h"

namespace
{
  TEST(
    CommandLineWords,
    AnOptionIsASlashAndOneWord
  )
  {
    EXPECT_TRUE(moho::IsOptionWord("/clan"));
    EXPECT_TRUE(moho::IsOptionWord("/ice-adapter"));
    EXPECT_TRUE(moho::IsOptionWord("/Allow_2"));
  }

  TEST(
    CommandLineWords,
    PathsNumbersAndTextAreValues
  )
  {
    for (const char* const value :
         {"", "/", "-1", "1500", "FAF", "/maps/x/x_scenario.lua", "/maps/x", "/a b", "c:/x"}) {
      EXPECT_FALSE(moho::IsOptionWord(value)) << value;
    }
  }

  TEST(
    CommandLineWords,
    TheVersionOfAMapFolderGoes
  )
  {
    EXPECT_EQ(moho::MapNameWithoutVersion("adaptive_x.v0012"), "adaptive_x");
    EXPECT_EQ(moho::MapNameWithoutVersion("scmp_007"), "scmp_007");
    EXPECT_EQ(moho::MapNameWithoutVersion("x.v12"), "x.v12");
    EXPECT_EQ(moho::MapNameWithoutVersion("x.v00a2"), "x.v00a2");
    EXPECT_EQ(moho::MapNameWithoutVersion(".v0012"), ".v0012");
    EXPECT_EQ(moho::MapNameWithoutVersion("a.v0001.v0002"), "a.v0001");
  }
} // namespace
