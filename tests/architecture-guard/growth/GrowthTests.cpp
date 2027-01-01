// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Whether the checker grows in each direction without a change of what is there: each test adds one member from the
// folders beside this file, and the last one adds them in every combination.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md
#include "adapters/outbound/report/TextReport.h"
#include "adapters/outbound/store/FlatBuffersStore.h"
#include "adapters/outbound/tree/DiskTree.h"
#include "growth/kind-of-check/StepWork.h"
#include "growth/report/RowReport.h"
#include "growth/rule/IncludeIsNotRepeated.h"
#include "growth/source-of-files/ChangedTree.h"
#include "growth/way-to-start/Requests.h"
#include "itself/OwnTree.h"
#include "project-in-memory/BytesInMemory.h"
#include "project-in-memory/ProjectInMemory.h"
#include "temporary-folder/TemporaryFolder.h"

#include <gtest/gtest.h>

#include <array>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace architecture_guard;
using namespace architecture_guard::growth;

namespace
{
  using Lines = std::vector<std::string>;

  constexpr std::string_view kClock =
    "module clock\nduty Tells the time.\n"
    "layer inner\nduty Computes.\npart inner/time\nduty Adds and compares times.\npublic Time.h\n"
    "layer outer\nduty Shows.\npart outer/face\nduty Draws the hands.\nuse inner/time\n";
  const std::string kTime = "clock/inner/time/Time.h";
  const std::string kFace = "clock/outer/face/Face.cpp";

  /**
   * A small module that keeps to its declaration, in a project that has nothing of ours.
   */
  void WriteClock(
    TreeInMemory& tree,
    const std::string& declaredToo = {}
  )
  {
    tree.Write("clock/architecture.module", std::string(kClock) + declaredToo);
    tree.Write(kTime, "#pragma once\nint Time();\n");
    tree.Write(kFace, "#include \"inner/time/Time.h\"\n");
  }
} // namespace

TEST(
  ArchitectureGuardGrowth,
  TakesARule
)
{
  RunInMemory run;
  WriteClock(run.tree);
  run.tree.Write(kFace, "#include \"inner/time/Time.h\"\n#include \"inner/time/Time.h\"\n");
  EXPECT_EQ(ResultOf(run.CheckAnew()), Result::Passed);
  run.rules.push_back(IncludeIsNotRepeated());
  EXPECT_EQ(LinesOf(run.CheckAnew()), Lines{kFace + ":2 included-again " + kFace + " > inner/time/Time.h"});
}

TEST(
  ArchitectureGuardGrowth,
  TakesAKindOfCheckWithItsLanguageFactsAndWord
)
{
  const CountsReader counts;
  RunInMemory run;
  WriteClock(run.tree, "within 16\n");
  run.tree.Write("clock/outer/face/steps.counts", "erase 3\ndraw 17\n");
  // Without the members nobody reads the word or the file, and that is told, never passed over.
  EXPECT_EQ(
    LinesOf(run.CheckAnew()),
    (Lines{
      "clock/architecture.module:13 unknown-word clock > within",
      "clock/outer/face/steps.counts:1 unread-language outer/face/steps.counts > outer/face"
    })
  );
  run.rules.push_back(StepStaysInItsCount());
  run.readers.push_back(&counts);
  const Lines costly{"clock/outer/face/steps.counts:2 too-much-work draw > outer/face"};
  EXPECT_EQ(LinesOf(run.Check()), costly);
  EXPECT_EQ(LinesOf(run.Check()), costly);
  EXPECT_EQ(run.tree.read, Lines{}) << "the store keeps the new kind of facts too";
}

namespace
{
  /**
   * Reads the counts of steps in the comments of code, `//draw 17`, which the program's own reader reads too.
   */
  class CountsInCode final : public LanguageReader
  {
  public:
    bool Reads(
      const std::string_view path
    ) const override
    {
      return path.ends_with(".cpp");
    }

    void Lay(
      FactShelf& facts
    ) const override
    {
      counts_.Lay(facts);
    }

    void Read(
      const std::string_view text,
      const FileId file,
      NamePool& names,
      FactShelf& facts
    ) const override
    {
      counts_.Read(text, file, names, facts);
    }

  private:
    CountsReader counts_;
  };
} // namespace

