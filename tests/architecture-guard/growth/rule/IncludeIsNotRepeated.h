// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A rule that somebody adds: it judges facts that are there already.
#pragma once

#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/rule/contract/Rule.h"

#include <array>
#include <cstddef>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace architecture_guard::growth
{
  constexpr std::array kRepeatedIncludes{Refusal{
    "included-again",
    "`{subject}` includes `{object}` a second time",
    "Whoever takes the first line away believes that the file no longer needs it.",
    "Delete the second line."
  }};

  inline void JudgeRepeatedIncludes(
    const ModuleEvidence& module,
    Verdict& verdict
  )
  {
    std::set<std::pair<std::size_t, Name>> seen;
    for (const auto& inclusion : module.inclusions) {
      verdict.Judged();
      if (!seen.insert({inclusion.from, inclusion.path}).second) {
        const auto& file = module.files[inclusion.from].path;
        verdict.Refuse("included-again", file, inclusion.line, file, module.names.Spelled(inclusion.path));
      }
    }
  }

  inline std::vector<Sample> SamplesOfRepeatedIncludes()
  {
    const auto module = [] {
      return SampleModule("module m\npart x").File("x/A.h").With<IncludeFact>("vector", 1);
    };
    return {
      {module().With<IncludeFact>("string", 2)},
      {module().File("x/B.h").With<IncludeFact>("vector", 1)},
      {module().With<IncludeFact>("vector", 2),
       {SampleModule::RefusedIn("x/A.h", 2, "included-again", "sample/x/A.h", "vector")}},
    };
  }

  inline Rule IncludeIsNotRepeated()
  {
    return {
      "include-is-not-repeated",
      "A file includes another one once.",
      kRepeatedIncludes,
      {},
      JudgeRepeatedIncludes,
      SamplesOfRepeatedIncludes
    };
  }
} // namespace architecture_guard::growth
