// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/declaration/DeclarationReader.h"
#include "core/facts/kinds/declaration-lines/DeclarationLineFact.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace architecture_guard;

namespace
{
  /**
   * Each line that the reader keeps, as `number text`.
   */
  std::vector<std::string> LinesIn(
    const std::string_view text
  )
  {
    constexpr FileId kFile{0};
    NamePool names;
    FactShelf facts;
    const DeclarationReader reader;
    reader.Lay(facts);
    reader.Read(text, kFile, names, facts);
    std::vector<std::string> lines;
    for (const auto& fact : facts.Of<DeclarationLineFact>(kFile)) {
      lines.push_back(std::to_string(fact.line) + " " + std::string(names.Spelled(fact.text)));
    }
    return lines;
  }
} // namespace

TEST(
  ArchitectureGuardDeclarationReader,
  KeepsEachLineThatSaysSomething
)
{
  const std::vector<std::string> expected{"2 module a", "5 layer  c"};
  EXPECT_EQ(LinesIn("# why\nmodule a # b\r\n\n  \nlayer  c"), expected);
}

TEST(
  ArchitectureGuardDeclarationReader,
  ReadsWhatAnEditorOfAnySystemWrites
)
{
  const std::vector<std::string> expected{"1 module a", "3 layer c"};
  for (const std::string_view mark : {"", "\xEF\xBB\xBF"}) {
    for (const std::string_view end : {"\n", "\r\n", "\r"}) {
      std::string text(mark);
      for (const std::string_view line : {"module a", "", "layer c"}) {
        text.append(line).append(end);
      }
      EXPECT_EQ(LinesIn(text), expected) << testing::PrintToString(text);
    }
  }
}

TEST(
  ArchitectureGuardDeclarationReader,
  ReadsDeclarationsAlone
)
{
  const DeclarationReader reader;
  EXPECT_TRUE(reader.Reads("a/architecture.module"));
  EXPECT_TRUE(reader.Reads("architecture.module"));
  EXPECT_FALSE(reader.Reads("a/other-architecture.module"));
}
