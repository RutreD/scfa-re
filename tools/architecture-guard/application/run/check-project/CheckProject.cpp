// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "application/run/check-project/CheckProject.h"

#include "application/run/gather/Gather.h"
#include "core/evidence/ModuleEvidence.h"
#include "core/rule/proof/Proof.h"

#include <algorithm>
#include <span>
#include <string_view>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    /**
     * What keeps the modules from being judged at all, or lets one be missed.
     */
    void FindHindrances(
      const Gathered& gathered,
      const std::span<const std::string> needed,
      Outcome& outcome
    )
    {
      const auto hinders = [&](const Obstacle obstacle, const std::string_view at) {
        outcome.hindrances.push_back({obstacle, std::string(at)});
      };
      if (outcome.counts.listed == 0) {
        hinders(Obstacle::NoFiles, {});
      } else if (gathered.modules.empty()) {
        hinders(Obstacle::NoModule, {});
      }
      if (outcome.counts.rules == 0) {
        hinders(Obstacle::NoRule, {});
      }
      std::vector<std::string_view> modules;
      for (const auto& module : gathered.modules) {
        const auto& name = module.declaration.module;
        if (!name.empty() && std::ranges::contains(modules, name)) {
          hinders(Obstacle::SameModuleName, name);
        } else if (!name.empty() && !std::ranges::contains(needed, name)) {
          hinders(Obstacle::UnaskedModule, name);
        }
        modules.push_back(name);
      }
      for (const auto& name : needed) {
        if (!std::ranges::contains(modules, name)) {
          hinders(Obstacle::NeededModule, name);
        }
      }
    }
  } // namespace

  CheckProject::CheckProject(
    Workings workings
  )
    : workings_(std::move(workings))
  {}

  Outcome CheckProject::Check(
    const std::vector<std::string>& needed
  )
  {
    Outcome outcome;
    const auto words = WordsOf(workings_.rules);
    auto proof = Prove(workings_.rules, words);
    outcome.unproven = std::move(proof.unproven);
    outcome.counts.rules = workings_.rules.size();
    outcome.counts.samples = proof.samples;
    if (!outcome.unproven.empty()) { // what an unproven rule finds, or does not, says nothing about the project
      workings_.report->Tell(outcome, workings_.rules);
      return outcome;
    }

    auto gathered = Gather(*workings_.tree, workings_.readers, workings_.store, outcome);
    FindHindrances(gathered, needed, outcome);
    for (auto& module : gathered.modules) {
      const auto evidence =
        EvidenceOf(module.declaration, words, gathered.names, gathered.facts, std::move(module.files));
      ++outcome.counts.modules;
      for (const auto& rule : workings_.rules) {
        Verdict verdict(rule.id);
        rule.judge(evidence, verdict);
        outcome.counts.judged += verdict.JudgedCount();
        outcome.findings.append_range(verdict.Findings());
      }
    }
    std::ranges::sort(outcome.findings);
    workings_.report->Tell(outcome, workings_.rules);
    return outcome;
  }

  void CheckProject::Explain()
  {
    workings_.report->Explain(workings_.rules);
  }
} // namespace architecture_guard
