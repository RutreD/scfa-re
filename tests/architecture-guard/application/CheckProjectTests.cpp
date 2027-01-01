// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "project-in-memory/ProjectInMemory.h"

#include <gtest/gtest.h>

using namespace architecture_guard;

namespace
{
  using Lines = std::vector<std::string>;

  /**
   * Two parts, one of which uses the other, and nothing to refuse.
   */
  RunInMemory Pond()
  {
    RunInMemory run;
    run.tree.Write("README.md", "outside every module");
    run.tree.Write(
      "pond/architecture.module",
      "module pond\nduty   Holds fish.\n"
      "layer  water\nduty   Is wet.\npart   water/deep\nduty   Is dark.\npublic Deep.h\n"
      "layer  shore\nduty   Is dry.\npart   shore/reed\nduty   Is green.\nuse    water/deep\n"
    );
    run.tree.Write("pond/water/deep/Deep.h", "int Deep();\n");
    run.tree.Write("pond/shore/reed/Reed.cpp", "#include \"water/deep/Deep.h\"\n");
    return run;
  }

  std::vector<Hindrance> HindrancesOf(
    RunInMemory& run,
    const std::vector<std::string>& needed = {"pond"}
  )
  {
    const auto outcome = run.Check(needed);
    EXPECT_EQ(ResultOf(outcome), Result::NotJudged);
    return outcome.hindrances;
  }
} // namespace

TEST(
  ArchitectureGuardRun,
  AModuleThatKeepsItsDeclarationPasses
)
{
  auto run = Pond();
  const auto outcome = run.Check({"pond"});
  EXPECT_EQ(LinesOf(outcome), Lines{});
  EXPECT_EQ(ResultOf(outcome), Result::Passed);
  EXPECT_EQ(outcome.counts.listed, 4U);
  EXPECT_EQ(outcome.counts.read, 3U) << "the file outside every module is none of ours";
  EXPECT_EQ(run.report.told, 1);
}

TEST(
  ArchitectureGuardRun,
  OnlyWhatChangedIsReadAgain
)
{
  auto run = Pond();
  run.Check();
  EXPECT_EQ(run.store.writings, 1);

  run.Check();
  EXPECT_EQ(run.tree.read, Lines{}) << "nothing changed";
  EXPECT_EQ(run.store.writings, 1) << "and nothing new was to be kept";

  run.tree.Write("README.md", "changed");
  run.Check();
  EXPECT_EQ(run.tree.read, Lines{});

  run.tree.Write("pond/water/deep/Deep.h", "#include \"shore/reed/Reed.h\"\n");
  run.Check();
  EXPECT_EQ(run.tree.read, Lines{"pond/water/deep/Deep.h"});
}

TEST(
  ArchitectureGuardRun,
  ARunWithKeptFactsFindsWhatOneFromNothingFinds
)
{
  auto run = Pond();
  const auto same = [&](const std::string& after, const Lines& read) {
    const auto kept = run.Check();
    EXPECT_EQ(run.tree.read, read) << after;
    const auto anew = run.CheckAnew();
    EXPECT_EQ(LinesOf(kept), LinesOf(anew)) << after;
    EXPECT_EQ(ResultOf(kept), ResultOf(anew)) << after;
    EXPECT_EQ(kept.counts.judged, anew.counts.judged) << after;
    return LinesOf(kept);
  };
  auto& tree = run.tree;
  run.Check();

  tree.Write("pond/water/deep/New.cpp", "#include \"shore/reed/Reed.h\"\n");
  tree.Write("pond/shore/reed/Reed.h", "");
  EXPECT_EQ(
    same("new files", {"pond/shore/reed/Reed.h", "pond/water/deep/New.cpp"}),
    Lines{"pond/water/deep/New.cpp:1 forbidden-part water/deep > shore/reed"}
  );

  tree.Remove("pond/shore/reed/Reed.h");
  EXPECT_NE(same("a file removed", {}), Lines{}) << "the include that led to it has not changed, its answer has";

  tree.Remove("pond/water/deep/New.cpp");
  EXPECT_EQ(same("the other removed", {}), Lines{});

  tree.Remove("pond/shore/reed/Reed.cpp");
  tree.Write("pond/shore/sand/Reed.cpp", "#include \"water/deep/Deep.h\"\n");
  EXPECT_NE(same("a file moved to a folder that is no part", {"pond/shore/sand/Reed.cpp"}), Lines{});

  auto& declaration = tree.TextOf("pond/architecture.module");
  tree.Write("pond/architecture.module", declaration.replace(declaration.find("shore/reed"), 10, "shore/sand"));
  EXPECT_EQ(same("the declaration follows", {"pond/architecture.module"}), Lines{});

  tree.RemoveWithoutTelling("pond/shore/sand/Reed.cpp");
  EXPECT_NE(same("a file is gone that git still names", {}), Lines{}) << "nothing uses the permission any more";
}

