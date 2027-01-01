// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a rule is: its words, what it refuses with cause and cure, its judgement, and the samples that prove it.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-rule
#pragma once

#include "core/evidence/ModuleEvidence.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/finding/Finding.h"
#include "core/rule/sample/SampleModule.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace architecture_guard
{
  /**
   * One thing that a rule refuses. `{subject}` and `{object}` in the texts stand for those of a finding.
   */
  struct Refusal
  {
    std::string_view code;
    std::string_view what;
    std::string_view cause; ///< What goes wrong for people when it is let through.
    std::string_view cure;
  };

  /**
   * Takes down what a rule looked at and what it refuses.
   */
  class Verdict
  {
  public:
    explicit Verdict(
      const std::string_view rule
    )
      : rule_(rule)
    {}

    /**
     * Counts one thing that the rule judged, refused or not.
     */
    void Judged()
    {
      ++judged_;
    }

    void Refuse(
      const std::string_view refusal,
      const std::string_view file,
      const int line,
      const std::string_view subject,
      const std::string_view object
    )
    {
      findings_.push_back(
        {std::string(file), line, rule_, std::string(refusal), std::string(subject), std::string(object)}
      );
    }

    std::size_t JudgedCount() const
    {
      return judged_;
    }

    const std::vector<Finding>& Findings() const
    {
      return findings_;
    }

  private:
    std::string rule_;
    std::size_t judged_ = 0;
    std::vector<Finding> findings_;
  };

  /**
   * A module made up for a rule, and exactly what the rule must say of it.
   */
  struct Sample
  {
    /**
     * `expectedOfIt` is empty for a module that must pass; the rule's own name is filled in. `judgedInIt` says whether
     * there is something in the module for the rule to judge.
     */
    Sample(
      SampleModule made,
      std::vector<Finding> expectedOfIt = {},
      const bool judgedInIt = true
    )
      : module(std::make_shared<const SampleModule>(std::move(made)))
      , expected(std::move(expectedOfIt))
      , judged(judgedInIt)
    {}

    std::shared_ptr<const SampleModule> module; ///< Shared, because a list in braces copies what it holds.
    std::vector<Finding> expected;
    bool judged;
  };

  struct Rule
  {
    std::string_view id;   ///< Its duty in a few words with hyphens, as findings and pages name it.
    std::string_view duty; ///< What always holds when it passes, in one sentence.
    std::span<const Refusal> refusals;
    std::span<const Word> words; ///< The words of the declaration that it reads.
    void (*judge)(const ModuleEvidence& module, Verdict& verdict);
    /**
     * At least one for each refusal, and one that is judged and passes. The program judges nothing without them.
     */
    std::vector<Sample> (*samples)();
  };
} // namespace architecture_guard
