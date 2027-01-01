// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/names/foreign-words/LayerAvoidsForeignWords.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <algorithm>
#include <array>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{Refusal{
      "foreign-word",
      "a file of the layer `{subject}` says `{object}`, a word that the layer avoids",
      "The layer would know something that belongs further outside, and could not be used without it.",
      "Let the outer layer hand it in: as a value, or in the declaration that the program reads."
    }};
    constexpr std::array kWords{Word{
      "avoid",
      Owner::Layer,
      {},
      "Letters, digits or `_` that no name, text or include in the code of this layer may contain, large or small. "
      "Comments may.",
      true
    }};

    bool Contains(
      const std::string_view text,
      const std::string_view letters
    )
    {
      const auto lower = [](const char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
      };
      return !std::ranges::search(text, letters, {}, lower, lower).empty();
    }

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (const auto& entry : declaration.entries) {
        if (entry.owner != Owner::Layer || entry.word != "avoid" || entry.value.empty()) {
          continue;
        }
        for (std::size_t at = 0; at < module.files.size(); ++at) {
          const auto& file = module.files[at];
          if (file.part == kNone || module.PartOf(at).layer != entry.at) {
            continue;
          }
          verdict.Judged();
          const auto judge = [&](const Name name, const int line) {
            if (const auto said = module.names.Spelled(name); Contains(said, entry.value)) {
              verdict.Refuse("foreign-word", file.path, line, declaration.layers[entry.at].folder, said);
            }
          };
          for (const auto& word : module.facts.Of<WordFact>(file.id)) {
            judge(word.word, word.line);
          }
          for (const auto& include : module.facts.Of<IncludeFact>(file.id)) {
            judge(include.path, include.line);
          }
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto module = [] {
        return SampleModule("module m\nlayer x\navoid engine\npart x/a\nlayer y\npart y").File("x/a/A.h");
      };
      const auto refused = [](const int line, const std::string_view said) {
        return std::vector{SampleModule::RefusedIn("x/a/A.h", line, "foreign-word", "x", said)};
      };
      return {
        {module().With<WordFact>("engin", 2, false)},
        {module().File("y/B.h").With<WordFact>("engine", 2, false)},
        {SampleModule("module m\nlayer x\npart x/a").File("x/a/A.h").With<WordFact>("engine", 2, false), {}, false},
        {module().With<WordFact>("engine", 2, false), refused(2, "engine")},
        {module().With<WordFact>("engine", 2, true), refused(2, "engine")},
        {module().With<WordFact>("OurEngineRoot", 3, false), refused(3, "OurEngineRoot")},
        {module().With<IncludeFact>("engine/A.h", 1), refused(1, "engine/A.h")},
      };
    }
  } // namespace

  Rule LayerAvoidsForeignWords()
  {
    return {
      "layer-avoids-foreign-words",
      "The code of a layer does not say the words that the layer avoids.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
