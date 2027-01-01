// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/inbound/command-line/CommandLine.h"

#include <gtest/gtest.h>

using namespace architecture_guard;

namespace
{
  std::optional<Command> Of(
    const std::vector<std::string_view>& words
  )
  {
    return CommandOf(words);
  }

  class AskedCheck final : public ProjectCheck
  {
  public:
    Outcome Check(
      const std::vector<std::string>& needed
    ) override
    {
      asked = needed;
      return outcome;
    }

    void Explain() override
    {
      explained = true;
    }

    Outcome outcome;
    std::vector<std::string> asked;
    bool explained = false;
  };
} // namespace

TEST(
  ArchitectureGuardCommandLine,
  TakesItsTwoCommands
)
{
  const auto check = Of({"check", "--project=a", "--needs=b", "--store=c=d", "--needs=e"});
  ASSERT_TRUE(check);
  EXPECT_FALSE(check->explain);
  EXPECT_EQ(check->project, "a");
  EXPECT_EQ(check->store, "c=d");
  EXPECT_EQ(check->needed, (std::vector<std::string>{"b", "e"}));
  const auto explain = Of({"explain"});
  ASSERT_TRUE(explain);
  EXPECT_TRUE(explain->explain);
}

TEST(
  ArchitectureGuardCommandLine,
  TakesNothingElse
)
{
  for (const std::vector<std::string_view>& words : std::vector<std::vector<std::string_view>>{
         {},
         {"check"},
         {"--project=a"},
         {"explain", "more"},
         {"check", "--project"},
         {"check", "--project="},
         {"check", "--project=a", "--project=b"},
         {"check", "--project=a", "--store=b", "--store=c"},
         {"check", "--project=a", "--needs"},
         {"check", "--project=a", "--need=b"},
         {"check", "--project=a", "b"},
       }) {
    EXPECT_FALSE(Of(words)) << testing::PrintToString(words);
  }
}

TEST(
  ArchitectureGuardCommandLine,
  AnswersWithADifferentStatusForEachResult
)
{
  AskedCheck check;
  Command command;
  command.needed = {"a"};
  EXPECT_EQ(Follow(command, check), 0);
  EXPECT_EQ(check.asked, command.needed);
  check.outcome.findings.push_back({});
  EXPECT_EQ(Follow(command, check), 1);
  check.outcome.hindrances.push_back({});
  EXPECT_EQ(Follow(command, check), 2);
  EXPECT_FALSE(check.explained);
  command.explain = true;
  EXPECT_EQ(Follow(command, check), 0);
  EXPECT_TRUE(check.explained);
}
