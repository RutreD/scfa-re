// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A run from its beginning to its end: prove the rules, gather the facts, judge each module, tell the outcome.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/README.md#how-it-works
#pragma once

#include "application/ports/inbound/ProjectCheck.h"
#include "application/ports/outbound/FactStore.h"
#include "application/ports/outbound/LanguageReader.h"
#include "application/ports/outbound/Report.h"
#include "application/ports/outbound/SourceTree.h"
#include "core/rule/contract/Rule.h"

#include <string>
#include <vector>

namespace architecture_guard
{
  /**
   * What a run works with. All of it outlives the run.
   */
  struct Workings
  {
    std::vector<Rule> rules;
    std::vector<const LanguageReader*> readers;
    SourceTree* tree;
    FactStore* store = nullptr; ///< Optional: without it every file of a module is read.
    Report* report;
  };

  class CheckProject final : public ProjectCheck
  {
  public:
    explicit CheckProject(Workings workings);
    Outcome Check(const std::vector<std::string>& needed) override;
    void Explain() override;

  private:
    Workings workings_;
  };
} // namespace architecture_guard