TEST(
  ArchitectureGuardRun,
  AFileWrittenWhileItIsReadIsNotKept
)
{
  auto run = Pond();
  run.tree.whenRead = [&](const std::string& path) {
    if (path == "pond/water/deep/Deep.h") {
      run.tree.Write(path, "#include \"shore/reed/Reed.h\"\n");
    }
  };
  run.Check();
  EXPECT_FALSE(run.store.Holds("pond/water/deep/Deep.h"));
  EXPECT_TRUE(run.store.Holds("pond/shore/reed/Reed.cpp"));
}

TEST(
  ArchitectureGuardRun,
  AFileThatFitsAnIncludeOfOthersTooIsNamedBesideTheFirst
)
{
  // Which of the two a compiler takes depends on the order of its search paths, which nobody declares.
  RunInMemory run;
  auto& tree = run.tree;
  tree.Write(
    "clock/architecture.module",
    "module clock\nduty   Shows the time.\n"
    "layer  core\nduty   Computes.\npart   core/time\nduty   Adds times.\npublic Time.h\n"
    "layer  outer\nduty   Draws.\npart   outer/private/core/time\nduty   Is nobody else's.\n"
    "part   outer/face\nduty   Is seen.\nuse    core/time\n"
  );
  tree.Write("clock/core/time/Time.h", "");
  tree.Write("clock/outer/private/core/time/Zone.h", "");
  tree.Write("clock/outer/face/Angled.cpp", "#include <core/time/Time.h>\n");
  tree.Write("clock/outer/face/Quoted.cpp", "#include \"core/time/Time.h\"\n");
  EXPECT_EQ(LinesOf(run.Check()), Lines{});

  const std::string other = "clock/outer/private/core/time/Time.h";
  const Lines both{
    "clock/outer/face/Angled.cpp:1 unclear outer/face > core/time/Time.h",
    "clock/outer/face/Angled.cpp:1 unclear outer/face > outer/private/core/time/Time.h",
    "clock/outer/face/Quoted.cpp:1 unclear outer/face > core/time/Time.h",
    "clock/outer/face/Quoted.cpp:1 unclear outer/face > outer/private/core/time/Time.h"
  };
  tree.Write(other, "");
  EXPECT_EQ(LinesOf(run.Check()), both);
  EXPECT_EQ(tree.read, Lines{other}) << "the files that include it have not changed, their answer has";
  EXPECT_EQ(LinesOf(run.CheckAnew()), both);

  tree.Remove(other);
  EXPECT_EQ(LinesOf(run.Check()), Lines{});
  EXPECT_EQ(tree.read, Lines{});
}

TEST(
  ArchitectureGuardRun,
  AFileThatNoReaderKnowsIsJudgedByItsNameAlone
)
{
  auto run = Pond();
  auto& declaration = run.tree.TextOf("pond/architecture.module");
  run.tree.Write("pond/architecture.module", declaration.insert(declaration.find("layer"), "file   CMakeLists.txt\n"));
  run.tree.Write("pond/CMakeLists.txt", "add_library(pond)\n");
  const auto outcome = run.Check();
  EXPECT_EQ(LinesOf(outcome), Lines{});
  EXPECT_EQ(outcome.counts.looked, 4U);
  EXPECT_EQ(outcome.counts.read, 3U);
  EXPECT_FALSE(std::ranges::contains(run.tree.read, "pond/CMakeLists.txt"));
}

TEST(
  ArchitectureGuardRun,
  AFileThatCannotBeReadOutweighsARefusal
)
{
  auto run = Pond();
  run.tree.Write("pond/water/deep/New.cpp", "#include \"shore/reed/Reed.cpp\"\n");
  EXPECT_EQ(ResultOf(run.Check()), Result::Refused);
  run.tree.Write("pond/water/deep/Locked.cpp", "");
  run.tree.Lock("pond/water/deep/Locked.cpp");
  const auto outcome = run.Check();
  EXPECT_EQ(LinesOf(outcome), Lines{"pond/water/deep/New.cpp:1 forbidden-part water/deep > shore/reed"});
  EXPECT_EQ(outcome.hindrances, (std::vector<Hindrance>{{Obstacle::UnreadFile, "pond/water/deep/Locked.cpp"}}));
  EXPECT_EQ(ResultOf(outcome), Result::NotJudged);
}