TEST(
  ArchitectureGuardGrowth,
  TakesASecondReaderOfALanguage
)
{
  const CountsInCode counts;
  RunInMemory run;
  WriteClock(run.tree, "within 16\n");
  run.tree.Write(kFace, "#include \"inner/time/Time.h\"\n#include <vector>\n//draw 17\n");
  run.rules.push_back(StepStaysInItsCount());
  const Lines both{kFace + ":2 undeclared-header outer/face > vector", kFace + ":3 too-much-work //draw > outer/face"};
  // Whichever is asked first: each of them reads the file, and the facts of both are kept.
  for (const auto place : {run.readers.begin(), run.readers.end()}) {
    auto asked = run;
    asked.readers.insert(asked.readers.begin() + (place - run.readers.begin()), &counts);
    EXPECT_EQ(LinesOf(asked.Check()), both);
    EXPECT_EQ(LinesOf(asked.Check()), both);
    EXPECT_EQ(asked.tree.read, Lines{});
  }
}

TEST(
  ArchitectureGuardGrowth,
  TakesASecondModuleByItsDeclarationAndItsName
)
{
  auto run = OwnTree();
  constexpr std::array<std::string_view, 4> kParts{"base", "tools/left", "tools/right", "top"};
  run.tree.Write(
    "clock/architecture.module",
    "module clock\nduty Tells the time.\n"
    "layer base\nduty Computes.\npart base\nduty Adds.\npublic Face.h\n"
    "layer tools\nparts apart\nduty Helps.\n"
    "part tools/left\nduty One.\npublic Face.h\nuse base\npart tools/right\nduty Another.\npublic Face.h\nuse base\n"
    "layer top\nduty Shows.\npart top\nduty Draws.\nuse tools/left tools/right base\n"
  );
  const std::set<std::pair<std::string_view, std::string_view>> permitted{
    {"tools/left", "base"}, {"tools/right", "base"}, {"top", "tools/left"}, {"top", "tools/right"}, {"top", "base"}
  };
  std::set<std::string> forbidden;
  for (const auto from : kParts) {
    std::string text;
    int line = 0;
    for (const auto to : kParts) {
      if (from == to) {
        continue;
      }
      ++line;
      text += "#include \"" + std::string(to) + "/Face.h\"\n";
      if (!permitted.contains({from, to})) {
        forbidden.insert("clock/" + std::string(from) + "/Use.cpp:" + std::to_string(line));
      }
    }
    run.tree.Write("clock/" + std::string(from) + "/Use.cpp", text);
    run.tree.Write("clock/" + std::string(from) + "/Face.h", "#pragma once\n");
  }
  // The names that a run asks for stand in Check.cmake, so that a module that vanishes is missed: a new one is added
  // there too, and a run that does not ask for it says so.
  const auto unasked = run.CheckAnew({"architecture-guard"});
  ASSERT_EQ(unasked.hindrances.size(), 1U);
  EXPECT_EQ(unasked.hindrances[0].at, "clock");

  std::set<std::string> refused;
  const auto outcome = run.CheckAnew({"architecture-guard", "clock"});
  EXPECT_TRUE(outcome.hindrances.empty());
  EXPECT_EQ(outcome.counts.modules, 2U);
  for (const auto& finding : outcome.findings) {
    refused.insert(finding.file + ":" + std::to_string(finding.line));
  }
  EXPECT_EQ(refused, forbidden);
}

TEST(
  ArchitectureGuardGrowth,
  TakesAnotherProject
)
{
  // A folder of its own with its own rules and readers: nothing of this project is asked for.
  const TemporaryFolder folder;
  folder.Write("clock/architecture.module", kClock);
  folder.Write(kTime, "#pragma once\n#include \"outer/face/Face.cpp\"\n");
  folder.Write(kFace, "#include \"inner/time/Time.h\"\n");
  DiskTree tree(folder.Path(), {"clock/architecture.module", kTime, kFace});
  std::ostringstream said;
  TextReport report(said);
  const auto outcome = CheckProject({AllRules(), AllReaders(), &tree, nullptr, &report}).Check({"clock"});
  EXPECT_EQ(LinesOf(outcome), Lines{kTime + ":2 forbidden-part inner/time > outer/face"});
}

TEST(
  ArchitectureGuardGrowth,
  TakesAnotherSourceOfFiles
)
{
  RunInMemory run;
  WriteClock(run.tree);
  EXPECT_EQ(ResultOf(run.Check()), Result::Passed);
  run.tree.read.clear();
  ChangedTree changed(run.tree, {{kTime, "#include \"outer/face/Face.cpp\"\n"}});
  CheckProject check({run.rules, run.readers, &changed, &run.store, &run.report});
  EXPECT_EQ(LinesOf(check.Check({"clock"})), Lines{kTime + ":1 forbidden-part inner/time > outer/face"});
  EXPECT_EQ(run.tree.read, Lines{}) << "only the change is read, and that is not on the disk";
  ChangedTree without(run.tree, {{"clock/architecture.module", std::nullopt}});
  EXPECT_EQ(
    ResultOf(CheckProject({run.rules, run.readers, &without, nullptr, &run.report}).Check({})), Result::NotJudged
  );
}

