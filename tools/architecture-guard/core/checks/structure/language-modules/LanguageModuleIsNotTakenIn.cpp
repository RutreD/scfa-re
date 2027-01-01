// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/language-modules/LanguageModuleIsNotTakenIn.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/language-modules/LanguageModuleFact.h"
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
      "language-module",
      "`{subject}` says `{object}`, and nobody here can read yet which files a module of the language comes from",
      "What it takes in would reach past every rule on includes.",
      "Take in a header by `#include`. To use such modules, teach the check first how a name leads to its files."
    }};

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      for (std::size_t at = 0; at < module.files.size(); ++at) {
        const auto& file = module.files[at];
        if (file.part == kNone) {
          continue;
        }
        verdict.Judged();
        for (const auto& said : module.facts.Of<LanguageModuleFact>(file.id)) {
          verdict.Refuse(
            "language-module", file.path, said.line, module.PartOf(at).folder, module.names.Spelled(said.what)
          );
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto module = [] {
        return SampleModule("module m\nlayer x\npart x/a");
      };
      return {
        {module().File("x/a/A.cpp")},
        {module().File("A.cpp").With<LanguageModuleFact>("import b", 4), {}, false},
        {module().File("x/a/A.cpp").With<LanguageModuleFact>("import b", 4),
         {SampleModule::RefusedIn("x/a/A.cpp", 4, "language-module", "x/a", "import b")}},
      };
    }
  } // namespace

  Rule LanguageModuleIsNotTakenIn()
  {
    return {
      "language-module-is-not-taken-in",
      "No file takes in or begins a module of the C++ language, which this check cannot follow yet.",
      kRefusals,
      {},
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
