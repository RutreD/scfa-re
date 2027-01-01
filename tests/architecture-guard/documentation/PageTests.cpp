// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Whether the pages of the checker say what it does.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/README.md
#include "adapters/outbound/report/TextReport.h"
#include "assembly/rules/AllRules.h"
#include "project-in-memory/ProjectInMemory.h"
#include "project-on-disk/WatchedFiles.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace architecture_guard;

namespace
{
  const std::string kPages = "docs/development/architecture-guard/";

  std::string Page(
    const std::string& name
  )
  {
    const auto text = TextOfWatched(kPages + name);
    EXPECT_FALSE(text.empty()) << name;
    return text;
  }

  /**
   * The text without the spaces before each line: a page and a source stand at different depths.
   */
  std::string WithoutIndent(
    const std::string& text
  )
  {
    std::istringstream lines(text);
    std::string all = "\n";
    for (std::string line; std::getline(lines, line);) {
      line.erase(0, std::min(line.find_first_not_of(' '), line.size()));
      all += line + "\n";
    }
    return all;
  }

  /**
   * What stands between the line that ends in "```" and `language`, and the next such mark.
   */
  std::vector<std::string> Blocks(
    const std::string& page,
    const std::string_view language
  )
  {
    std::vector<std::string> blocks;
    const auto text = WithoutIndent(page);
    const auto open = "\n```" + std::string(language) + "\n";
    for (auto at = text.find(open); at != std::string::npos; at = text.find(open, at)) {
      at += open.size();
      const auto end = text.find("\n```\n", at);
      blocks.push_back("\n" + text.substr(at, end - at) + "\n");
      at = end;
    }
    return blocks;
  }

  /**
   * What stands in the line between one "`" and the next.
   */
  std::vector<std::string> Quoted(
    const std::string& line
  )
  {
    std::vector<std::string> quoted;
    std::istringstream parts(line);
    for (std::string each; std::getline(parts, each, '`') && std::getline(parts, each, '`');) {
      quoted.push_back(each);
    }
    return quoted;
  }

  void ExpectItKeepsToItsDeclaration(
    RunInMemory& run,
    const std::string& module
  )
  {
    const auto outcome = run.CheckAnew({module});
    EXPECT_EQ(LinesOf(outcome), std::vector<std::string>{});
    EXPECT_EQ(ResultOf(outcome), Result::Passed);
  }
} // namespace

TEST(
  ArchitectureGuardPages,
  TellEachRuleAndWord
)
{
  std::ostringstream said;
  TextReport(said).Explain(AllRules());
  const auto page = Page("RULES.md");
  EXPECT_EQ(page.substr(page.find("## Words")), said.str())
    << "Write the page anew: cmake -P tools/architecture-guard/Check.cmake page";
}

TEST(
  ArchitectureGuardPages,
  ShowMembersThatAreTested
)
{
  std::string tested;
  for (const auto* folder : {"tests/architecture-guard/growth", "tests/architecture-guard/project-in-memory"}) {
    for (const auto& path : WatchedFilesBelow(folder)) {
      if (path.ends_with(".h")) {
        tested += WithoutIndent(TextOfWatched(path));
      }
    }
  }
  const auto blocks = Blocks(Page("GROWTH.md"), "cpp");
  EXPECT_EQ(blocks.size(), 6U);
  for (const auto& block : blocks) {
    EXPECT_TRUE(tested.contains(block)) << "No tested member is written like this:" << block;
  }
}

TEST(
  ArchitectureGuardPages,
  ShowAModuleThatKeepsToItsDeclaration
)
{
  std::string declaration;
  std::vector<std::string> files;
  for (const auto& block : Blocks(Page("README.md"), "text")) {
    if (block.contains("\nmodule clock\n")) {
      declaration = block;
    } else if (block.starts_with("\ntools/clock/")) {
      std::istringstream lines(block);
      for (std::string line; std::getline(lines, line);) {
        files.push_back(line);
      }
    }
  }
  ASSERT_EQ(files.size(), 6U); // the first is the empty line before the block
  RunInMemory run;
  const std::string time = "#include \"core/time/Time.h\"\n";
  run.tree.Write("tools/clock/architecture.module", declaration);
  run.tree.Write("tools/clock/core/time/Time.h", "#include <cstdint>\n");
  run.tree.Write("tools/clock/core/time/Time.cpp", time);
  run.tree.Write("tools/clock/ports/Screen.h", time);
  run.tree.Write(
    "tools/clock/adapters/console/ConsoleScreen.h", time + "#include \"ports/Screen.h\"\n#include <iostream>\n"
  );
  auto names = run.tree.Names();
  std::ranges::sort(files);
  EXPECT_EQ(names, std::vector<std::string>(files.begin() + 1, files.end()));
  ExpectItKeepsToItsDeclaration(run, "clock");
}

TEST(
  ArchitectureGuardPages,
  ShowAModuleOfTheGameThatKeepsToItsDeclaration
)
{
  // All files of the example. The table is compared with them, for the module would pass without some of them too.
  const std::vector<std::string> files{
    "architecture.module",
    "core/records/MotionBatch.h",
    "core/packing/PackMotion.h",
    "core/packing/PackMotion.cpp",
    "ports/upload/MotionUpload.h",
    "application/upload/UploadMotion.h",
    "application/upload/UploadMotion.cpp",
    "adapters/vulkan/VulkanMotionUpload.h",
    "adapters/vulkan/VulkanMotionUpload.cpp",
    "assembly/renderer/RendererMotionUpload.cpp"
  };
  std::vector<std::string> shown;
  const auto page = Page("EXAMPLE.md");
  const std::string root = "src/moho/render/motion-upload/";
  RunInMemory run;
  for (const auto& block : Blocks(page, "text")) {
    if (block.contains("\nmodule motion-upload\n")) {
      run.tree.Write(root + "architecture.module", block);
    }
  }
  // The table below the name of the root has a row for each file: its path, then its includes.
  std::istringstream lines(page.substr(std::min(page.find("`" + root + "`"), page.size())));
  for (std::string line; std::getline(lines, line) && !line.starts_with("```");) {
    const auto quoted = Quoted(line);
    if (!line.starts_with("| `")) {
      continue;
    }
    shown.push_back(quoted.front());
    if (quoted.size() < 2) { // the declaration includes nothing
      continue;
    }
    std::string text;
    for (std::size_t at = 1; at < quoted.size(); ++at) {
      text += "#include " + quoted[at] + "\n";
    }
    run.tree.Write(root + quoted.front(), text);
  }
  EXPECT_EQ(shown, files);
  EXPECT_EQ(run.tree.Names().size(), files.size());
  ExpectItKeepsToItsDeclaration(run, "motion-upload");
}

TEST(
  ArchitectureGuardPages,
  CallTheGuideByItsTitle
)
{
  const auto guide = Page("README.md");
  ASSERT_TRUE(guide.starts_with("# "));
  const auto title = "[" + guide.substr(2, guide.find('\n') - 2) + "](README.md)";
  std::size_t links = 0;
  for (const auto& path : WatchedFilesBelow(kPages)) {
    if (!path.ends_with(".md")) {
      continue;
    }
    const auto page = Page(path.substr(kPages.size()));
    for (auto at = page.find("](README.md)"); at != std::string::npos;
         at = page.find("](README.md)", at + 1), ++links) {
      const auto label = page.rfind('[', at);
      EXPECT_TRUE(label != std::string::npos && page.substr(label).starts_with(title)) << path << " calls it otherwise";
    }
  }
  EXPECT_GT(links, 0U);
}