TEST(
  ArchitectureGuardRun,
  NothingToJudgeIsNoPass
)
{
  RunInMemory empty;
  EXPECT_EQ(HindrancesOf(empty, {}), (std::vector<Hindrance>{{Obstacle::NoFiles, ""}}));

  auto none = Pond();
  none.tree.Remove("pond/architecture.module");
  EXPECT_EQ(HindrancesOf(none, {}), (std::vector<Hindrance>{{Obstacle::NoModule, ""}}));

  auto gone = Pond();
  gone.tree.RemoveWithoutTelling("pond/architecture.module");
  EXPECT_EQ(HindrancesOf(gone, {}), (std::vector<Hindrance>{{Obstacle::NoModule, ""}}));

  auto other = Pond();
  EXPECT_EQ(HindrancesOf(other, {"pond", "lake"}), (std::vector<Hindrance>{{Obstacle::NeededModule, "lake"}}));

  auto twice = Pond();
  twice.tree.Write("lake/architecture.module", twice.tree.TextOf("pond/architecture.module"));
  EXPECT_EQ(HindrancesOf(twice), (std::vector<Hindrance>{{Obstacle::SameModuleName, "pond"}}));

  auto unnamed = Pond();
  EXPECT_EQ(HindrancesOf(unnamed, {}), (std::vector<Hindrance>{{Obstacle::UnaskedModule, "pond"}}));
  unnamed.tree.Write("lake/architecture.module", "module lake\n");
  EXPECT_EQ(HindrancesOf(unnamed), (std::vector<Hindrance>{{Obstacle::UnaskedModule, "lake"}}));

  for (const std::string name : {"Architecture.module", "architecture.MODULE"}) {
    auto otherwise = Pond();
    otherwise.tree.Write("lake/" + name, "module lake\n");
    EXPECT_EQ(HindrancesOf(otherwise), (std::vector<Hindrance>{{Obstacle::MisspelledDeclaration, "lake/" + name}}));
    otherwise.tree.RemoveWithoutTelling("lake/" + name);
    EXPECT_TRUE(otherwise.Check().hindrances.empty()) << "a file that is gone";
  }

  auto noText = Pond();
  noText.tree.Write("pond/water/deep/Deep.h", std::string("int a;\0#include \"b.h\"", 21));
  EXPECT_EQ(HindrancesOf(noText), (std::vector<Hindrance>{{Obstacle::UnreadFile, "pond/water/deep/Deep.h"}}));
  EXPECT_FALSE(noText.store.Holds("pond/water/deep/Deep.h"));

  auto locked = Pond();
  locked.tree.Lock("pond/water/deep/Deep.h");
  EXPECT_EQ(HindrancesOf(locked), (std::vector<Hindrance>{{Obstacle::UnreadFile, "pond/water/deep/Deep.h"}}));
  EXPECT_FALSE(locked.store.Holds("pond/water/deep/Deep.h"));

  auto withoutRules = Pond();
  withoutRules.rules.clear();
  EXPECT_EQ(HindrancesOf(withoutRules), (std::vector<Hindrance>{{Obstacle::NoRule, ""}}));
}

TEST(
  ArchitectureGuardRun,
  ARuleWithoutItsProofEndsTheRunBeforeTheProject
)
{
  auto run = Pond();
  run.rules.back().samples = [] {
    return std::vector<Sample>{};
  };
  run.tree.Write("pond/water/deep/Deep.h", "#include \"shore/reed/Reed.cpp\"\n");
  const auto outcome = run.Check();
  EXPECT_EQ(ResultOf(outcome), Result::NotJudged);
  EXPECT_FALSE(outcome.unproven.empty());
  EXPECT_EQ(LinesOf(outcome), Lines{});
  EXPECT_EQ(run.tree.read, Lines{}) << "the run ends before the project is judged";
  EXPECT_EQ(run.report.told, 1);
}

TEST(
  ArchitectureGuardRun,
  ALinkIsNeitherReadNorKept
)
{
  auto run = Pond();
  run.tree.Link("pond/water/deep/Else.h");
  EXPECT_NE(LinesOf(run.Check()), Lines{});
  EXPECT_FALSE(std::ranges::contains(run.tree.read, "pond/water/deep/Else.h"));
  EXPECT_FALSE(run.store.Holds("pond/water/deep/Else.h"));
}
