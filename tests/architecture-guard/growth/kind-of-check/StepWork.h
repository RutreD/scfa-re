// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A kind of check that has nothing to do with structure: how much work the steps of a part do. It brings a language
// with its reader, a kind of facts, a word of the declaration and a rule.
#pragma once

#include "application/ports/outbound/LanguageReader.h"
#include "core/rule/contract/Rule.h"

#include <array>
#include <charconv>
#include <string_view>
#include <tuple>
#include <vector>

namespace architecture_guard::growth
{
  /**
   * A step whose work somebody counted.
   */
  struct WorkFact
  {
    static constexpr std::string_view kKind = "work";

    Name step;
    int operations;
    int line;

    auto Fields()
    {
      return std::tie(step, operations, line);
    }
  };

  inline int NumberIn(
    const std::string_view text
  )
  {
    int number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
  }

  /**
   * Reads files that end in `.counts` and have a line for each step: `sort 12`.
   */
  class CountsReader final : public LanguageReader
  {
  public:
    bool Reads(
      const std::string_view path
    ) const override
    {
      return path.ends_with(".counts");
    }

    void Lay(
      FactShelf& facts
    ) const override
    {
      facts.Table<WorkFact>();
    }

    void Read(
      std::string_view text,
      const FileId file,
      NamePool& names,
      FactShelf& facts
    ) const override
    {
      for (int line = 1; !text.empty(); ++line) {
        const auto end = text.find('\n');
        const auto row = text.substr(0, end);
        if (const auto space = row.find(' '); space != std::string_view::npos) {
          facts.Table<WorkFact>().Add(file, {names.Keep(row.substr(0, space)), NumberIn(row.substr(space + 1)), line});
        }
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
      }
    }
  };

  constexpr std::array kCostlySteps{Refusal{
    "too-much-work",
    "the step `{subject}` does more work than the part `{object}` permits",
    "A count is the same on every computer, so this change made the step do more.",
    "Do less in the step."
  }};
  constexpr std::array kWorkWords{
    Word{"within", Owner::Part, {}, "The most operations that a step of the part may do."}
  };

  inline void JudgeSteps(
    const ModuleEvidence& module,
    Verdict& verdict
  )
  {
    for (const auto& entry : module.declaration.entries) {
      if (entry.owner != Owner::Part || entry.word != "within") {
        continue;
      }
      for (const auto& file : module.files) {
        if (file.part != entry.at) {
          continue;
        }
        for (const auto& step : module.facts.Of<WorkFact>(file.id)) {
          verdict.Judged();
          if (step.operations > NumberIn(entry.value)) {
            const auto& part = module.declaration.parts[entry.at].folder;
            verdict.Refuse("too-much-work", file.path, step.line, module.names.Spelled(step.step), part);
          }
        }
      }
    }
  }

  inline std::vector<Sample> SamplesOfSteps()
  {
    const auto module = [] {
      return SampleModule("module m\npart x\nwithin 10").File("x/a.counts");
    };
    return {
      {module().With<WorkFact>("sort", 10, 1)},
      {module().With<WorkFact>("sort", 11, 1),
       {SampleModule::RefusedIn("x/a.counts", 1, "too-much-work", "sort", "x")}},
    };
  }

  inline Rule StepStaysInItsCount()
  {
    return {
      "step-stays-in-its-count",
      "No step does more work than its part permits.",
      kCostlySteps,
      kWorkWords,
      JudgeSteps,
      SamplesOfSteps
    };
  }
} // namespace architecture_guard::growth
