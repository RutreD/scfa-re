// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/outside-headers/OutsideHeaderIsDeclared.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <array>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{Refusal{
      "undeclared-header",
      "`{subject}` includes `{object}` from outside the module without declaring it",
      "A library, a system or another module becomes a need of this part without anybody deciding it.",
      "Do without it, or reach it through a contract that an outer part fulfils. When the duty of this part needs it, "
      "declare `header` for it."
    }};
    constexpr std::array kWords{
      Word{
        "header",
        Owner::Part,
        {},
        "A header from outside the module that this part may include, as its includes write it."
      },
      Word{"header", Owner::Layer, {}, "The same for each part of the layer."}
    };

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      for (const auto& inclusion : module.inclusions) {
        if (inclusion.reach != Reach::Outside) {
          continue;
        }
        verdict.Judged();
        const auto& from = module.files[inclusion.from];
        const auto header = module.names.Spelled(inclusion.path);
        if (!Permits(module.declaration, from.part, "header", header)) {
          verdict.Refuse("undeclared-header", from.path, inclusion.line, module.PartOf(inclusion.from).folder, header);
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto with = [](const std::string_view path) {
        return SampleModule("module m\nlayer x\npart x/a\nheader map\npart x/b\nheader set lib/L.h")
          .File("x/a/A.h")
          .File("x/b/B.h")
          .With<IncludeFact>(path, 3);
      };
      const auto refused = [&](const std::string_view path) {
        return Sample{with(path), {SampleModule::RefusedIn("x/b/B.h", 3, "undeclared-header", "x/b", path)}};
      };
      return {
        {with("set")},
        {with("lib/L.h")},
        {SampleModule("module m\nlayer x\nheader map\npart x/a").File("x/a/A.h").With<IncludeFact>("map", 3)},
        {with("x/a/A.h"), {}, false},
        refused("map"),
        refused("L.h"),
        refused("../../../lib/L.h"),
        refused("/lib/L.h"),
      };
    }
  } // namespace

  Rule OutsideHeaderIsDeclared()
  {
    return {
      "outside-header-is-declared",
      "A header from outside the module is one that the part declares.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
