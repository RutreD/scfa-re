// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/model/declaration-text/DeclarationText.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"

#include <gtest/gtest.h>

using namespace architecture_guard;

TEST(
  ArchitectureGuardNames,
  ATextIsKeptOnceAndStaysWhereItIs
)
{
  NamePool names;
  const auto first = names.Keep("first");
  const auto* place = names.Spelled(first).data();
  for (int at = 0; at < 5000; ++at) {
    names.Keep(std::to_string(at));
  }
  EXPECT_EQ(names.Keep(std::string("first")), first);
  EXPECT_NE(names.Keep("First"), first);
  EXPECT_EQ(names.Spelled(first).data(), place);
  const NamePool moved = std::move(names);
  EXPECT_EQ(moved.Spelled(first), "first");
}

TEST(
  ArchitectureGuardPaths,
  StepsAreFollowedAndNeverLeaveTheRoot
)
{
  EXPECT_EQ(JoinedPath("a/b", "../c.h"), "a/c.h");
  EXPECT_EQ(JoinedPath("a/b", "..\\c.h"), "a/c.h");
  EXPECT_EQ(JoinedPath("a", ".//./c.h"), "a/c.h");
  EXPECT_EQ(JoinedPath("", "c.h"), "c.h");
  EXPECT_EQ(JoinedPath("a", ".."), "");
  EXPECT_EQ(JoinedPath("a", "../.."), std::nullopt);
  EXPECT_EQ(JoinedPath("a", "/c.h"), std::nullopt);
  EXPECT_EQ(JoinedPath("a", "C:/c.h"), std::nullopt);
}

TEST(
  ArchitectureGuardPaths,
  OnlyAWholeStepIsAFolder
)
{
  EXPECT_TRUE(LiesBelow("a/b", "a"));
  EXPECT_TRUE(LiesBelow("a", ""));
  EXPECT_FALSE(LiesBelow("ab/c", "a"));
  EXPECT_FALSE(LiesBelow("a", "a"));
  EXPECT_EQ(FolderOf("a"), "");
  EXPECT_EQ(FolderOf("a/b/c"), "a/b");
  EXPECT_EQ(LastNameOf("a/b"), "b");
  EXPECT_EQ(LastNameOf("b"), "b");
}

TEST(
  ArchitectureGuardDeclaration,
  LinesBelongToTheOwnerNamedLast
)
{
  const DeclarationLine lines[]{
    {"module m", 1}, {"file a b", 2}, {"layer x", 3}, {"duty two words", 4}, {"avoid c", 5}, {"part x/y", 6}, {"use", 7}
  };
  const auto declaration = DeclarationFrom("tools/m/architecture.module", lines);
  EXPECT_EQ(declaration.root, "tools/m");
  EXPECT_EQ(declaration.module, "m");
  ASSERT_EQ(declaration.layers.size(), 1u);
  EXPECT_EQ(declaration.layers[0].duty, "two words");
  ASSERT_EQ(declaration.parts.size(), 1u);
  EXPECT_EQ(declaration.parts[0].layer, 0u);
  ASSERT_EQ(declaration.entries.size(), 4u);
  EXPECT_EQ(declaration.entries[1].value, "b");
  EXPECT_EQ(declaration.entries[1].line, 2);
  EXPECT_EQ(declaration.entries[2].owner, Owner::Layer);
  EXPECT_EQ(declaration.entries[3].owner, Owner::Part);
  EXPECT_EQ(declaration.entries[3].value, "");
}

TEST(
  ArchitectureGuardDeclaration,
  ItsNameStandsInTheFirstLine
)
{
  const DeclarationLine lines[]{{"duty a", 1}, {"module m", 2}};
  EXPECT_EQ(DeclarationFrom("m/architecture.module", lines).module, "");
}

TEST(
  ArchitectureGuardDeclaration,
  ACommentEndsALine
)
{
  EXPECT_EQ(WithoutComment("  part x \t# why\r"), "part x");
  EXPECT_EQ(WithoutComment("# all"), "");
  EXPECT_EQ(WithoutComment(""), "");
}
