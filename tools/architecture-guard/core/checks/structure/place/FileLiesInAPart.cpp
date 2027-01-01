// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/place/FileLiesInAPart.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/model/declaration-text/DeclarationText.h"
#include "core/model/declaration/Declaration.h"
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
        "outside-the-parts",
        "`{subject}` lies in no part of the module `{object}`",
        "No permission holds for it, so it could use anything and be used by anything.",
        "Move it into the part whose duty it does. When it has a duty of its own, declare a part for its folder."
      },
      Refusal{
        "module-in-a-module",
        "`{subject}` declares a module inside the module `{object}`",
        "Two declarations would speak about the same files.",
        "Move the inner module beside this one, or make it a part."
      },
      Refusal{
        "link",
        "`{subject}` is a link in the file system",
        "What it shows lies in another place, where the declaration does not reach.",
        "Put the file itself there."
      },
      Refusal{
        "unread-language",
        "nobody reads the language of `{subject}`, which lies in the part `{object}`",
        "What the file uses would stay unseen.",
        "Add a reader for its language. A file that uses no code is named by `file` and lies outside the parts."
      },
      Refusal{
        "code-outside-the-parts",
        "`file` names `{subject}`, whose language is read",
        "What the file uses belongs to no part, so no permission would be asked for it.",
        "Move the file into the part whose duty it does, and take its name away here."
      }
    };
    constexpr std::array kWords{Word{
      "file",
      Owner::Module,
      {},
      "A file of the module that lies outside its parts, from the module's root. Its language is one that nobody reads."
    }};

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (const auto& file : module.files) {
        verdict.Judged();
        const auto path = InModule(declaration, file.path);
        const bool named = std::ranges::any_of(declaration.entries, [&](const Entry& entry) {
          return entry.owner == Owner::Module && entry.word == "file" && entry.value == path;
        });
        if (LastNameOf(path) == kDeclarationFile) {
          verdict.Refuse("module-in-a-module", file.path, 1, path, declaration.module);
        } else if (file.link) {
          verdict.Refuse("link", file.path, 1, path, {});
        } else if (named && file.read) {
          verdict.Refuse("code-outside-the-parts", file.path, 1, path, {});
        } else if (file.part == kNone && !named) {
          verdict.Refuse("outside-the-parts", file.path, 1, path, declaration.module);
        } else if (file.part != kNone && !file.read) {
          verdict.Refuse("unread-language", file.path, 1, path, declaration.parts[file.part].folder);
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto module = [] {
        return SampleModule("module m\nfile README.md\nlayer x\npart x/a");
      };
      const auto refused =
        [](const std::string_view path, const std::string_view refusal, const std::string_view object) {
        return std::vector{SampleModule::RefusedIn(path, 1, refusal, path, object)};
      };
      return {
        {module().UnreadFile("README.md").File("x/a/A.h")},
        {module(), {}, false},
        {module().File("x/a/deeper/A.h"), refused("x/a/deeper/A.h", "outside-the-parts", "m")},
        {module().File("x/A.h"), refused("x/A.h", "outside-the-parts", "m")},
        {SampleModule("module m\nfile A.h\nlayer x\npart x/a").File("A.h"),
         refused("A.h", "code-outside-the-parts", "")},
        {module().UnreadFile("x/README.md"), refused("x/README.md", "outside-the-parts", "m")},
        {module().File("x/a/architecture.module"), refused("x/a/architecture.module", "module-in-a-module", "m")},
        {module().Link("x/a/A.h"), refused("x/a/A.h", "link", "")},
        {module().UnreadFile("x/a/a.txt"), refused("x/a/a.txt", "unread-language", "x/a")},
      };
    }
  } // namespace

  Rule FileLiesInAPart()
  {
    return {
      "file-lies-in-a-part",
      "Every file of a module lies in a part, or is named by `file` and says nothing in a language that is read.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