TEST(
  ArchitectureGuardGrowth,
  TakesAnotherOutput
)
{
  RunInMemory run;
  WriteClock(run.tree);
  run.tree.Write(kTime, "#include \"outer/face/Face.cpp\"\n");
  std::ostringstream said;
  RowReport report(said);
  CheckProject({run.rules, run.readers, &run.tree, nullptr, &report}).Check({"clock"});
  EXPECT_EQ(said.str(), kTime + "\t1\tinclude-follows-its-direction\tforbidden-part\tinner/time\touter/face\njudged\n");
}

TEST(
  ArchitectureGuardGrowth,
  TakesAnotherWayToStart
)
{
  RunInMemory run;
  WriteClock(run.tree);
  CheckProject check({run.rules, run.readers, &run.tree, &run.store, &run.report});
  std::istringstream requests("check\nexplain\nchek\ncheck\n");
  EXPECT_EQ(
    FollowRequests(requests, check, {"clock"}), (std::vector{Result::Passed, Result::NotJudged, Result::Passed})
  );
  EXPECT_EQ(run.report.told, 2);
  EXPECT_EQ(run.report.explained, 1);
}

TEST(
  ArchitectureGuardGrowth,
  TakesEveryCombinationAtOnce
)
{
  const CountsReader counts;
  enum
  {
    NewRule = 1,
    NewKindOfCheck = 2,
    NewSource = 4,
    NewOutput = 8,
    NewStart = 16,
    StoreInFlatBuffers = 32,
    All = 64
  };
  for (int members = 0; members < All; ++members) {
    SCOPED_TRACE(members);
    const auto has = [&](const int member) {
      return (members & member) != 0;
    };
    RunInMemory run;
    std::set<std::string> expected{"forbidden-part"};
    WriteClock(run.tree, has(NewKindOfCheck) ? "within 16\n" : "");
    const std::string twice = "#include \"inner/time/Time.h\"\n#include \"inner/time/Time.h\"\n";
    const std::string outwards = "#pragma once\n#include \"outer/face/Face.cpp\"\n";
    run.tree.Write(kFace, twice);
    if (has(NewRule)) {
      run.rules.push_back(IncludeIsNotRepeated());
      expected.insert("included-again");
    }
    if (has(NewKindOfCheck)) {
      run.rules.push_back(StepStaysInItsCount());
      run.readers.push_back(&counts);
      run.tree.Write("clock/outer/face/steps.counts", "draw 17\n");
      expected.insert("too-much-work");
    }
    ChangedTree changed(run.tree, {{kTime, outwards}});
    if (!has(NewSource)) {
      run.tree.Write(kTime, outwards);
    }
    BytesInMemory kept;
    if (has(StoreInFlatBuffers)) { // the store of an earlier run: both checks below recall from it
      FlatBuffersStore earlier(kept, "program");
      CheckProject({run.rules, run.readers, &run.tree, &earlier, &run.report}).Check({"clock"});
    }
    FlatBuffersStore filled(kept, "program");
    std::ostringstream said;
    RowReport rows(said);
    TextReport sentences(said);
    CheckProject check({
      run.rules,
      run.readers,
      has(NewSource) ? static_cast<SourceTree*>(&changed) : &run.tree,
      has(StoreInFlatBuffers) ? static_cast<FactStore*>(&filled) : &run.store,
      has(NewOutput) ? static_cast<Report*>(&rows) : &sentences,
    });
    for (int again = 0; again < 2; ++again) {
      said.str({});
      if (has(NewStart)) {
        std::istringstream request("check\n");
        EXPECT_EQ(FollowRequests(request, check, {"clock"}), std::vector{Result::Refused});
      } else {
        EXPECT_EQ(ResultOf(check.Check({"clock"})), Result::Refused);
      }
      std::set<std::string> told;
      for (const auto* refusal :
           {"forbidden-part", "included-again", "too-much-work", "unknown-word", "unread-language"}) {
        if (said.str().contains(refusal)) {
          told.insert(refusal);
        }
      }
      EXPECT_EQ(told, expected) << said.str();
    }
  }
}
