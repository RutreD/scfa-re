// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/report/TextReport.h"
#include "assembly/rules/AllRules.h"
#include "itself/OwnTree.h"

#include <gtest/gtest.h>

#include <sstream>

using namespace architecture_guard;

namespace
{
  constexpr Refusal kRefusals[]{{"open", "`{subject}` lets `{object}` in", "It rains in.", "Close {object}."}};
  constexpr Word kWords[]{{"roof", Owner::Part, {}, "What is above it."}};
  const Rule kRule{"roof-is-closed", "No rain comes in.", kRefusals, kWords, nullptr, nullptr};

  std::string Told(
    const Outcome& outcome
  )
  {
    std::ostringstream out;
    TextReport(out).Tell(outcome, {&kRule, 1});
    return out.str();
  }

  constexpr std::string_view kNoCounts =
    " modules: 0, files in them: 0, read: 0, rules: 0, samples that prove them: 0.\n";

  /**
   * How many enumerators the program's own code gives `type`, so that no list here has to name the last one.
   */
  int CountOf(
    const std::string& type,
    const std::string& file
  )
  {
    const auto text = OwnTree().tree.TextOf(kOwnRoot + file);
    const auto begin = text.find("enum class " + type + " :");
    EXPECT_NE(begin, std::string::npos) << type;
    std::istringstream lines(text.substr(begin, text.find("};", begin) - begin));
    int count = -2; // the line of the type and its brace
    for (std::string line; std::getline(lines, line);) {
      count += line.find_first_not_of(' ') == std::string::npos ? 0 : 1;
    }
    return count;
  }
} // namespace

TEST(
  ArchitectureGuardReport,
  SaysInOneLineThatAllIsWell
)
{
  EXPECT_EQ(Told({}), "architecture-guard: passed. Findings: 0," + std::string(kNoCounts));
}

TEST(
  ArchitectureGuardReport,
  SaysTheSameAdviceOnce
)
{
  Outcome outcome;
  outcome.findings = {
    {"a.h", 1, "roof-is-closed", "open", "shed", "rain"},
    {"b.h", 2, "roof-is-closed", "open", "shed", "snow"},
    {"c.h", 3, "roof-is-closed", "open", "barn", "rain"},
    {"d.h", 4, "unknown", "code", "x", "y"},
  };
  EXPECT_EQ(
    Told(outcome),
    "a.h:1: `shed` lets `rain` in [roof-is-closed: open]\n"
    "c.h:3: `barn` lets `rain` in [roof-is-closed: open]\n"
    "  why:  It rains in.\n"
    "  next: Close rain.\n"
    "b.h:2: `shed` lets `snow` in [roof-is-closed: open]\n"
    "  why:  It rains in.\n"
    "  next: Close snow.\n"
    "d.h:4: x y [unknown: code]\n"
    "architecture-guard: refused. Findings: 4," +
      std::string(kNoCounts)
  );
}

TEST(
  ArchitectureGuardReport,
  SaysWhatKeptItFromJudging
)
{
  Outcome outcome;
  outcome.hindrances = {{Obstacle::NeededModule, "lake"}, {Obstacle::NoFiles, ""}};
  const Finding finding{"a.h", 1, "roof-is-closed", "open", "shed", "rain"};
  outcome.unproven = {{"roof-is-closed", ProofGap::WrongFindings, "sample 2", {finding}, {}}};
  EXPECT_EQ(
    Told(outcome),
    "not judged: the rule roof-is-closed does not find in this sample what it states: sample 2\n"
    "stated:\n"
    "found:\n"
    "a.h:1: `shed` lets `rain` in [roof-is-closed: open]\n"
    "  why:  It rains in.\n"
    "  next: Close rain.\n"
    "not judged: this module must be there and is not: lake\n"
    "not judged: the list of files is empty\n"
    "architecture-guard: not judged. Findings: 0," +
      std::string(kNoCounts)
  );
}

TEST(
  ArchitectureGuardReport,
  HasASentenceForEachRecord
)
{
  const auto isSaid = [](const Outcome& outcome, const std::string_view nothing) {
    return !Told(outcome).starts_with(nothing);
  };
  const auto gaps = CountOf("ProofGap", "core/rule/proof/Proof.h");
  for (int gap = 0; gap <= gaps; ++gap) {
    Outcome outcome;
    outcome.unproven = {{"rule", static_cast<ProofGap>(gap), "", {}, {}}};
    EXPECT_EQ(isSaid(outcome, "not judged: the rule rule \n"), gap < gaps) << gap;
  }
  const auto obstacles = CountOf("Obstacle", "application/outcome/Outcome.h");
  for (int obstacle = 0; obstacle <= obstacles; ++obstacle) {
    Outcome outcome;
    outcome.hindrances = {{static_cast<Obstacle>(obstacle), ""}};
    EXPECT_EQ(isSaid(outcome, "not judged: \n"), obstacle < obstacles) << obstacle;
  }
}

TEST(
  ArchitectureGuardReport,
  ExplainsARuleWithItsWordsAndRefusals
)
{
  std::ostringstream out;
  TextReport(out).Explain({&kRule, 1});
  EXPECT_EQ(
    out.str(),
    "## Words\n\n| Below | Word | What it says |\n|---|---|---|\n| part | `roof` | What is above it. |\n"
    "\n## Rules\n\n### roof-is-closed\n\nNo rain comes in.\n\n"
    "| Refused | Why | What to do |\n|---|---|---|\n"
    "| **open**: `{subject}` lets `{object}` in | It rains in. | Close {object}. |\n"
  );
}
