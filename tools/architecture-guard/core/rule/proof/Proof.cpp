// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/rule/proof/Proof.h"

#include "core/rule/sample/SampleModule.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    /**
     * Whether each member of a finding counts when two are compared. The binding names all of them, so a member that
     * is added later has to be added here before the program is built again.
     */
    constexpr bool EachMemberCounts()
    {
      // not const: GCC refuses to build a const string in a constant expression
      Finding right{"file", 2, "rule", "refusal", "subject", "object"};
      bool each = right == Finding(right);
      const auto differs = [&](auto change) {
        Finding other(right);
        auto& [file, line, rule, refusal, subject, object] = other;
        change(file, line, rule, refusal, subject, object);
        each = each && other != right;
      };
      differs([](auto& file, auto&, auto&, auto&, auto&, auto&) {
        file = "x";
      });
      differs([](auto&, auto& line, auto&, auto&, auto&, auto&) {
        line = 1;
      });
      differs([](auto&, auto&, auto& rule, auto&, auto&, auto&) {
        rule = "x";
      });
      differs([](auto&, auto&, auto&, auto& refusal, auto&, auto&) {
        refusal = "x";
      });
      differs([](auto&, auto&, auto&, auto&, auto& subject, auto&) {
        subject = "x";
      });
      differs([](auto&, auto&, auto&, auto&, auto&, auto& object) {
        object = "x";
      });
      return each;
    }
    static_assert(EachMemberCounts());

    /**
     * Whether a refusal before this one has its code.
     */
    bool IsKnown(
      const std::span<const Rule> rules,
      const std::size_t rule,
      const std::size_t refusal
    )
    {
      const auto code = rules[rule].refusals[refusal].code;
      return std::ranges::contains(rules[rule].refusals.first(refusal), code, &Refusal::code) ||
        std::ranges::any_of(rules.first(rule), [&](const Rule& other) {
        return std::ranges::contains(other.refusals, code, &Refusal::code);
      });
    }

    /**
     * Whether everything that `rules[at]` is called by is its own, and every text of it is there.
     */
    void ProveTexts(
      const std::span<const Rule> rules,
      const std::size_t at,
      std::vector<Word>& words,
      ProofResult& result
    )
    {
      const auto& rule = rules[at];
      const auto gap = [&](const ProofGap kind, const std::string_view where) {
        result.unproven.push_back({std::string(rule.id), kind, std::string(where), {}, {}});
      };
      const auto isThere = [&](const std::string_view text, const std::string_view owner, const std::string_view name) {
        if (text.empty()) {
          gap(ProofGap::EmptyText, std::string(owner) + (owner.empty() ? "" : ".") + std::string(name));
        }
      };
      if (std::ranges::contains(rules.first(at), rule.id, &Rule::id)) {
        gap(ProofGap::SameName, {});
      }
      isThere(rule.id, {}, "id");
      isThere(rule.duty, {}, "duty");
      for (std::size_t refusal = 0; refusal < rule.refusals.size(); ++refusal) {
        const auto& [code, what, cause, cure] = rule.refusals[refusal];
        if (IsKnown(rules, at, refusal)) {
          gap(ProofGap::SameRefusal, code);
        }
        isThere(code, "refusal", "code");
        isThere(what, code, "what");
        isThere(cause, code, "cause");
        isThere(cure, code, "cure");
      }
      for (const auto& word : rule.words) {
        const bool isKnown = std::ranges::any_of(words, [&](const Word& other) {
          return other.word == word.word && other.owner == word.owner;
        });
        if (isKnown) {
          gap(ProofGap::SameWord, word.word);
        }
        isThere(word.word, "word", "name");
        isThere(word.means, word.word, "means");
        words.push_back(word);
      }
    }

    void ProveOne(
      const Rule& rule,
      const std::span<const Word> words,
      ProofResult& result
    )
    {
      const std::string id(rule.id);
      const auto gap = [&](const ProofGap kind, const std::string_view at) {
        result.unproven.push_back({id, kind, std::string(at), {}, {}});
      };
      std::vector<std::string> shown;
      bool passes = false;
      const auto samples = rule.samples();
      for (std::size_t at = 0; at < samples.size(); ++at) {
        ++result.samples;
        const auto number = std::to_string(at + 1);
        auto expected = samples[at].expected;
        for (auto& finding : expected) {
          finding.rule = id;
          shown.push_back(finding.refusal);
        }
        Verdict verdict(id);
        rule.judge(samples[at].module->Evidence(words), verdict);
        auto found = verdict.Findings();
        std::ranges::sort(found);
        std::ranges::sort(expected);
        if (found != expected) {
          result.unproven.push_back({id, ProofGap::WrongFindings, number, found, expected});
        }
        if ((verdict.JudgedCount() != 0) != samples[at].judged) {
          gap(samples[at].judged ? ProofGap::NothingJudged : ProofGap::JudgedNeedlessly, number);
        }
        passes = passes || (expected.empty() && samples[at].judged);
      }
      if (!passes) {
        gap(ProofGap::NothingPasses, {});
      }
      if (rule.refusals.empty()) {
        gap(ProofGap::NoRefusal, {});
      }
      for (const auto& refusal : rule.refusals) {
        if (!std::ranges::contains(shown, refusal.code)) {
          gap(ProofGap::RefusalUnshown, refusal.code);
        }
      }
      for (const auto& code : shown) {
        if (!std::ranges::contains(rule.refusals, code, &Refusal::code)) {
          gap(ProofGap::NoRefusal, code);
        }
      }
    }
  } // namespace

  std::vector<Word> WordsOf(
    const std::span<const Rule> rules
  )
  {
    std::vector<Word> words;
    for (const auto& rule : rules) {
      words.append_range(rule.words);
    }
    return words;
  }

  ProofResult Prove(
    const std::span<const Rule> rules,
    const std::span<const Word> words
  )
  {
    ProofResult result;
    std::vector<Word> known;
    for (std::size_t at = 0; at < rules.size(); ++at) {
      ProveTexts(rules, at, known, result);
      ProveOne(rules[at], words, result);
    }
    return result;
  }
} // namespace architecture_guard
