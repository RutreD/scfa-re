// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/outside-code/OutsideCodeComesByItsHeader.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/kinds/types/TypeFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <array>
#include <string_view>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "by-hand",
        "`{subject}` reaches `{object}` outside its files by a declaration of its own",
        "The dependency comes in without anybody deciding it, and the compiler cannot compare the two sides.",
        "Include the header that declares it. When none does and the duty of this part needs it, declare `extern` for "
        "it."
      },
      Refusal{
        "other-part",
        "`{subject}` is declared here by hand, and the part `{object}` that defines it may not be used here",
        "The dependency comes in past the includes that would show it, and `extern` permits only what lies outside the "
        "module.",
        "Take the declaration out again. When the part needs something from further outside, let it own the contract, "
        "and the outer part fulfil it. When it needs a part further inside, declare `use` for that part."
      },
      Refusal{
        "unnamed-link",
        "`{subject}` may reach code outside its files by `{object}`, and nobody can read what it reaches",
        "Nobody could permit this one alone, so the next one would come in unseen.",
        "Name in the code itself what it declares, without a macro. When this kind of line reaches nothing outside, "
        "teach "
        "it to the reader of the language, with a sample."
      }
    };
    constexpr std::array kWords{
      Word{
        "extern",
        Owner::Part,
        {},
        "Something outside the module that it declares itself, because no header does: a name with its "
        "namespaces, only the last one for what C sees; `asm`; or the words of a pragma for the linker, without space."
      },
      Word{"extern", Owner::Layer, {}, "The same for each part of the layer."}
    };

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      for (const auto& file : module.files) {
        if (file.part != kNone) {
          verdict.Judged();
        }
      }
      for (const auto& link : module.outsideLinks) {
        const auto& file = module.files[link.from];
        const auto what = module.names.Spelled(link.what);
        if (link.named && link.owner != kNone) {
          const auto& owner = module.declaration.parts[link.owner].folder;
          if (!Permits(module.declaration, file.part, "use", owner)) {
            verdict.Refuse("other-part", file.path, link.line, what, owner);
          }
        } else if (!link.named || !Permits(module.declaration, file.part, "extern", what)) {
          verdict.Refuse(
            link.named ? "by-hand" : "unnamed-link", file.path, link.line, module.PartOf(link.from).folder, what
          );
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto module = [] {
        return SampleModule("module m\nlayer x\npart x/a\nextern f a::b\npart x/b");
      };
      const auto refused = [](const std::string_view path, const std::string_view part, const std::string_view what) {
        return SampleModule::RefusedIn(path, 4, "by-hand", part, what);
      };
      return {
        {module().File("x/a/A.h")},
        {module().File("x/a/A.h").With<HandLinkFact>("f", "f", 4).With<HandLinkFact>("a::b", "a::b", 5)},
        {SampleModule("module m\nlayer x\nextern f\npart x/a").File("x/a/A.h").With<HandLinkFact>("f", "f", 4)},
        {module().File("A.h").With<HandLinkFact>("g", "g", 4), {}, false},
        {module().File("x/a/A.h").With<HandLinkFact>("g", "g", 4), {refused("x/a/A.h", "x/a", "g")}},
        {module().File("x/a/A.h").With<HandLinkFact>("b", "b", 4), {refused("x/a/A.h", "x/a", "b")}},
        {module().File("x/b/B.h").With<HandLinkFact>("f", "f", 4), {refused("x/b/B.h", "x/b", "f")}},
        {module().File("x/b/B.h").With<HandLinkFact>("g", "g", 4).File("x/b/B.cpp").With<DefinitionFact>("g", 9)},
        {module().File("x/b/B.h").With<HandLinkFact>("g", "g", 4).File("x/a/A.cpp").With<DefinitionFact>("g", 9),
         {SampleModule::RefusedIn("x/b/B.h", 4, "other-part", "g", "x/a")}},
        {module().File("x/b/B.h").With<HandLinkFact>("g", "n::g", 4).File("x/b/B.cpp").With<DefinitionFact>("n::g", 9)},
        {module().File("x/b/B.h").With<HandLinkFact>("g", "n::g", 4).File("x/a/A.cpp").With<DefinitionFact>("n::g", 9),
         {SampleModule::RefusedIn("x/b/B.h", 4, "other-part", "g", "x/a")}},
        {module().File("x/b/B.h").With<HandLinkFact>("g", "n::g", 4).File("x/b/B.cpp").With<DefinitionFact>("o::g", 9),
         {refused("x/b/B.h", "x/b", "g")}},
        {SampleModule("module m\nlayer x\npart x/a\nextern g\npart x/b")
           .File("x/a/A.h")
           .With<HandLinkFact>("g", "g", 4)
           .File("x/b/B.cpp")
           .With<DefinitionFact>("g", 9),
         {SampleModule::RefusedIn("x/a/A.h", 4, "other-part", "g", "x/b")}},
        {SampleModule("module m\nlayer x\npart x/a\npart x/b\nuse x/a\npart x/c")
           .File("x/a/A.h")
           .With<TypeFact>("T", 9, true)
           .With<TypeFact>("T", 4, false)
           .File("x/b/B.h")
           .With<TypeFact>("T", 4, false)
           .With<TypeFact>("Elsewhere", 5, false)
           .File("x/c/C.h")
           .With<TypeFact>("T", 4, false),
         {SampleModule::RefusedIn("x/c/C.h", 4, "other-part", "T", "x/a")}},
        {SampleModule("module m\nlayer x\npart x/a")
           .File("x/a/A.h")
           .With<HandLinkFact>("v", "v", 4)
           .With<HandLinkFact>("f", "f", 5, true, true)
           .With<DefinitionFact>("v", 6, true)
           .With<DefinitionFact>("f", 7, true),
         {SampleModule::RefusedIn("x/a/A.h", 5, "by-hand", "x/a", "f")}},
        {module().File("x/a/A.h").With<HandLinkFact>("f", "f", 4, false),
         {SampleModule::RefusedIn("x/a/A.h", 4, "unnamed-link", "x/a", "f")}},
      };
    }
  } // namespace

  Rule OutsideCodeComesByItsHeader()
  {
    return {
      "outside-code-comes-by-its-header",
      "What a file declares by hand is its part's own, or of a part that it may use, or outside code that the module "
      "names.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
