// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/structure/includes/IncludeFollowsItsDirection.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <array>
#include <string>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "forbidden-part",
        "`{subject}` includes a file of `{object}`, which it is not permitted to use",
        "A dependency that nobody decided binds the two parts together, and in the wrong direction it makes the inner "
        "one "
        "depend on the outer.",
        "Take the file out again. When the part needs something from further outside, let it own the contract, and the "
        "outer part fulfil it. When it needs a part further inside, declare `use` for that part."
      },
      Refusal{
        "private-header",
        "`{subject}` includes `{object}`, which its part does not offer to others",
        "The inside of a part could no longer be changed alone.",
        "Include a public header of that part, or offer this one with `public` when it is meant for others."
      },
      Refusal{
        "unreadable",
        "`{subject}` names the file that it includes by a macro or by `#include_next`",
        "Nobody can read which part it reaches.",
        "Write the path itself, behind `#include`."
      },
      Refusal{
        "unclear",
        "`{subject}` may reach `{object}` by this include, and another file of the module fits it too",
        "Which one is taken depends on the options of the compiler.",
        "Write the path from the module's root. When another file's path still ends like it, rename or move one of the "
        "two."
      },
      Refusal{
        "shortened",
        "`{subject}` includes `{object}`, which only a search path of the compiler can find",
        "The path does not say which part it reaches.",
        "Write the path from the module's root, with the letters as the file has them."
      }
    };
    constexpr std::array kWords{
      Word{"public", Owner::Part, {}, "A header of this part that parts with `use` for it may include."}
    };

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (const auto& inclusion : module.inclusions) {
        if (inclusion.reach == Reach::Outside) {
          continue;
        }
        const auto& from = module.files[inclusion.from];
        const auto& user = module.PartOf(inclusion.from);
        const auto refuse = [&](const std::string_view refusal, const std::string_view object) {
          verdict.Refuse(refusal, from.path, inclusion.line, user.folder, object);
        };
        verdict.Judged();
        if (inclusion.reach == Reach::Unreadable) {
          refuse("unreadable", {});
        } else if (inclusion.reach == Reach::Unclear) {
          continue; // below, once for each file that fits
        } else if (inclusion.reach == Reach::Shortened) {
          refuse("shortened", module.names.Spelled(inclusion.path));
        } else {
          const auto& to = module.files[inclusion.to];
          if (to.part == from.part) {
            continue;
          }
          const auto path = InModule(declaration, to.path);
          if (to.part == kNone) {
            refuse("forbidden-part", FolderOf(path));
          } else if (!Permits(declaration, from.part, "use", declaration.parts[to.part].folder)) {
            refuse("forbidden-part", declaration.parts[to.part].folder);
          } else if (!Permits(declaration, to.part, "public", LastNameOf(path))) {
            refuse("private-header", path);
          }
        }
      }
      for (const auto& fit : module.fits) {
        const auto& inclusion = module.inclusions[fit.inclusion];
        if (inclusion.reach == Reach::Unclear) {
          const auto& from = module.files[inclusion.from].path;
          const auto& to = module.files[fit.file].path;
          verdict.Refuse(
            "unclear", from, inclusion.line, module.PartOf(inclusion.from).folder, InModule(declaration, to)
          );
        }
      }
    }

    std::vector<Sample> Samples()
    {
      const auto with = [](const std::string_view path) {
        return SampleModule("module m\nlayer x\npart x/a\npublic A.h\npart x/b\nuse x/a\npart x/c")
          .File("x/a/A.h")
          .File("x/a/Inner.h")
          .File("x/c/C.h")
          .File("x/d/D.h")
          .File("x/b/B.h")
          .With<IncludeFact>(path, 7);
      };
      const auto refused =
        [&](const std::string_view path, const std::string_view refusal, const std::string_view object) {
        return Sample{with(path), {SampleModule::RefusedIn("x/b/B.h", 7, refusal, "x/b", object)}};
      };
      // Beside the file that includes a compiler looks first. Else the order of its search paths chooses.
      const auto crowded = [](const std::string_view path, const std::string_view other, const bool angledSo) {
        return SampleModule("module m\nlayer x\npart x/a\npublic A.h\npart x/b\nuse x/a\npart x/c")
          .File("x/a/A.h")
          .File(other)
          .File("x/b/B.h")
          .With<IncludeFact>(path, 7, angledSo);
      };
      const auto unclear = [&](const std::string_view path, const std::string_view other, const bool angledSo) {
        return Sample{
          crowded(path, other, angledSo),
          {SampleModule::RefusedIn("x/b/B.h", 7, "unclear", "x/b", "x/a/A.h"),
           SampleModule::RefusedIn("x/b/B.h", 7, "unclear", "x/b", other)}
        };
      };
      const auto beside = [](const bool angledSo) {
        return SampleModule("module m\nlayer x\npart x/a")
          .File("A.h")
          .File("x/a/A.h")
          .File("x/a/B.h")
          .With<IncludeFact>("A.h", 2, angledSo);
      };
      // In angle brackets a compiler does not look beside the file that includes.
      const auto angled = [&](const std::string_view path) {
        return Sample{
          SampleModule("module m\nlayer x\npart x/a\npublic A.h\npart x/b\nuse x/a")
            .File("x/a/A.h")
            .File("x/b/B.h")
            .File("x/b/C.h")
            .With<IncludeFact>(path, 7, true),
          {SampleModule::RefusedIn("x/b/C.h", 7, "shortened", "x/b", path)}
        };
      };
      return {
        {with("x/a/A.h")},
        {with("../a/A.h")},
        {with("sample/x/a/A.h")},
        {with("B.h")},
        {with("string"), {}, false},
        refused("x/c/C.h", "forbidden-part", "x/c"),
        refused("..\\c\\C.h", "forbidden-part", "x/c"),
        refused("./../a/.././c/C.h", "forbidden-part", "x/c"),
        refused("x/d/D.h", "forbidden-part", "x/d"),
        refused("x/a/Inner.h", "private-header", "x/a/Inner.h"),
        refused("", "unreadable", ""),
        refused("C.h", "shortened", "C.h"),
        refused("x/a/a.H", "shortened", "x/a/a.H"),
        angled("B.h"),
        angled("../a/A.h"),
        angled("..\\a\\A.h"),
        {crowded("../a/A.h", "x/c/x/a/A.h", false)},
        {crowded("x/a/A.h", "x/c/xx/a/A.h", true)},
        unclear("x/a/A.h", "x/c/x/a/A.h", false),
        unclear("x/a/A.h", "x/c/x/a/A.h", true),
        unclear("x/a/A.h", "x/c/X/A/a.h", true),
        unclear("sample/x/a/A.h", "x/c/sample/x/a/A.h", true),
        unclear("x\\b/.././a/A.h", "x/c/x/a/A.h", true),
        {beside(false)},
        {beside(true),
         {SampleModule::RefusedIn("x/a/B.h", 2, "unclear", "x/a", "A.h"),
          SampleModule::RefusedIn("x/a/B.h", 2, "unclear", "x/a", "x/a/A.h")}},
      };
    }
  } // namespace

  Rule IncludeFollowsItsDirection()
  {
    return {
      "include-follows-its-direction",
      "An include between parts follows the permissions of the declaration.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard
