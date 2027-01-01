// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/report/TextReport.h"

#include "application/outcome/Outcome.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/finding/Finding.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/proof/Proof.h"

#include <algorithm>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace architecture_guard
{
  namespace
  {
    std::string Filled(
      const std::string_view text,
      const Finding& finding
    )
    {
      std::string filled(text);
      const auto fill = [&](const std::string_view place, const std::string& with) {
        for (auto at = filled.find(place); at != std::string::npos; at = filled.find(place, at + with.size())) {
          filled.replace(at, place.size(), with);
        }
      };
      fill("{subject}", finding.subject);
      fill("{object}", finding.object);
      return filled;
    }

    struct Told
    {
      std::string finding; ///< Its line.
      std::string advice;  ///< Why it is refused and what to do, for many findings the same.
    };

    Told ToldOf(
      const Finding& finding,
      const std::span<const Rule> rules
    )
    {
      const auto place = finding.file + ":" + std::to_string(finding.line) + ": ";
      const auto code = " [" + finding.rule + ": " + finding.refusal + "]\n";
      const auto rule = std::ranges::find(rules, finding.rule, &Rule::id);
      if (rule != rules.end()) {
        const auto refusal = std::ranges::find(rule->refusals, finding.refusal, &Refusal::code);
        if (refusal != rule->refusals.end()) {
          return {
            place + Filled(refusal->what, finding) + code,
            "  why:  " + Filled(refusal->cause, finding) + "\n  next: " + Filled(refusal->cure, finding) + "\n"
          };
        }
      }
      return {place + finding.subject + " " + finding.object + code, {}};
    }

    /**
     * Tells the findings, those with the same advice together and the advice once.
     */
    void TellAll(
      std::ostream& out,
      const std::span<const Finding> findings,
      const std::span<const Rule> rules
    )
    {
      std::vector<Told> groups;
      for (const auto& finding : findings) {
        auto told = ToldOf(finding, rules);
        const auto group = std::ranges::find(groups, told.advice, &Told::advice);
        if (group == groups.end()) {
          groups.push_back(std::move(told));
        } else {
          group->finding += told.finding;
        }
      }
      for (const auto& [lines, advice] : groups) {
        out << lines << advice;
      }
    }

    std::string_view SentenceFor(
      const ProofGap gap
    )
    {
      switch (gap) {
      case ProofGap::SameName:
        return "has the name of another rule";
      case ProofGap::SameRefusal:
        return "has a refusal whose code is that of another one";
      case ProofGap::SameWord:
        return "brings a word that this owner has already";
      case ProofGap::EmptyText:
        return "has no text here";
      case ProofGap::NoRefusal:
        return "refuses something that it does not list among its refusals, or lists none";
      case ProofGap::RefusalUnshown:
        return "has no sample for this refusal";
      case ProofGap::NothingPasses:
        return "has no sample that is judged and passes";
      case ProofGap::NothingJudged:
        return "judged nothing in this sample, which states that there is something";
      case ProofGap::JudgedNeedlessly:
        return "judged something in this sample, which states that there is nothing";
      case ProofGap::WrongFindings:
        return "does not find in this sample what it states";
      }
      return {};
    }

    std::string_view SentenceFor(
      const Obstacle obstacle
    )
    {
      switch (obstacle) {
      case Obstacle::NoFiles:
        return "the list of files is empty";
      case Obstacle::NoRule:
        return "the program holds no rule";
      case Obstacle::NoModule:
        return "no file named architecture.module is among the files";
      case Obstacle::NeededModule:
        return "this module must be there and is not";
      case Obstacle::UnaskedModule:
        return "this module is there and --needs does not name it";
      case Obstacle::MisspelledDeclaration:
        return "a declaration is called architecture.module, in small letters, and this file is not";
      case Obstacle::SameModuleName:
        return "two modules have this name";
      case Obstacle::UnreadFile:
        return "this file cannot be read as text";
      }
      return {};
    }

    std::string_view OwnerOf(
      const Word& word
    )
    {
      return word.owner == Owner::Module ? "module" : word.owner == Owner::Layer ? "layer" : "part";
    }
  } // namespace

  TextReport::TextReport(
    std::ostream& out
  )
    : out_(out)
  {}

  void TextReport::Tell(
    const Outcome& outcome,
    const std::span<const Rule> rules
  )
  {
    TellAll(out_, outcome.findings, rules);
    for (const auto& unproven : outcome.unproven) {
      out_ << "not judged: the rule " << unproven.rule << ' ' << SentenceFor(unproven.gap)
           << (unproven.at.empty() ? "" : ": ") << unproven.at << '\n';
      if (unproven.gap == ProofGap::WrongFindings) {
        out_ << "stated:\n";
        TellAll(out_, unproven.expected, rules);
        out_ << "found:\n";
        TellAll(out_, unproven.found, rules);
      }
    }
    for (const auto& [obstacle, at] : outcome.hindrances) {
      out_ << "not judged: " << SentenceFor(obstacle) << (at.empty() ? "" : ": ") << at << '\n';
    }
    const auto result = ResultOf(outcome);
    const auto& counts = outcome.counts;
    out_ << "architecture-guard: "
         << (result == Result::Passed      ? "passed"
               : result == Result::Refused ? "refused"
                                           : "not judged")
         << ". Findings: " << outcome.findings.size() << ", modules: " << counts.modules
         << ", files in them: " << counts.looked << ", read: " << counts.read << ", rules: " << counts.rules
         << ", samples that prove them: " << counts.samples << ".\n";
  }

  void TextReport::Explain(
    const std::span<const Rule> rules
  )
  {
    out_ << "## Words\n\n| Below | Word | What it says |\n|---|---|---|\n";
    for (const auto& rule : rules) {
      for (const auto& word : rule.words) {
        out_ << "| " << OwnerOf(word) << " | `" << word.word << "` | " << word.means << " |\n";
      }
    }
    out_ << "\n## Rules\n";
    for (const auto& rule : rules) {
      out_ << "\n### " << rule.id << "\n\n" << rule.duty << "\n\n| Refused | Why | What to do |\n|---|---|---|\n";
      for (const auto& refusal : rule.refusals) {
        out_ << "| **" << refusal.code << "**: " << refusal.what << " | " << refusal.cause << " | " << refusal.cure
             << " |\n";
      }
    }
  }
} // namespace architecture_guard
