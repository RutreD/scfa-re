// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/collection/CollectionHoldsEachPart.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <algorithm>
#include <array>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "left-out",
        "`{subject}` collects the parts of its folder and does not name `{object}`",
        "What the part holds never runs, and nothing else says so.",
        "Include the header of the part in the collection, declare `use` for it, and add what it offers."
      },
      Refusal{
        "nothing-to-collect",
        "`{subject}` collects the parts below `{object}`, and there are none",
        "A collection of nothing looks as if everything were in it.",
        "Correct the folder, or delete the word."
      }
    };
    constexpr std::array kWords{Word{
      "collects",
      Owner::Part,
      {},
      "A folder. This part includes a public header of each part below it, and its code says the name of that header."
    }};

    std::string_view Stem(
      const std::string_view path
    )
    {
      const auto name = LastNameOf(path);
      return name.substr(0, name.find('.'));
    }

    /**
     * Whether a file of `collector` includes a header of `part` and says its name.
     */
    bool Holds(
      const ModuleEvidence& module,
      const std::size_t collector,
      const std::size_t part
    )
    {
      return std::ranges::any_of(module.fits, [&](const Fit& fit) {
        const auto& from = module.files[module.inclusions[fit.inclusion].from];
        if (from.part != collector || module.files[fit.file].part != part) {
          return false;
        }
        const auto name = Stem(module.files[fit.file].path);
        return std::ranges::any_of(module.facts.Of<WordFact>(from.id), [&](const WordFact& word) {
          return !word.text && module.names.Spelled(word.word) == name;
        });
      });
    }

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (const auto& entry : declaration.entries) {
        if (entry.owner != Owner::Part || entry.word != "collects" || entry.value.empty()) {
          continue;
        }
        const auto& collector = declaration.parts[entry.at].folder;
        const auto refuse = [&](const std::string_view refusal, const std::string_view object) {
          verdict.Refuse(refusal, declaration.file, entry.line, collector, object);
        };
        verdict.Judged();
        bool any = false;
        for (std::size_t part = 0; part < declaration.parts.size(); ++part) {
          if (part == entry.at || !LiesBelow(declaration.parts[part].folder, entry.value)) {
            continue;
          }
          any = true;
          if (!Holds(module, entry.at, part)) {
            refuse("left-out", declaration.parts[part].folder);
          }
        }
        if (!any) {
          refuse("nothing-to-collect", entry.value);
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto module = [] {
        return SampleModule("module m\nlayer x\npart x/a\npart x/b\nlayer y\npart y\ncollects x\nuse x/a x/b")
          .File("x/a/A.h")
          .File("x/b/B.h")
          .File("y/All.cpp")
          .With<IncludeFact>("x/a/A.h", 1)
          .With<WordFact>("A", 4, false);
      };
      const std::vector leftOut{SampleModule::Refused(7, "left-out", "y", "x/b")};
      return {
        {module().With<IncludeFact>("x/b/B.h", 2).With<WordFact>("B", 5, false)},
        // it may be the other one, and is refused for that
        {module().With<IncludeFact>("x/b/B.h", 2).With<WordFact>("B", 5, false).File("x/a/x/b/B.h")},
        {SampleModule("module m\nlayer x\npart x/a").File("x/a/A.h"), {}, false},
        {module(), leftOut},
        {module().With<IncludeFact>("x/b/B.h", 2), leftOut},
        {module().With<WordFact>("B", 5, false), leftOut},
        {module().With<IncludeFact>("x/b/B.h", 2).With<WordFact>("B", 5, true), leftOut},
        {module().File("x/a/Other.cpp").With<IncludeFact>("x/b/B.h", 2).With<WordFact>("B", 5, false), leftOut},
        {SampleModule("module m\nlayer y\npart y\ncollects x"),
         {SampleModule::Refused(4, "nothing-to-collect", "y", "x")}},
      };
    }
  } // namespace

  Rule CollectionHoldsEachPart()
  {
    return {
      "collection-holds-each-part",
      "The part that collects others holds each of them.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
