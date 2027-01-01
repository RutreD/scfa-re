// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/declaration/need/PermissionIsUsed.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/types/TypeFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <algorithm>
#include <array>
#include <string>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "unused",
        "`{subject}` is permitted `{object}` and does not use it",
        "The next dependency on it would come in without anybody deciding it.",
        "Delete the permission."
      },
      Refusal{
        "absent",
        "`{subject}` names the file `{object}`, which is not there",
        "The declaration would describe a module that does not exist.",
        "Correct the name, or delete it."
      },
      Refusal{
        "empty-part",
        "the part `{subject}` has no file",
        "It promises something that is not there.",
        "Delete the part until it has a file."
      }
    };

    bool HasFile(
      const ModuleEvidence& module,
      const std::string_view path
    )
    {
      return std::ranges::any_of(module.files, [&](const ModuleFile& file) {
        return InModule(module.declaration, file.path) == path;
      });
    }

    /**
     * Whether an include or a declaration by hand needs what `entry` permits. A part does not need what
     * its whole layer is permitted, so that nobody deletes the one and still has the other.
     */
    bool IsNeeded(
      const ModuleEvidence& module,
      const Entry& entry
    )
    {
      const auto& declaration = module.declaration;
      const auto isUser = [&](const std::size_t part) {
        const auto layer = declaration.parts[part].layer;
        return entry.owner == Owner::Layer
          ? layer == entry.at
          : part == entry.at && (layer == kNone || !SaysOfLayer(declaration, layer, entry.word, entry.value));
      };
      const auto isDeclared = [&](const OutsideLink& link) {
        if (!isUser(module.files[link.from].part) || !link.named) {
          return false;
        }
        return link.owner == kNone ? entry.word == "extern" && module.names.Spelled(link.what) == entry.value
                                   : entry.word == "use" && declaration.parts[link.owner].folder == entry.value;
      };
      if (std::ranges::any_of(module.outsideLinks, isDeclared)) {
        return true;
      }
      if (entry.word == "header") {
        return std::ranges::any_of(module.inclusions, [&](const Inclusion& inclusion) {
          return isUser(module.files[inclusion.from].part) && inclusion.reach == Reach::Outside &&
            module.names.Spelled(inclusion.path) == entry.value;
        });
      }
      // Of an include that is refused as unclear nobody may say that it needs no permission.
      return std::ranges::any_of(module.fits, [&](const Fit& fit) {
        const auto from = module.files[module.inclusions[fit.inclusion].from].part;
        const auto& to = module.files[fit.file];
        if (from == to.part) {
          return false;
        }
        if (entry.word == "public") {
          return to.part == entry.at && LastNameOf(to.path) == entry.value;
        }
        return isUser(from) && to.part != kNone && declaration.parts[to.part].folder == entry.value;
      });
    }

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (std::size_t part = 0; part < declaration.parts.size(); ++part) {
        verdict.Judged();
        if (!std::ranges::contains(module.files, part, &ModuleFile::part)) {
          verdict.Refuse(
            "empty-part", declaration.file, declaration.parts[part].line, declaration.parts[part].folder, {}
          );
        }
      }
      for (const auto& entry : declaration.entries) {
        const auto refuse = [&](const std::string_view refusal, const std::string_view subject) {
          verdict.Refuse(refusal, declaration.file, entry.line, subject, entry.value);
        };
        if (entry.value.empty()) {
          continue;
        }
        if (entry.owner == Owner::Module && entry.word == "file") {
          if (!HasFile(module, entry.value)) {
            refuse("absent", declaration.module);
          }
        } else if (entry.owner != Owner::Module) {
          const auto& folder =
            entry.owner == Owner::Layer ? declaration.layers[entry.at].folder : declaration.parts[entry.at].folder;
          const bool isPublic = entry.owner == Owner::Part && entry.word == "public";
          const bool isOutside = entry.word == "header" || entry.word == "extern";
          const bool isUse = entry.word == "use" && PartIn(declaration, entry.value) != kNone;
          if (isPublic && !HasFile(module, folder + "/" + entry.value)) {
            refuse("absent", folder);
          } else if ((isPublic || isUse || isOutside) && !IsNeeded(module, entry)) {
            refuse("unused", folder);
          }
        }
      }
    }

    std::vector<Sample> Samples()
    {
      constexpr std::string_view kBoth =
        "module m\nfile README.md\nlayer x\npart x/a\npublic A.h\npart x/b\nheader map\nuse x/a";
      const auto whole = [&] {
        return SampleModule(kBoth).UnreadFile("README.md").File("x/a/A.h").File("x/b/B.h");
      };
      constexpr int kLine = 1;
      return {
        {whole().With<IncludeFact>("x/a/A.h", kLine).With<IncludeFact>("map", kLine)},
        {SampleModule("module m"), {}, false},
        {whole()
           .With<IncludeFact>("x/a/A.h", kLine)
           .With<IncludeFact>("map", kLine)
           .File("x/b/deeper/x/a/A.h")}, // it may be the other one, and is refused for that
        {whole()
           .With<IncludeFact>("x/a/A.h", kLine)
           .With<IncludeFact>("map", kLine)
           .File("x/b/x/a/A.h"), // it is the other one, which lies beside the file
         {SampleModule::Refused(5, "unused", "x/a", "A.h"), SampleModule::Refused(8, "unused", "x/b", "x/a")}},
        {whole().With<IncludeFact>("x/a/A.h", kLine), {SampleModule::Refused(7, "unused", "x/b", "map")}},
        {whole().With<IncludeFact>("map", kLine),
         {SampleModule::Refused(5, "unused", "x/a", "A.h"), SampleModule::Refused(8, "unused", "x/b", "x/a")}},
        {SampleModule("module m\nlayer x\npart x/a\npublic A.h") // only its own part includes it
           .File("x/a/A.h")
           .File("x/a/B.h")
           .With<IncludeFact>("x/a/A.h", kLine),
         {SampleModule::Refused(4, "unused", "x/a", "A.h")}},
        {SampleModule("module m\nlayer x\nheader map set\npart x/a\nheader map")
           .File("x/a/A.h")
           .With<IncludeFact>("map", kLine),
         {SampleModule::Refused(3, "unused", "x", "set"), SampleModule::Refused(5, "unused", "x/a", "map")}},
        {SampleModule("module m\nlayer x\nextern f\npart x/a\nextern g h\npart x/b")
           .File("x/a/A.cpp")
           .With<HandLinkFact>("f", "f", kLine)
           .With<HandLinkFact>("g", "g", kLine)
           .File("x/b/B.cpp")
           .With<HandLinkFact>("h", "h", kLine),
         {SampleModule::Refused(5, "unused", "x/a", "h")}},
        {SampleModule("module m\nlayer x\npart x/a\nextern f\npart x/b\nuse x/a")
           .File("x/a/A.h")
           .With<TypeFact>("T", kLine, true)
           .With<HandLinkFact>("f", "f", kLine)
           .File("x/b/B.h")
           .With<TypeFact>("T", kLine, false)
           .With<DefinitionFact>("f", kLine),
         {SampleModule::Refused(4, "unused", "x/a", "f")}},
        {SampleModule("module m\nfile README.md\nlayer x\npart x/a\npublic A.h").File("x/a/B.h"),
         {SampleModule::Refused(2, "absent", "m", "README.md"), SampleModule::Refused(5, "absent", "x/a", "A.h")}},
        {SampleModule("module m\nlayer x\npart x/a").File("x/a/deeper/A.h"),
         {SampleModule::Refused(3, "empty-part", "x/a", "")}},
      };
    }
  } // namespace

  Rule PermissionIsUsed()
  {
    return {
      "permission-is-used", "What the declaration permits or names is there and is used.", kRefusals, {}, Judge, Samples
    };
  }
} // namespace architecture_guard
