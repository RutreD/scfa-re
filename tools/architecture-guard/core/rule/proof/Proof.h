// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Whether a rule does what it says: each refusal is shown by a sample, and each sample gives exactly its findings.
#pragma once

#include "core/model/finding/Finding.h"
#include "core/rule/contract/Rule.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace architecture_guard
{
  enum class ProofGap : std::uint8_t
  {
    SameName,         ///< Two rules are called alike.
    SameRefusal,      ///< Two refusals have one code, in one rule or in two.
    SameWord,         ///< Two words of one owner are written alike, in one rule or in two.
    EmptyText,        ///< A text that people read, or that something is found by, is empty.
    NoRefusal,        ///< The rule says of nothing that it refuses it.
    RefusalUnshown,   ///< No sample is refused for this.
    NothingPasses,    ///< No sample is judged and passes.
    NothingJudged,    ///< The rule judged nothing in a sample that has something for it.
    JudgedNeedlessly, ///< The rule judged something in a sample that has nothing for it.
    WrongFindings     ///< A sample gave other findings than it states.
  };

  struct UnprovenRule
  {
    std::string rule;
    ProofGap gap;
    std::string at;                  ///< The refusal, the word, the empty text or the number of the sample.
    std::vector<Finding> found{};    ///< For WrongFindings: what the rule said,
    std::vector<Finding> expected{}; ///< and what the sample states.

    bool operator==(const UnprovenRule&) const = default;
  };

  struct ProofResult
  {
    std::vector<UnprovenRule> unproven;
    std::size_t samples = 0;
  };

  /**
   * Judges every sample of every rule. `words` are those of all rules.
   */
  ProofResult Prove(std::span<const Rule> rules, std::span<const Word> words);

  /**
   * The words of all rules, in their order.
   */
  std::vector<Word> WordsOf(std::span<const Rule> rules);
} // namespace architecture_guard
