// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/declaration/whole/DeclarationIsWhole.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/paths/Paths.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <tuple>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "nameless-module",
        "the first line that is no comment is not `module` and a name",
        "Nobody can ask for this module by its name, so nobody notices when its check is gone.",
        "Begin the declaration with `module <name>`."
      },
      Refusal{
        "no-duty",
        "`{subject}` does not say what it is for",
        "Whoever adds a file cannot tell where it belongs.",
        "Write `duty <one sentence>` below it. If its duty is that of another part, join the two."
      },
      Refusal{
        "unknown-word",
        "nobody reads the word `{object}` here",
        "A misspelled word would permit or refuse nothing, and look as if it did.",
        "Correct the word, or move it below the module, layer or part that it is for."
      },
      Refusal{
        "wrong-value",
        "the word `{subject}` cannot have the value `{object}` here",
        "A value that means nothing would look as if it were followed.",
        "Write a value that the word takes, as the list of words shows it."
      },
      Refusal{
        "said-twice",
        "`{subject} {object}` is said for the second time",
        "When one of the two is changed, the other still permits what was taken away.",
        "Delete one of the two."
      },
      Refusal{
        "no-part",
        "the module `{subject}` has no layer and no part",
        "It would be judged and pass, and no file of it be held to anything.",
        "Declare its layers and parts, or delete the declaration."
      },
      Refusal{
        "outside-its-layer",
        "the part `{subject}` does not lie in the folder of the layer above it, `{object}`",
        "The folder of a file would no longer tell its layer.",
        "Move the part below its own layer, or its files into the folder of the layer."
      },
      Refusal{
        "empty-layer",
        "the layer `{subject}` has no part",
        "It promises something that is not there.",
        "Delete the layer until it has a part."
      }
    };
    // The language of the declaration itself reads these four.
    constexpr std::array kWords{
      Word{"module", Owner::Module, {}, "The name of the module. It begins the declaration."},
      Word{"duty", Owner::Module, {}, "What the module, or the layer or part above this line, is for: one sentence."},
      Word{"layer", Owner::Module, {}, "A folder of parts. The first layer is the innermost."},
      Word{
        "part",
        Owner::Module,
        {},
        "A folder with files, in the folder of the layer above this line. Folders below it are not its own."
      }
    };

    /**
     * Whether a name of the code could hold `value`: names and the words of texts end at any other sign.
     */
    bool IsOfLetters(
      const std::string_view value
    )
    {
      return std::ranges::all_of(value, [](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
      });
    }

    void JudgeEntry(
      const Declaration& declaration,
      const std::span<const Word> words,
      const Entry& entry,
      Verdict& verdict
    )
    {
      const auto refuse = [&](const std::string_view refusal, const std::string_view subject) {
        verdict.Refuse(
          refusal, declaration.file, entry.line, subject, subject == entry.word ? entry.value : entry.word
        );
      };
      if (std::ranges::contains(kWords, entry.word, &Word::word)) {
        // A line of the language stays an entry only when it could not be followed.
        const bool named = entry.word == "module" && !entry.value.empty();
        if (!named || !declaration.module.empty()) { // else it stands too late, and nameless-module says so
          const bool again = named || (entry.word == "duty" && !entry.value.empty());
          refuse(again ? "said-twice" : "wrong-value", entry.word);
        }
        return;
      }
      const auto word = std::ranges::find_if(words, [&](const Word& known) {
        return known.word == entry.word && known.owner == entry.owner;
      });
      if (word == words.end()) {
        refuse("unknown-word", declaration.module);
      } else if (
        entry.value.empty() || (!word->onlyValue.empty() && word->onlyValue != entry.value) ||
        (word->ofLetters && !IsOfLetters(entry.value))
      ) {
        refuse("wrong-value", entry.word);
      }
    }

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      const auto refuse =
        [&](
          const std::string_view refusal, const int line, const std::string_view subject, const std::string_view object
        ) {
        verdict.Refuse(refusal, declaration.file, line, subject, object);
      };
      verdict.Judged();
      if (declaration.module.empty()) {
        refuse("nameless-module", 1, {}, {});
      } else if (declaration.duty.empty()) {
        refuse("no-duty", 1, declaration.module, {});
      }
      if (declaration.layers.empty() && declaration.parts.empty()) { // a layer without parts is refused itself
        refuse("no-part", 1, declaration.module, {});
      }
      std::set<std::string_view> folders;
      for (std::size_t at = 0; at < declaration.layers.size(); ++at) {
        const auto& layer = declaration.layers[at];
        if (layer.duty.empty()) {
          refuse("no-duty", layer.line, layer.folder, {});
        }
        if (!folders.insert(layer.folder).second) {
          refuse("said-twice", layer.line, "layer", layer.folder);
        }
        if (!std::ranges::contains(declaration.parts, at, &Part::layer)) {
          refuse("empty-layer", layer.line, layer.folder, {});
        }
      }
      folders.clear();
      for (const auto& part : declaration.parts) {
        if (part.duty.empty()) {
          refuse("no-duty", part.line, part.folder, {});
        }
        if (!folders.insert(part.folder).second) {
          refuse("said-twice", part.line, "part", part.folder);
        }
        const std::string_view layer =
          part.layer == kNone ? "" : std::string_view(declaration.layers[part.layer].folder);
        if (part.layer == kNone || (part.folder != layer && !LiesBelow(part.folder, layer))) {
          refuse("outside-its-layer", part.line, part.folder, layer);
        }
      }
      std::set<std::tuple<Owner, std::size_t, std::string_view, std::string_view>> said;
      for (const auto& entry : declaration.entries) {
        JudgeEntry(declaration, module.words, entry, verdict);
        if (!entry.value.empty() && !said.emplace(entry.owner, entry.at, entry.word, entry.value).second) {
          refuse("said-twice", entry.line, entry.word, entry.value);
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto one = [](
                         const std::string_view text,
                         const int line,
                         const std::string_view refusal,
                         const std::string_view subject,
                         const std::string_view object
                       ) {
        return Sample{SampleModule(text), {SampleModule::Refused(line, refusal, subject, object)}};
      };
      const std::string rest = "\nlayer x\nduty c\npart x\nduty d";
      return {
        {SampleModule(
          "module m # its name\nduty a b a\nlayer x\nduty c\npart x/y\nduty d\nlayer z\nduty e\npart z\nduty f"
        )},
        one("duty a" + rest, 1, "nameless-module", "", ""),
        one("duty a\nmodule m" + rest, 1, "nameless-module", "", ""),
        one("module m" + rest, 1, "no-duty", "m", ""),
        one("module m\nduty a", 1, "no-part", "m", ""),
        one("module m\nduty a\nlayer x\npart x/y\nduty d", 3, "no-duty", "x", ""),
        one("module m\nduty a\nlayer x\nduty c\npart x/y", 5, "no-duty", "x/y", ""),
        one("module m\nduty a\nallow b" + rest, 3, "unknown-word", "m", "allow"),
        one("module m\nduty a\nmodule n" + rest, 3, "said-twice", "module", "n"),
        one("module m\nduty a\nduty b" + rest, 3, "said-twice", "duty", "b"),
        one("module m\nduty a\nlayer" + rest, 3, "wrong-value", "layer", ""),
        {SampleModule("module m\nduty a\nlayer x\nduty c\navoid 3d_a\npart x\nduty d")},
        one("module m\nduty a\nlayer x\nduty c\navoid a.b\npart x\nduty d", 5, "wrong-value", "avoid", "a.b"),
        one("module m\nduty a\nlayer x\nduty c\navoid a::b\npart x\nduty d", 5, "wrong-value", "avoid", "a::b"),
        one(
          "module m\nduty a\nlayer x\nduty c\npart x\nduty d\nlayer x\nduty e\npart x/z\nduty f",
          7,
          "said-twice",
          "layer",
          "x"
        ),
        one("module m\nduty a\nlayer x\nduty c\npart x\nduty d\npart x\nduty e", 7, "said-twice", "part", "x"),
        one("module m\nduty a\nlayer x\nduty c\npart xy\nduty d\npart x\nduty e", 5, "outside-its-layer", "xy", "x"),
        one("module m\nduty a\npart x\nduty d", 3, "outside-its-layer", "x", ""),
        one("module m\nduty a\nlayer x\nduty c", 3, "empty-layer", "x", ""),
      };
    }
  } // namespace

  Rule DeclarationIsWhole()
  {
    return {
      "declaration-is-whole",
      "The declaration says all it must, once, in words that somebody reads.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
