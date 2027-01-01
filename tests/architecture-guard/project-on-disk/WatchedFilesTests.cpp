// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "project-on-disk/WatchedFiles.h"

using namespace architecture_guard;

TEST(
  ArchitectureGuardWatch,
  AFileOutsideTheListOfTheWorkflowIsNotWatched
)
{
  const std::string push = "on:\n  push:\n    paths: &paths\n";
  const std::string page = "      - \"docs/guard/**\" # its pages\n";
  const std::string file = "      - \"Two.md\"\n";
  const std::string request = "  pull_request:\n    paths: *paths\n";
  EXPECT_TRUE(IsWatched(push + page + file + request, "docs/guard/One.md"));
  EXPECT_TRUE(IsWatched(push + page + file + request, "docs/guard/deeper/One.md"));
  EXPECT_TRUE(IsWatched(push + page + file + request, "Two.md"));

  EXPECT_FALSE(IsWatched(push + page + file + request, "docs/One.md")) << "a page moved out of the folder";
  EXPECT_FALSE(IsWatched(push + page + file + request, "docs/guardian/One.md"));
  EXPECT_FALSE(IsWatched(push + page + file + request, "docs/Two.md"));
  EXPECT_FALSE(IsWatched(push + file + request, "docs/guard/One.md")) << "the folder taken out of the list";
  EXPECT_FALSE(IsWatched(push + page + "      - \"!docs/guard/One.md\"\n" + request, "docs/guard/One.md"));
  EXPECT_FALSE(IsWatched(push + page, "docs/guard/One.md")) << "no pull request starts it";
  EXPECT_FALSE(IsWatched(push + page + "  pull_request:\n    paths: [\"Two.md\"]\n", "docs/guard/One.md"));
}

TEST(
  ArchitectureGuardWatch,
  TheWorkflowOfTheTestsIsWatchedItself
)
{
  EXPECT_FALSE(TextOfWatched(kWorkflowOfTheTests).empty());
}
