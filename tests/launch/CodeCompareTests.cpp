// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// tools/code-compare: machine code that only moved is the same, and any other change of it is found.
#include <string>

#include <gtest/gtest.h>

#include "../../tools/code-compare/Compare.h"

namespace
{
  using namespace scfa::codecompare;

  /**
   * A listing as LLVM 23's llvm-objdump writes it, of two functions; what a move changes and what it must not.
   */
  [[nodiscard]] std::string Listing(
    const std::string& address,
    const std::string& file,
    const std::string& number
  )
  {
    return "\nD:\\build\\a.obj:\tfile format coff-x86-64\n\nDisassembly of section .text:\n\n<?Tick@?A0x" + file +
      "@moho@@YAHXZ>:\n       \tmovl\t$" + number + ", %eax\n       \tjmp\t0x" + address + " <?Tick@?A0x" + file +
      "@moho@@YAHXZ+0x5>\n\t\tIMAGE_REL_AMD64_REL32\t?Helper@?A0x" + file +
      "@moho@@YAHXZ\n\nDisassembly of section .text$mn:\n\n<main>:\r\n       \tretq\r\n";
  }

  [[nodiscard]] Build One(
    const std::string& object,
    const std::string& listing
  )
  {
    Build build;
    Add(build, object, ReadListing(listing));
    return build;
  }

  TEST(
    CodeCompare,
    ReadsTheFunctionsOfAListing
  )
  {
    const Functions functions = ReadListing(Listing("4f", "1a2b", "0x1"));
    ASSERT_EQ(functions.size(), 2U);
    EXPECT_TRUE(functions.contains("?Tick@?A@moho@@YAHXZ"));
    EXPECT_TRUE(functions.contains("main"));
    EXPECT_EQ(functions, ReadListing(Listing("7ff", "9C9C", "0x1"))) << "another place, another file";
    EXPECT_NE(functions, ReadListing(Listing("4f", "1a2b", "0x2"))) << "another number";
    EXPECT_EQ(ReadListing("0000000000001130 <main>:\n\tretq\n"), ReadListing("main:\n retq")) << "other headings";
    EXPECT_TRUE(ReadListing("").empty());
  }

  TEST(
    CodeCompare,
    CodeThatOnlyMovedIsTheSame
  )
  {
    const Build before = One("a.obj", Listing("4f", "1a2b", "0x1"));
    EXPECT_EQ(Compare(before, before).same, 2U);

    const Verdict moved = Compare(before, One("b.obj", Listing("10", "77", "0x1")));
    EXPECT_TRUE(moved.Same());
    EXPECT_EQ(moved.moved, 2U);

    const Verdict renamed = Compare(One("a.obj", "main:\n retq\n"), One("a.obj", "start:\n retq\n"));
    EXPECT_TRUE(renamed.Same());
    EXPECT_EQ(renamed.renamed, 1U);
  }

  TEST(
    CodeCompare,
    OtherCodeIsFound
  )
  {
    const Build before = One("a.obj", Listing("4f", "1a2b", "0x1"));
    const Verdict changed = Compare(before, One("a.obj", Listing("4f", "1a2b", "0x2")));
    EXPECT_FALSE(changed.Same());
    EXPECT_EQ(changed.changed, std::vector<std::string>{"?Tick@?A@moho@@YAHXZ"});

    Build more = before;
    Add(more, "b.obj", ReadListing("extra:\n int3\n"));
    EXPECT_EQ(Compare(before, more).added, std::vector<std::string>{"extra"});
    EXPECT_EQ(Compare(more, before).gone, std::vector<std::string>{"extra"});

    // An inline function in two files, of which one has other code now.
    Build twice = One("a.obj", "inline:\n nop\n");
    Add(twice, "b.obj", ReadListing("inline:\n nop\n"));
    Build odd = One("a.obj", "inline:\n nop\n");
    Add(odd, "b.obj", ReadListing("inline:\n int3\n"));
    EXPECT_TRUE(Compare(twice, twice).Same());
    EXPECT_FALSE(Compare(twice, odd).Same());
  }
} // namespace
